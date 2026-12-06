#include "hook.h"

#include <windows.h>

#include <cstdio>
#include <cstring>

// Symbols shared with the assembly stub (fixed assembler names, no mangling).
extern "C" {
__attribute__((used)) uint32_t nfsrl_hook_target_var __asm__("nfsrl_hook_target") = 0;
void nfsrl_frame_stub() __asm__("nfsrl_frame_stub");
void nfsrl_frame_dispatch() __asm__("nfsrl_frame_dispatch");
}

// Entered in place of the original call target, with the original return
// address on top of the stack and the caller's arguments below it.
// fnstenv/fldenv keep the whole x87 environment (control, status, tag words)
// and stmxcsr/ldmxcsr the SSE control/status, so our C++ code can neither
// change the game's FPU precision/rounding nor leave exception flags behind.
asm(R"(
    .text
    .globl nfsrl_frame_stub
    .p2align 4
nfsrl_frame_stub:
    pushal
    pushfl
    subl $32, %esp
    fnstenv (%esp)
    stmxcsr 28(%esp)
    call nfsrl_frame_dispatch
    ldmxcsr 28(%esp)
    fldenv (%esp)
    addl $32, %esp
    popfl
    popal
    jmp *nfsrl_hook_target
)");

namespace nfsrl {
namespace {

FrameCallback g_cb = nullptr;
volatile long g_exceptions = 0;
uint32_t g_site = 0;
int32_t g_orig_rel = 0;
bool g_installed = false;

int32_t stub_rel(uint32_t site) {
    return (int32_t)((uint32_t)(uintptr_t)&nfsrl_frame_stub - (site + 5));
}

bool write_rel(uint32_t site, int32_t rel, std::string& err) {
    void* p = (void*)(uintptr_t)(site + 1);
    DWORD old = 0;
    if (!VirtualProtect(p, 4, PAGE_EXECUTE_READWRITE, &old)) {
        err = "VirtualProtect failed (error " + std::to_string(GetLastError()) + ")";
        return false;
    }
    std::memcpy(p, &rel, 4);
    DWORD tmp;
    VirtualProtect(p, 4, old, &tmp);
    FlushInstructionCache(GetCurrentProcess(), (void*)(uintptr_t)site, 5);
    return true;
}

}  // namespace
}  // namespace nfsrl

extern "C" __attribute__((used, force_align_arg_pointer)) void nfsrl_frame_dispatch() {
    unsigned short cw = 0x027F;  // default: all exceptions masked, 53-bit precision
    unsigned int mx = 0x1F80;    // default MXCSR
    asm volatile("fldcw %0" : : "m"(cw));
    asm volatile("ldmxcsr %0" : : "m"(mx));
    nfsrl::FrameCallback cb = nfsrl::g_cb;
    if (!cb) return;
    try {
        cb();
    } catch (...) {
        InterlockedIncrement(&nfsrl::g_exceptions);  // never unwind into game code
    }
}

namespace nfsrl {

bool install_frame_hook(const IMemory& m, uint32_t site, uint32_t expected_target, FrameCallback cb,
                        std::string& err) {
    if (g_installed) {
        err = "a frame hook is already installed";
        return false;
    }
    uint8_t b[5];
    if (!valid_ptr(site) || !m.read(site, b, sizeof b)) {
        err = "call site unreadable";
        return false;
    }
    char msg[160];
    int32_t rel;
    std::memcpy(&rel, b + 1, 4);
    uint32_t target = site + 5 + (uint32_t)rel;
    if (b[0] != 0xE8 || target != expected_target) {
        std::snprintf(msg, sizeof msg,
                      "unexpected bytes at call site 0x%08X: %02X %02X %02X %02X %02X (want E8 -> 0x%08X)",
                      site, b[0], b[1], b[2], b[3], b[4], expected_target);
        err = msg;
        return false;
    }
    g_cb = cb;
    nfsrl_hook_target_var = target;  // stub is ready before the call site points at it
    if (!write_rel(site, stub_rel(site), err)) return false;
    g_site = site;
    g_orig_rel = rel;
    g_installed = true;
    return true;
}

bool remove_frame_hook(std::string& err) {
    if (!g_installed) return true;
    int32_t cur;
    std::memcpy(&cur, (const void*)(uintptr_t)(g_site + 1), 4);
    if (cur != stub_rel(g_site)) {
        err = "call site was re-patched by another module; left untouched";
        return false;
    }
    if (!write_rel(g_site, g_orig_rel, err)) return false;
    g_installed = false;
    g_cb = nullptr;  // nfsrl_hook_target keeps the original target for any in-flight stub
    return true;
}

bool frame_hook_installed() { return g_installed; }

long frame_hook_exceptions() { return g_exceptions; }

}  // namespace nfsrl
