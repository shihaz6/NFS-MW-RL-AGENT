// Trivial host: LoadLibrary the built nfsrl.asi in a process that is NOT
// speed.exe. The plugin must load, log "nfsrl loaded", refuse to patch (hash
// and signature mismatch), start no server, and unload cleanly.
// Usage: load_host.exe <path-to-nfsrl.asi>   (log goes next to load_host.exe)
#include <winsock2.h>
#include <windows.h>

#include <cstdio>
#include <fstream>
#include <sstream>
#include <string>

#include "test_util.h"

int main(int argc, char** argv) {
    if (argc < 2) {
        std::printf("usage: load_host <nfsrl.asi>\n");
        return 2;
    }
    wchar_t exe[MAX_PATH];
    GetModuleFileNameW(nullptr, exe, MAX_PATH);
    std::wstring log(exe);
    log = log.substr(0, log.find_last_of(L"\\/") + 1) + L"nfsrl.log";
    DeleteFileW(log.c_str());

    HMODULE h = LoadLibraryA(argv[1]);
    CHECK(h != nullptr);
    if (!h) {
        std::printf("LoadLibrary failed: %lu\n", GetLastError());
        return test_summary("load_host");
    }
    Sleep(300);

    // nothing may listen on 5555 after a refusal
    WSADATA wsa;
    WSAStartup(MAKEWORD(2, 2), &wsa);
    SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_port = htons(5555);
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    CHECK(connect(s, (sockaddr*)&a, sizeof a) != 0);
    closesocket(s);
    WSACleanup();

    CHECK(FreeLibrary(h));

    std::ifstream f(log.c_str(), std::ios::binary);
    std::stringstream ss;
    ss << f.rdbuf();
    std::string text = ss.str();
    std::printf("---- nfsrl.log ----\n%s-------------------\n", text.c_str());
    CHECK(text.find("nfsrl loaded") != std::string::npos);
    CHECK(text.find("REFUSED") != std::string::npos);
    CHECK(text.find("hook installed") == std::string::npos);
    CHECK(text.find("unloading") != std::string::npos);
    return test_summary("load_host");
}
