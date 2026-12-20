// Fault-free reads of game memory. Every game read in the plugin goes through
// IMemory, so a null, stale or garbage pointer yields `false` instead of an
// access violation. Tests substitute a fake address space.
#pragma once
#include <cstddef>
#include <cstdint>

namespace nfsrl {

class IMemory {
public:
    virtual ~IMemory() = default;
    // Copies n bytes at absolute address addr into out. Returns false (and
    // never faults) if any byte is unreadable.
    virtual bool read(uint32_t addr, void* out, size_t n) const = 0;
};

// Same plausibility range as probe.py's valid_ptr(): user-mode, not the
// first 64 KiB (null page guard region).
inline bool valid_ptr(uint32_t p) { return p >= 0x10000u && p < 0x7FFF0000u; }

template <class T>
inline bool rd(const IMemory& m, uint32_t addr, T& out) {
    return valid_ptr(addr) && m.read(addr, &out, sizeof(T));
}

// Reads a pointer and requires it to look valid.
inline bool rd_ptr(const IMemory& m, uint32_t addr, uint32_t& out) {
    return rd(m, addr, out) && valid_ptr(out);
}

// Fault-free writes of game memory (player inputs, FullSpeedMode). The
// plugin writes only the fields listed in controls.h.
class IMemoryWriter {
public:
    virtual ~IMemoryWriter() = default;
    // Copies n bytes to absolute address addr. Returns false (and never
    // faults) if any byte is unwritable.
    virtual bool write(uint32_t addr, const void* src, size_t n) = 0;
};

// Live implementation for code running inside speed.exe:
// ReadProcessMemory / WriteProcessMemory on the current process, which report
// unreadable pages as an error instead of raising an exception (MinGW has no
// __try/__except).
class ProcessMemory : public IMemory, public IMemoryWriter {
public:
    bool read(uint32_t addr, void* out, size_t n) const override;
    bool write(uint32_t addr, const void* src, size_t n) override;
};

}  // namespace nfsrl
