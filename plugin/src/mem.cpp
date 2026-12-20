#include "mem.h"

#include <windows.h>

namespace nfsrl {

bool ProcessMemory::read(uint32_t addr, void* out, size_t n) const {
    if (n == 0) return true;
    if (addr < 0x10000u || (uint64_t)addr + n > 0x80000000ull) return false;
    SIZE_T got = 0;
    if (!ReadProcessMemory(GetCurrentProcess(), (LPCVOID)(uintptr_t)addr, out, n, &got)) return false;
    return got == n;
}

bool ProcessMemory::write(uint32_t addr, const void* src, size_t n) {
    if (n == 0) return true;
    if (addr < 0x10000u || (uint64_t)addr + n > 0x80000000ull) return false;
    SIZE_T put = 0;
    if (!WriteProcessMemory(GetCurrentProcess(), (LPVOID)(uintptr_t)addr, src, n, &put)) return false;
    return put == n;
}

}  // namespace nfsrl
