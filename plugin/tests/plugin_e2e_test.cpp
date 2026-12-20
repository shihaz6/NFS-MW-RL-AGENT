// End-to-end offline test of the plugin core (everything DllMain does, minus
// DllMain): version gate -> hook -> per-frame state read -> mailbox -> TCP.
// The "game" is a fake call site in this process; state reads go through the
// real ProcessMemory at the real v1.3 addresses, which are not the game here,
// so every frame must come out as a well-formed "loading" state (guard path).
#include <winsock2.h>
#include <windows.h>

#include <cstring>
#include <fstream>
#include <sstream>
#include <string>

#include "../src/controls.h"
#include "../src/log.h"
#include "../src/plugin.h"
#include "../src/protocol.h"
#include "../src/version_check.h"
#include "test_util.h"

using namespace nfsrl;

namespace {

int g_ml_calls = 0;
extern "C" __attribute__((noinline, cdecl)) int fake_mainloop2(int ticks) {
    ++g_ml_calls;
    return ticks + 1;
}

// The game's DoFetchInput / ForEach stand-ins for the input hook site.
int g_fetch_calls = 0;
extern "C" __attribute__((noinline, cdecl)) int fake_fetch2(int x) {
    ++g_fetch_calls;
    return x;
}
extern "C" __attribute__((noinline, cdecl)) int fake_foreach2(int (*fn)(int)) { return fn(7); }

// push fake_fetch2; call fake_foreach2; add esp,4; ret
uint8_t* make_input_site() {
    uint8_t* buf = (uint8_t*)VirtualAlloc(nullptr, 4096, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    uint8_t code[] = {0x68, 0, 0, 0, 0, 0xE8, 0, 0, 0, 0, 0x83, 0xC4, 0x04, 0xC3};
    uint32_t fn = (uint32_t)(uintptr_t)&fake_fetch2;
    std::memcpy(code + 1, &fn, 4);
    int32_t rel = (int32_t)((uintptr_t)&fake_foreach2 - ((uintptr_t)buf + 5 + 5));
    std::memcpy(code + 6, &rel, 4);
    std::memcpy(buf, code, sizeof code);
    DWORD old;
    VirtualProtect(buf, 4096, PAGE_EXECUTE_READ, &old);
    return buf;
}

// Stands in for another ASI (the widescreen fix) that hooked main's call before us.
int g_ws_calls = 0;
extern "C" __attribute__((noinline, cdecl)) int fake_other_mod_hook(int ticks) {
    ++g_ws_calls;
    return fake_mainloop2(ticks);
}

struct CountingActions : IGameActions {
    int calls = 0;
    bool restart_race() override {
        ++calls;
        return true;
    }
};

uint8_t* make_site(const void* target = nullptr) {
    uint8_t* buf = (uint8_t*)VirtualAlloc(nullptr, 4096, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    uint8_t code[] = {0x6A, 0x2A, 0xE8, 0, 0, 0, 0, 0x83, 0xC4, 0x04, 0xC3};
    int32_t rel = (int32_t)((uintptr_t)(target ? target : (const void*)&fake_mainloop2) - ((uintptr_t)buf + 2 + 5));
    std::memcpy(code + 3, &rel, 4);
    std::memcpy(buf, code, sizeof code);
    DWORD old;
    VirtualProtect(buf, 4096, PAGE_EXECUTE_READ, &old);
    return buf;
}
int frame(uint8_t* buf) { return ((int (*)())buf)(); }

std::wstring self_path() {
    wchar_t p[MAX_PATH];
    GetModuleFileNameW(nullptr, p, MAX_PATH);
    return p;
}

std::string slurp(const std::wstring& path) {
    std::ifstream f(path.c_str(), std::ios::binary);
    std::stringstream ss;
    ss << f.rdbuf();
    return ss.str();
}

SOCKET connect_to(uint16_t port) {
    SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_port = htons(port);
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (connect(s, (sockaddr*)&a, sizeof a) != 0) {
        closesocket(s);
        return INVALID_SOCKET;
    }
    DWORD tmo = 3000;
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, (const char*)&tmo, sizeof tmo);
    return s;
}

PluginConfig make_config(uint8_t* buf, const ProcessMemory& mem) {
    PluginConfig cfg;
    cfg.version.exe_path = self_path();
    cfg.version.image_base = (uintptr_t)GetModuleHandleW(nullptr);
    cfg.version.expected_image_base = cfg.version.image_base;
    sha256_file_hex(cfg.version.exe_path, cfg.version.expected_sha256);
    cfg.version.mainloop_addr = (uint32_t)(uintptr_t)&fake_mainloop2;
    const uint8_t* fn = (const uint8_t*)&fake_mainloop2;
    cfg.version.mainloop_sig.assign(fn, fn + 8);
    cfg.version.callsite = (uint32_t)(uintptr_t)(buf + 2);
    cfg.version.callsite_target = (uint32_t)(uintptr_t)&fake_mainloop2;
    cfg.port = 0;  // ephemeral
    cfg.mem = &mem;
    cfg.pin_module = false;
    return cfg;
}

void test_refuses_on_wrong_hash(const std::wstring& log) {
    ProcessMemory mem;
    uint8_t* buf = make_site();
    uint8_t orig[5];
    std::memcpy(orig, buf + 2, 5);
    PluginConfig cfg = make_config(buf, mem);
    cfg.version.expected_sha256 = std::string(64, 'f');
    CHECK(!plugin_start(cfg));
    CHECK(!plugin_status().active);
    CHECK(std::memcmp(buf + 2, orig, 5) == 0);  // nothing patched
    frame(buf);
    CHECK(plugin_status().frames == 0);
    plugin_stop(false);
    std::string text = slurp(log);
    CHECK(text.find("REFUSED") != std::string::npos);
    VirtualFree(buf, 0, MEM_RELEASE);
}

void test_serves_frames(const std::wstring& log) {
    ProcessMemory mem;
    uint8_t* buf = make_site();
    uint8_t orig[5];
    std::memcpy(orig, buf + 2, 5);
    PluginConfig cfg = make_config(buf, mem);
    CHECK(plugin_start(cfg));
    CHECK(plugin_status().active);
    CHECK(plugin_wait_listening(3000));
    uint16_t port = plugin_status().port;
    SOCKET c = connect_to(port);
    CHECK(c != INVALID_SOCKET);
    Sleep(100);

    // 100 game frames at ~200 fps; client reads one line per frame it gets
    std::string buf_in;
    int lines = 0, parsed = 0, loading = 0;
    long long last = -1;
    bool increasing = true;
    char tmp[8192];
    for (int i = 0; i < 100; ++i) {
        frame(buf);
        Sleep(5);
        u_long avail = 0;
        ioctlsocket(c, FIONREAD, &avail);
        while (avail > 0) {
            int n = recv(c, tmp, sizeof tmp, 0);
            if (n <= 0) break;
            buf_in.append(tmp, (size_t)n);
            ioctlsocket(c, FIONREAD, &avail);
        }
        size_t nl;
        while ((nl = buf_in.find('\n')) != std::string::npos) {
            std::string line = buf_in.substr(0, nl + 1);
            buf_in.erase(0, nl + 1);
            ++lines;
            GameState s;
            if (parse_state(line, s)) {
                ++parsed;
                loading += s.race_state == "loading";
                if (s.frame <= last) increasing = false;
                last = s.frame;
            }
        }
    }
    std::printf("  e2e: %d frames run, %d lines received, %d parsed, %d loading, last frame %lld\n",
                100, lines, parsed, loading, last);
    CHECK(g_ml_calls >= 100);
    CHECK(plugin_status().frames == 100);
    CHECK(lines >= 50 && parsed == lines && loading == lines && increasing);

    // client vanishes mid-stream: frames keep running at full speed
    closesocket(c);
    LARGE_INTEGER f, t0, t1;
    QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&t0);
    for (int i = 0; i < 5000; ++i) frame(buf);
    QueryPerformanceCounter(&t1);
    double ms = 1e3 * (double)(t1.QuadPart - t0.QuadPart) / (double)f.QuadPart;
    std::printf("  e2e: 5000 frames after client disconnect in %.1f ms (%.1f us/frame)\n", ms, ms * 1000 / 5000);
    CHECK(plugin_status().frames == 5100);
    CHECK(ms < 5000.0);

    plugin_stop(false);
    CHECK(!plugin_status().active);
    CHECK(std::memcmp(buf + 2, orig, 5) == 0);  // hook removed, bytes restored
    int before = g_ml_calls;
    frame(buf);
    CHECK(g_ml_calls == before + 1 && plugin_status().frames == 5100);
    CHECK(connect_to(port) == INVALID_SOCKET);

    std::string text = slurp(log);
    CHECK(text.find("hook installed") != std::string::npos);
    CHECK(text.find("client connected") != std::string::npos);
    CHECK(text.find("client disconnected") != std::string::npos);
    VirtualFree(buf, 0, MEM_RELEASE);
}

void send_line(SOCKET c, const char* line) { send(c, line, (int)std::strlen(line), 0); }

// Commands from a client reach the controls; the input hook is installed on
// its own site, runs per call of the original, and is removed on stop.
void test_controls_wiring(const std::wstring& log) {
    ProcessMemory mem;
    uint8_t* buf = make_site();
    uint8_t* isite = make_input_site();
    uint8_t iorig[5];
    std::memcpy(iorig, isite, 5);
    CountingActions actions;
    PluginConfig cfg = make_config(buf, mem);
    cfg.input_site = (uint32_t)(uintptr_t)isite;
    cfg.input_target = (uint32_t)(uintptr_t)&fake_fetch2;
    cfg.actions = &actions;
    CHECK(plugin_start(cfg));
    CHECK(std::memcmp(isite, iorig, 5) != 0);  // hooked
    CHECK(plugin_wait_listening(3000));
    SOCKET c = connect_to(plugin_status().port);
    CHECK(c != INVALID_SOCKET);
    Sleep(100);

    int fetch0 = g_fetch_calls;
    CHECK(((int (*)())isite)() == 7);  // the original's result still reaches ForEach's caller
    CHECK(g_fetch_calls == fetch0 + 1);

    send_line(c, "{\"type\":\"action\",\"steer\":0.5,\"throttle\":1,\"brake\":0}\n");
    send_line(c, "{\"type\":\"timescale\",\"value\":100}\n");
    send_line(c, "{\"type\":\"reset\"}\n");
    for (int i = 0; i < 40; ++i) {
        frame(buf);
        ((int (*)())isite)();
        Sleep(5);
    }
    // not in a race here (the fake process has no game memory): nothing is posted
    CHECK(actions.calls == 0);
    closesocket(c);
    Sleep(50);
    for (int i = 0; i < 5; ++i) frame(buf);

    plugin_stop(false);
    CHECK(std::memcmp(isite, iorig, 5) == 0);  // input hook removed, bytes restored
    int f1 = g_fetch_calls;
    CHECK(((int (*)())isite)() == 7 && g_fetch_calls == f1 + 1);
    std::string text = slurp(log);
    CHECK(text.find("input hook installed") != std::string::npos);
    CHECK(text.find("timescale requested 100.000 -> 4.000") != std::string::npos);
    CHECK(text.find("reset requested") != std::string::npos);
    VirtualFree(buf, 0, MEM_RELEASE);
    VirtualFree(isite, 0, MEM_RELEASE);
}

// The call site was already redirected by another mod: refused by default, chained when allowed.
void test_chains_in_front_of_another_mod(const std::wstring& log) {
    ProcessMemory mem;
    uint8_t* buf = make_site((const void*)&fake_other_mod_hook);
    uint8_t orig[5];
    std::memcpy(orig, buf + 2, 5);
    PluginConfig cfg = make_config(buf, mem);
    CHECK(!plugin_start(cfg));  // default: foreign bytes at the call site -> refuse
    CHECK(std::memcmp(buf + 2, orig, 5) == 0);

    cfg.version.allow_chained_callsite = true;
    CHECK(plugin_start(cfg));
    CHECK(std::memcmp(buf + 2, orig, 5) != 0);  // our stub is in front now
    int ml0 = g_ml_calls, ws0 = g_ws_calls;
    for (int i = 0; i < 20; ++i) CHECK(frame(buf) == 43);
    CHECK(plugin_status().frames == 20);
    CHECK(g_ws_calls == ws0 + 20 && g_ml_calls == ml0 + 20);  // still goes through the other mod to MainLoop
    plugin_stop(false);
    CHECK(std::memcmp(buf + 2, orig, 5) == 0);  // the other mod's hook is restored untouched
    ws0 = g_ws_calls;
    frame(buf);
    CHECK(g_ws_calls == ws0 + 1);
    CHECK(slurp(log).find("chained") != std::string::npos);
    VirtualFree(buf, 0, MEM_RELEASE);
}

}  // namespace

int main() {
    WSADATA wsa;
    WSAStartup(MAKEWORD(2, 2), &wsa);
    wchar_t dir[MAX_PATH];
    GetTempPathW(MAX_PATH, dir);
    std::wstring log = std::wstring(dir) + L"nfsrl_e2e_test.log";
    DeleteFileW(log.c_str());
    log_open(log);
    test_refuses_on_wrong_hash(log);
    test_serves_frames(log);
    test_controls_wiring(log);
    test_chains_in_front_of_another_mod(log);
    log_close();
    WSACleanup();
    return test_summary("plugin_e2e_test");
}
