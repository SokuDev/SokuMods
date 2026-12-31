#!/usr/bin/env bash
# Usage: release.sh [install directory]
# Publishes the installed mods whose mod.json version is not released yet, after a build and install.
set -euo pipefail

cd "$(dirname "$0")"
modules="$(realpath "${1:-install}")/SWRSToys/modules"
org="${RELEASE_ORG:-soku-launcher-modpacks}"
source_url=https://github.com/SokuDev/SokuMods

die() {
	echo "error: $*" >&2
	exit 1
}

if [ "$(git rev-parse --is-shallow-repository)" = true ]; then
	die "the full git history is needed to check the release notes"
fi
if ! git diff --quiet --ignore-submodules=untracked HEAD; then
	die "there are uncommitted changes"
fi
commit="$(git rev-parse HEAD)"
if [ "$commit" != "$(git ls-remote origin refs/heads/master | cut -f1)" ]; then
	die "the current commit is not origin's master"
fi

tmp="$(mktemp -d)"
trap 'rm -rf "$tmp"' EXIT

check() {
	local mod="$1" json="$modules/$1/mod.json"
	if ! cmp -s "modules/$mod/mod.json" "$json"; then
		echo "the installed mod.json is missing or outdated, build and install first"
	elif ! jq -e --arg mod "$mod" '.name == $mod and .fileName == .main' "$json" >/dev/null; then
		echo "mod.json does not match the mod name, or its main and fileName differ"
	elif [ ! -f "$modules/$mod/$(jq -r .main "$json")" ]; then
		echo "the main file is not installed"
	elif ! jq -e '.version | test("^[A-Za-z0-9._+-]+$")' "$json" >/dev/null; then
		echo "the version is missing or has characters that cannot be used in a tag"
	else
		(cd "$modules/$mod" && find . -name '*.ini' -printf '%P\n') | while read -r ini; do
			if ! jq -e --arg ini "$ini" '.configFiles | index($ini)' "$json" >/dev/null; then
				echo "$ini is not in configFiles, updates would overwrite the settings of players"
			fi
		done
	fi
}

notes() {
	local mod="$1" previous
	if [ ! -f "modules/$mod/RELEASE.md" ]; then
		echo "$mod: warning: no RELEASE.md, releasing without notes" >&2
		return
	fi
	previous="$(git log --format=%H -G'"version"' -- "modules/$mod/mod.json" | sed -n 2p)"
	if [ -n "$previous" ] && [ -z "$(git log --format=%H "$previous..HEAD" -- "modules/$mod/RELEASE.md")" ]; then
		echo "$mod: warning: RELEASE.md did not change since the previous version, releasing without notes" >&2
		return
	fi
	cat "modules/$mod/RELEASE.md"
	echo
}

release() {
	local mod="$1" repo="$org/$1" version tags problem zip
	version="$(jq -r .version "modules/$mod/mod.json")"
	if ! tags="$(gh api --paginate "repos/$repo/releases" -q '.[] | select(.draft | not) | .tag_name' 2>"$tmp/error")"; then
		if grep -q 'HTTP 404' "$tmp/error"; then
			echo "$mod: skipped, $repo does not exist"
			return
		fi
		cat "$tmp/error" >&2
		return 1
	fi
	if grep -qxF -e "$version" -e "v$version" <<<"$tags"; then
		echo "$mod: $version is already released"
		return
	fi
	problem="$(check "$mod")"
	if [ -n "$problem" ]; then
		echo "$mod: error: $problem" >&2
		return 1
	fi
	notes "$mod" >"$tmp/notes.md"
	echo "[Source]($source_url/tree/$commit/modules/$mod)" >>"$tmp/notes.md"
	zip="$tmp/${mod}_$version.zip"
	(cd "$modules" && cmake -E tar cf "$zip" --format=zip "$mod")
	echo "$mod: releasing $version"
	gh release create "v$version" "$zip" -R "$repo" --title "v$version" --notes-file "$tmp/notes.md"
}

failed=
for json in modules/*/mod.json; do
	mod="$(basename "$(dirname "$json")")"
	# not "release || ...", which would disable set -e inside the function
	set +e
	(set -e; release "$mod")
	status=$?
	set -e
	[ "$status" -eq 0 ] || failed="$failed $mod"
done
[ -z "$failed" ] || die "not released:$failed"
