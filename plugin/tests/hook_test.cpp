// Offline test of the per-frame call-site hook on a fake call site in an
// executable buffer: validate-before-patch, the stub's state preservation,
// exception containment and clean removal.
#include <windows.h>

#include <cstring>
#include <stdexcept>
#include <string>

#include "../src/hook.h"
#include "test_util.h"

using namespace nfsrl;

namespace {

int g_ml_calls = 0, g_ml_arg = 0, g_cb_calls = 0;
unsigned short g_cw_in_cb = 0, g_cw_in_ml = 0;
bool g_throw = false;

unsigned short get_cw() {
    unsigned short cw;
    asm volatile("fnstcw %0" : "=m"(cw));
    return cw;
}
void set_cw(unsigned short cw) { asm volatile("fldcw %0" : : "m"(cw)); }

extern "C" __attribute__((noinline, cdecl)) int fake_mainloop(int ticks) {
    ++g_ml_calls;
    g_ml_arg = ticks;
    g_cw_in_ml = get_cw();
    return ticks + 1;
}

void on_frame() {
    ++g_cb_calls;
    g_cw_in_cb = get_cw();
    if (g_throw) throw std::runtime_error("boom");
}

// push 42; call fake_mainloop; add esp,4; ret  -- mirrors main's call site
uint8_t* make_site() {
    uint8_t* buf = (uint8_t*)VirtualAlloc(nullptr, 4096, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    uint8_t code[] = {0x6A, 0x2A, 0xE8, 0, 0, 0, 0, 0x83, 0xC4, 0x04, 0xC3};
    int32_t rel = (int32_t)((uintptr_t)&fake_mainloop - ((uintptr_t)buf + 2 + 5));
    std::memcpy(code + 3, &rel, 4);
    std::memcpy(buf, code, sizeof code);
    DWORD old;
    VirtualProtect(buf, 4096, PAGE_EXECUTE_READ, &old);  // like real .text
    return buf;
}

int call_site(uint8_t* buf) { return ((int (*)())buf)(); }

void test_hook() {
    ProcessMemory mem;
    uint8_t* buf = make_site();
    uint32_t site = (uint32_t)(uintptr_t)(buf + 2);
    uint32_t target = (uint32_t)(uintptr_t)&fake_mainloop;
    uint8_t orig[5];
    std::memcpy(orig, buf + 2, 5);
    std::string err;

    CHECK(call_site(buf) == 43 && g_ml_calls == 1 && g_cb_calls == 0);

    // wrong expected target: refused, bytes untouched
    CHECK(!install_frame_hook(mem, site, target + 16, &on_frame, err));
    std::printf("  refused as expected: %s\n", err.c_str());
    CHECK(std::memcmp(buf + 2, orig, 5) == 0);
    CHECK(!frame_hook_installed());
    // not a call instruction: refused
    CHECK(!install_frame_hook(mem, site + 1, target, &on_frame, err));
    // unreadable address: refused, no crash
    CHECK(!install_frame_hook(mem, 0x10, target, &on_frame, err));

    CHECK(install_frame_hook(mem, site, target, &on_frame, err));
    CHECK(frame_hook_installed());
    CHECK(std::memcmp(buf + 2, orig, 5) != 0 && buf[2] == 0xE8);
    CHECK(!install_frame_hook(mem, site, target, &on_frame, err));  // only one hook

    // the stub runs the callback with a sane FPU control word, then the
    // original target with the caller's argument, FPU state and return value
    set_cw(0x007F);  // single precision, like a D3D game
    int r = call_site(buf);
    unsigned short cw_after = get_cw();
    set_cw(0x037F);
    CHECK(r == 43);
    CHECK(g_cb_calls == 1 && g_ml_calls == 2 && g_ml_arg == 42);
    CHECK(g_cw_in_cb == 0x027F);
    CHECK(g_cw_in_ml == 0x007F && cw_after == 0x007F);

    // an exception in the callback is contained; the game call still happens
    g_throw = true;
    CHECK(call_site(buf) == 43);
    g_throw = false;
    CHECK(g_cb_calls == 2 && g_ml_calls == 3);
    CHECK(frame_hook_exceptions() == 1);

    for (int i = 0; i < 1000; ++i) call_site(buf);
    CHECK(g_cb_calls == 1002 && g_ml_calls == 1003);

    CHECK(remove_frame_hook(err));
    CHECK(!frame_hook_installed());
    CHECK(std::memcmp(buf + 2, orig, 5) == 0);  // original bytes restored
    CHECK(call_site(buf) == 43 && g_cb_calls == 1002 && g_ml_calls == 1004);
    CHECK(remove_frame_hook(err));  // idempotent

    // can be installed again after removal
    CHECK(install_frame_hook(mem, site, target, &on_frame, err));
    call_site(buf);
    CHECK(g_cb_calls == 1003);
    CHECK(remove_frame_hook(err));
    VirtualFree(buf, 0, MEM_RELEASE);
}

void test_process_memory_guard() {
    ProcessMemory mem;
    uint32_t v = 0;
    CHECK(!mem.read(0, &v, 4));
    CHECK(!mem.read(0x10, &v, 4));
    CHECK(!mem.read(0xFFFFFFF0u, &v, 32));  // wraps the address space
    uint8_t* page = (uint8_t*)VirtualAlloc(nullptr, 8192, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    uint32_t base = (uint32_t)(uintptr_t)page;
    std::memcpy(page + 4092, "\x11\x22\x33\x44", 4);
    CHECK(mem.read(base + 4092, &v, 4) && v == 0x44332211);
    DWORD old;
    VirtualProtect(page + 4096, 4096, PAGE_NOACCESS, &old);
    CHECK(!mem.read(base + 4094, &v, 4));  // straddles into a no-access page
    VirtualFree(page, 0, MEM_RELEASE);
    CHECK(!mem.read(base, &v, 4));  // freed memory
}

}  // namespace

int main() {
    test_process_memory_guard();
    test_hook();
    return test_summary("hook_test");
}
