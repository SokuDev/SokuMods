#include <winsock2.h>
#include <windows.h>
#include <SokuLib.hpp>
#include <curl/curl.h>
#include <inttypes.h>
#include <process.h>
#include <psapi.h>
#include <random>
#include <shlwapi.h>

constexpr char PACKET_OLLEH = 0x03;
constexpr char PACKET_REDIRECT = 0x08;
constexpr unsigned char PACKET_SOKUREPLAYS = 0xCC;
constexpr unsigned char PACKET_SOKUREPLAYS_VERSION = 0x01;

constexpr DWORD ADDR_SEND_OLLEH_TO_HELLO_CALL = 0x41DC1F;
constexpr DWORD ADDR_SEND_OLLEH_TO_PUNCH_CALL = 0x41DCD6;
constexpr DWORD ADDR_SEND_REDIRECT_CALL = 0x415AD8;

#pragma pack(push, 1)
struct sokureplays_packet {
	unsigned char type;
	unsigned char version;
	unsigned long long uid;
	unsigned long long discord_id;
};
#pragma pack(pop)
static_assert(sizeof(sokureplays_packet) == 18, "Wrong sokureplays packet size");

unsigned long long uid = 0;
unsigned long long (*volatile get_discord_id)() = NULL;

char *to_utf8(const wchar_t *str) {
	int length = WideCharToMultiByte(CP_UTF8, 0, str, -1, 0, 0, NULL, NULL);
	if (!length) {
		return NULL;
	}
	char *str_utf8 = (char *)malloc(length);
	int r = WideCharToMultiByte(CP_UTF8, 0, str, -1, str_utf8, length, NULL, NULL);
	if (!r) {
		free(str_utf8);
		return NULL;
	}
	return str_utf8;
}

unsigned long long discord_id() {
	return get_discord_id ? get_discord_id() : 0;
}

int __stdcall my_sendto(SOCKET s, const char *buf, int len, int flags, const sockaddr *to, int tolen) {
	int r = sendto(s, buf, len, flags, to, tolen);
	if (r != SOCKET_ERROR && uid && len > 0 && (buf[0] == PACKET_OLLEH || buf[0] == PACKET_REDIRECT)) {
		sokureplays_packet packet = {PACKET_SOKUREPLAYS, PACKET_SOKUREPLAYS_VERSION, uid, discord_id()};
		sendto(s, (const char *)&packet, sizeof(packet), flags, to, tolen);
	}
	return r;
}

void load_uid() {
	HKEY key;
	if (!RegCreateKeyExW(HKEY_CURRENT_USER, L"Software\\Touhou\\Soku", 0, NULL, 0, KEY_READ | KEY_WRITE | KEY_WOW64_64KEY, NULL, &key, NULL)) {
		DWORD size = sizeof(uid);
		if (RegQueryValueExW(key, L"SokuReplaysID", NULL, NULL, (byte *)&uid, &size)) {
			std::random_device rd;
			std::mt19937_64 gen(rd());
			std::uniform_int_distribution<unsigned long long> dis;
			uid = dis(gen) >> 1; // let's only keep 63-bits, positive values to avoid any sign quirk...
			RegSetValueExW(key, L"SokuReplaysID", 0, REG_QWORD, (BYTE*)&uid, size);
		}
		RegCloseKey(key);
	}
}

void loop_thread(void *unused) {
	// give time for discordintegration to initialize itself
	Sleep(4000);

	HMODULE modules[1024];
	DWORD needed;
	if (EnumProcessModules(GetCurrentProcess(), modules, sizeof(modules), &needed)) {
		for (int i = 0; i < (needed / sizeof(HMODULE)); i++) {
			wchar_t module_name[MAX_PATH];
			if (GetModuleFileNameExW(GetCurrentProcess(), modules[i], module_name, MAX_PATH) && StrStrIW(module_name, L"DiscordIntegration")) {
				get_discord_id = (unsigned long long (*)())GetProcAddress(modules[i], "DiscordId");
				if (get_discord_id) {
					break;
				}
			}
		}
	}

	curl_global_init(CURL_GLOBAL_ALL);
	CURL *curl = curl_easy_init();

	wchar_t buf[1024];
	const wchar_t *url_template = L"https://sokureplaysback.delthas.fr/mod/ip?uid=%" PRIu64 "&discord_id=%" PRIu64;
	_snwprintf(buf, sizeof(buf), url_template, uid, discord_id());
	char *url_utf8;
	url_utf8 = to_utf8(buf);

	curl_easy_setopt(curl, CURLOPT_URL, url_utf8);
	curl_easy_setopt(curl, CURLOPT_USERAGENT, "swrstoys-sokureplays");
	curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT_MS, 5000L);
	curl_easy_setopt(curl, CURLOPT_TIMEOUT_MS, 10000L);
	curl_easy_setopt(curl, CURLOPT_SSL_VERIFYPEER, false);
	curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
	curl_easy_setopt(curl, CURLOPT_IPRESOLVE, CURL_IPRESOLVE_V4);
	curl_easy_perform(curl);
	free(url_utf8);
	curl_easy_cleanup(curl);
	curl_global_cleanup();
}

extern "C" __declspec(dllexport) bool CheckVersion(const BYTE hash[16]) {
	return memcmp(hash, SokuLib::targetHash, sizeof(SokuLib::targetHash)) == 0;
}

extern "C" __declspec(dllexport) bool Initialize(HMODULE self, HMODULE injector) {
	load_uid();

	DWORD old;
	VirtualProtect((PVOID)TEXT_SECTION_OFFSET, TEXT_SECTION_SIZE, PAGE_EXECUTE_WRITECOPY, &old);
	SokuLib::TamperNearCall(ADDR_SEND_OLLEH_TO_HELLO_CALL, my_sendto);
	SokuLib::TamperNearCall(ADDR_SEND_OLLEH_TO_PUNCH_CALL, my_sendto);
	SokuLib::TamperNearCall(ADDR_SEND_REDIRECT_CALL, my_sendto);
	VirtualProtect((PVOID)TEXT_SECTION_OFFSET, TEXT_SECTION_SIZE, old, &old);
	FlushInstructionCache(GetCurrentProcess(), NULL, 0);

	_beginthread(loop_thread, 0, NULL);
	return true;
}

extern "C" int APIENTRY DllMain(HMODULE hModule, DWORD fdwReason, LPVOID lpReserved) {
	return true;
}
