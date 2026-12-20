// Offline test of the per-sim-step input hook on a fake `push fn; call ForEach`
// site (the shape of speed.exe's 0x6F0F0F): validate-before-patch, the
// callback running AFTER the original function, argument / return value /
// FPU state preservation, exception containment, nested entry and removal.
#include <windows.h>

#include <cstring>
#include <stdexcept>
#include <string>

#include "../src/input_hook.h"
#include "test_util.h"

using namespace nfsrl;

namespace {

int g_seq = 0, g_fetch_seq = 0, g_cb_seq = 0;
int g_fetch_calls = 0, g_cb_calls = 0, g_fetch_arg = 0;
unsigned short g_cw_in_cb = 0, g_cw_in_fetch = 0;
bool g_throw = false, g_nested = false;
uint32_t g_stub = 0;

unsigned short get_cw() {
    unsigned short cw;
    asm volatile("fnstcw %0" : "=m"(cw));
    return cw;
}
void set_cw(unsigned short cw) { asm volatile("fldcw %0" : : "m"(cw)); }

// The game's DoFetchInput stand-in: cdecl, one argument, returns a value.
extern "C" __attribute__((noinline, cdecl)) int fake_fetch(int x) {
    ++g_fetch_calls;
    g_fetch_seq = ++g_seq;
    g_fetch_arg = x;
    g_cw_in_fetch = get_cw();
    if (g_nested) {
        g_nested = false;  // one nested entry through the (patched) pointer
        ((int (*)(int))(uintptr_t)g_stub)(x + 1);
    }
    return x * 3;
}

// The game's ForEach stand-in: calls fn(arg) and returns its result.
extern "C" __attribute__((noinline, cdecl)) int fake_foreach(int (*fn)(int)) { return fn(7); }

void on_input() {
    ++g_cb_calls;
    g_cb_seq = ++g_seq;
    g_cw_in_cb = get_cw();
    if (g_throw) throw std::runtime_error("boom");
}

// push fake_fetch; call fake_foreach; add esp,4; ret
uint8_t* make_site() {
    uint8_t* buf = (uint8_t*)VirtualAlloc(nullptr, 4096, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    uint8_t code[] = {0x68, 0, 0, 0, 0, 0xE8, 0, 0, 0, 0, 0x83, 0xC4, 0x04, 0xC3};
    uint32_t fn = (uint32_t)(uintptr_t)&fake_fetch;
    std::memcpy(code + 1, &fn, 4);
    int32_t rel = (int32_t)((uintptr_t)&fake_foreach - ((uintptr_t)buf + 5 + 5));
    std::memcpy(code + 6, &rel, 4);
    std::memcpy(buf, code, sizeof code);
    DWORD old;
    VirtualProtect(buf, 4096, PAGE_EXECUTE_READ, &old);  // like real .text
    return buf;
}

int call_site(uint8_t* buf) { return ((int (*)())buf)(); }

void test_input_hook() {
    ProcessMemory mem;
    uint8_t* buf = make_site();
    uint32_t site = (uint32_t)(uintptr_t)buf;
    uint32_t target = (uint32_t)(uintptr_t)&fake_fetch;
    uint8_t orig[5];
    std::memcpy(orig, buf, 5);
    std::string err;

    CHECK(call_site(buf) == 21 && g_fetch_calls == 1 && g_cb_calls == 0 && g_fetch_arg == 7);

    // wrong expected function: refused, bytes untouched
    CHECK(!install_input_hook(mem, site, target + 16, &on_input, err));
    std::printf("  refused as expected: %s\n", err.c_str());
    CHECK(std::memcmp(buf, orig, 5) == 0);
    CHECK(!input_hook_installed());
    // not a push imm32: refused
    CHECK(!install_input_hook(mem, site + 5, target, &on_input, err));
    // unreadable address: refused, no crash
    CHECK(!install_input_hook(mem, 0x10, target, &on_input, err));

    CHECK(install_input_hook(mem, site, target, &on_input, err));
    CHECK(input_hook_installed());
    CHECK(buf[0] == 0x68 && std::memcmp(buf + 1, orig + 1, 4) != 0);
    CHECK(!install_input_hook(mem, site, target, &on_input, err));  // only one hook

    // the original runs first with its argument; the callback runs after it;
    // the original's return value reaches the caller untouched
    set_cw(0x007F);
    int r = call_site(buf);
    unsigned short cw_after = get_cw();
    set_cw(0x037F);
    CHECK(r == 21);
    CHECK(g_fetch_calls == 2 && g_cb_calls == 1 && g_fetch_arg == 7);
    CHECK(g_cb_seq == g_fetch_seq + 1);
    CHECK(g_cw_in_cb == 0x027F);
    CHECK(g_cw_in_fetch == 0x007F && cw_after == 0x007F);

    // an exception in the callback is contained; the call still returns normally
    g_throw = true;
    CHECK(call_site(buf) == 21);
    g_throw = false;
    CHECK(g_fetch_calls == 3 && g_cb_calls == 2);
    CHECK(input_hook_exceptions() == 1);

    // nested entry (the stub entered again before the first returns): passes
    // through to the original, only the outer call runs the callback
    std::memcpy(&g_stub, buf + 1, 4);
    g_nested = true;
    CHECK(call_site(buf) == 21);
    CHECK(g_fetch_calls == 5 && g_cb_calls == 3);
    CHECK(call_site(buf) == 21 && g_fetch_calls == 6 && g_cb_calls == 4);  // not stuck busy

    for (int i = 0; i < 1000; ++i) call_site(buf);
    CHECK(g_fetch_calls == 1006 && g_cb_calls == 1004);

    CHECK(remove_input_hook(err));
    CHECK(!input_hook_installed());
    CHECK(std::memcmp(buf, orig, 5) == 0);  // original bytes restored
    CHECK(call_site(buf) == 21 && g_cb_calls == 1004 && g_fetch_calls == 1007);
    CHECK(remove_input_hook(err));  // idempotent

    // can be installed again after removal
    CHECK(install_input_hook(mem, site, target, &on_input, err));
    call_site(buf);
    CHECK(g_cb_calls == 1005);
    CHECK(remove_input_hook(err));
    VirtualFree(buf, 0, MEM_RELEASE);
}

}  // namespace

int main() {
    test_input_hook();
    return test_summary("input_hook_test");
}
