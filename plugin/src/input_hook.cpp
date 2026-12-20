#include "input_hook.h"

#include <windows.h>

#include <cstdio>
#include <cstring>

// Symbols shared with the assembly stub (fixed assembler names, no mangling).
extern "C" {
__attribute__((used)) uint32_t nfsrl_input_target_var __asm__("nfsrl_input_target") = 0;
__attribute__((used)) uint32_t nfsrl_input_ret_var __asm__("nfsrl_input_ret") = 0;
__attribute__((used)) uint32_t nfsrl_input_busy_var __asm__("nfsrl_input_busy") = 0;
void nfsrl_input_stub() __asm__("nfsrl_input_stub");
void nfsrl_input_after() __asm__("nfsrl_input_after");
void nfsrl_input_dispatch() __asm__("nfsrl_input_dispatch");
}

// Entered in place of the original function pointer: [esp] = ForEach's return
// address, [esp+4] = the argument. Only memory operands touch state before the
// jump, so every register the original expects is untouched. After the
// original returns (cdecl `ret` or stdcall `ret N`) the stack is exactly the
// post-call stack, so jumping to the saved return address finishes the call.
asm(R"(
    .text
    .globl nfsrl_input_stub
    .p2align 4
nfsrl_input_stub:
    cmpl $0, nfsrl_input_busy
    jne 1f
    movl $1, nfsrl_input_busy
    popl nfsrl_input_ret
    pushl $nfsrl_input_after
1:  jmp *nfsrl_input_target

    .p2align 4
nfsrl_input_after:
    pushal
    pushfl
    subl $32, %esp
    fnstenv (%esp)
    stmxcsr 28(%esp)
    call nfsrl_input_dispatch
    ldmxcsr 28(%esp)
    fldenv (%esp)
    addl $32, %esp
    popfl
    popal
    movl $0, nfsrl_input_busy
    jmp *nfsrl_input_ret
)");

namespace nfsrl {
namespace {

InputCallback g_cb = nullptr;
volatile long g_exceptions = 0;
uint32_t g_site = 0;
uint32_t g_orig_fn = 0;
bool g_installed = false;

bool write_fn(uint32_t site, uint32_t fn, std::string& err) {
    void* p = (void*)(uintptr_t)(site + 1);
    DWORD old = 0;
    if (!VirtualProtect(p, 4, PAGE_EXECUTE_READWRITE, &old)) {
        err = "VirtualProtect failed (error " + std::to_string(GetLastError()) + ")";
        return false;
    }
    std::memcpy(p, &fn, 4);
    DWORD tmp;
    VirtualProtect(p, 4, old, &tmp);
    FlushInstructionCache(GetCurrentProcess(), (void*)(uintptr_t)site, 5);
    return true;
}

uint32_t stub_addr() { return (uint32_t)(uintptr_t)&nfsrl_input_stub; }

}  // namespace
}  // namespace nfsrl

extern "C" __attribute__((used, force_align_arg_pointer)) void nfsrl_input_dispatch() {
    unsigned short cw = 0x027F;  // default: all exceptions masked, 53-bit precision
    unsigned int mx = 0x1F80;    // default MXCSR
    asm volatile("fldcw %0" : : "m"(cw));
    asm volatile("ldmxcsr %0" : : "m"(mx));
    nfsrl::InputCallback cb = nfsrl::g_cb;
    if (!cb) return;
    try {
        cb();
    } catch (...) {
        InterlockedIncrement(&nfsrl::g_exceptions);  // never unwind into game code
    }
}

namespace nfsrl {

bool install_input_hook(const IMemory& m, uint32_t site, uint32_t expected_fn, InputCallback cb,
                        std::string& err) {
    if (g_installed) {
        err = "an input hook is already installed";
        return false;
    }
    uint8_t b[5];
    if (!valid_ptr(site) || !m.read(site, b, sizeof b)) {
        err = "input hook site unreadable";
        return false;
    }
    uint32_t fn;
    std::memcpy(&fn, b + 1, 4);
    if (b[0] != 0x68 || fn != expected_fn) {
        char msg[160];
        std::snprintf(msg, sizeof msg,
                      "unexpected bytes at input hook site 0x%08X: %02X %02X %02X %02X %02X (want 68 -> 0x%08X)",
                      site, b[0], b[1], b[2], b[3], b[4], expected_fn);
        err = msg;
        return false;
    }
    g_cb = cb;
    nfsrl_input_target_var = fn;  // stub is ready before the site points at it
    nfsrl_input_busy_var = 0;
    if (!write_fn(site, stub_addr(), err)) return false;
    g_site = site;
    g_orig_fn = fn;
    g_installed = true;
    return true;
}

bool remove_input_hook(std::string& err) {
    if (!g_installed) return true;
    uint32_t cur;
    std::memcpy(&cur, (const void*)(uintptr_t)(g_site + 1), 4);
    if (cur != stub_addr()) {
        err = "input hook site was re-patched by another module; left untouched";
        return false;
    }
    if (!write_fn(g_site, g_orig_fn, err)) return false;
    g_installed = false;
    g_cb = nullptr;  // nfsrl_input_target keeps the original for any in-flight stub
    return true;
}

bool input_hook_installed() { return g_installed; }

long input_hook_exceptions() { return g_exceptions; }

}  // namespace nfsrl
