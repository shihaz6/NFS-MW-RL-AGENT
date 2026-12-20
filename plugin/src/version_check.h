// Build gate: the plugin patches nothing unless speed.exe is exactly the
// v1.3 build documented in docs/recon/version.md.
#pragma once
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "mem.h"

namespace nfsrl {

constexpr char EXPECTED_SPEED_EXE_SHA256[] =
    "80774c2e5d619b4f120b48d4462896fd504c263399d203a238769cffde1d253c";
constexpr uintptr_t EXPECTED_IMAGE_BASE = 0x400000;  // no ASLR in this build
constexpr uint32_t MAINLOOP_ADDR = 0x663D30;          // MainLoop entry
constexpr uint8_t MAINLOOP_SIG[8] = {0xE8, 0x0B, 0x91, 0xDF, 0xFF, 0xE8, 0x16, 0x39};
constexpr uint32_t MAINLOOP_CALLSITE = 0x66667D;      // main: E8 AE D6 FF FF -> MainLoop

std::string sha256_hex(const void* data, size_t n);
bool sha256_file_hex(const std::wstring& path, std::string& hex_out);

struct VersionCheckInput {
    std::wstring exe_path;
    uintptr_t image_base = 0;
    uintptr_t expected_image_base = EXPECTED_IMAGE_BASE;
    std::string expected_sha256 = EXPECTED_SPEED_EXE_SHA256;
    uint32_t mainloop_addr = MAINLOOP_ADDR;
    std::vector<uint8_t> mainloop_sig{MAINLOOP_SIG, MAINLOOP_SIG + sizeof MAINLOOP_SIG};
    uint32_t callsite = MAINLOOP_CALLSITE;
    uint32_t callsite_target = MAINLOOP_ADDR;
    // Accept a call site that another ASI (e.g. the widescreen fix) already redirected: our
    // stub is chained in front of its stub, which keeps calling MainLoop. The target must be readable.
    bool allow_chained_callsite = false;
};

struct VersionReport {
    bool hash_ok = false, base_ok = false, sig_ok = false, callsite_ok = false;
    bool callsite_chained = false;   // callsite_ok because another module's call target was accepted
    uint32_t chained_target = 0;     // that target; hook it instead of MainLoop
    std::string actual_sha256;  // empty if the file could not be read
    std::string detail;         // human-readable reasons, for nfsrl.log
    bool allow_patch() const { return hash_ok && base_ok && sig_ok && callsite_ok; }
};

// All four checks must pass: file SHA-256, image base, MainLoop entry bytes
// in memory, and the original `call MainLoop` bytes at the hook site.
VersionReport check_version(const IMemory& m, const VersionCheckInput& in);

}  // namespace nfsrl
