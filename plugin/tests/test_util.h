// Shared helpers for the plugin's offline tests (32-bit MinGW builds).
#pragma once
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <map>

#include "../src/mem.h"

static int g_fail = 0;
static int g_checks = 0;
#define CHECK(c)                                                          \
    do {                                                                  \
        ++g_checks;                                                       \
        if (!(c)) {                                                       \
            std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c);       \
            ++g_fail;                                                     \
        }                                                                 \
    } while (0)

static inline int test_summary(const char* name) {
    if (g_fail)
        std::printf("%s: %d of %d checks FAILED\n", name, g_fail, g_checks);
    else
        std::printf("%s: all %d checks passed\n", name, g_checks);
    return g_fail ? 1 : 0;
}

// Sparse fake 32-bit address space. A read fails (returns false) if any byte
// lies on an unmapped page, like a read of an invalid pointer in the game.
class FakeMemory : public nfsrl::IMemory {
public:
    bool read(uint32_t addr, void* out, size_t n) const override {
        ++reads;
        if ((uint64_t)addr + n > 0x100000000ull) return false;
        uint8_t* o = static_cast<uint8_t*>(out);
        for (size_t i = 0; i < n; ++i) {
            uint32_t a = addr + (uint32_t)i;
            auto it = pages_.find(a >> 12);
            if (it == pages_.end()) return false;
            o[i] = it->second[a & 0xFFF];
        }
        return true;
    }
    void write(uint32_t addr, const void* src, size_t n) {
        const uint8_t* s = static_cast<const uint8_t*>(src);
        for (size_t i = 0; i < n; ++i) {
            uint32_t a = addr + (uint32_t)i;
            auto it = pages_.find(a >> 12);
            if (it == pages_.end()) {
                std::array<uint8_t, 4096> z{};
                it = pages_.emplace(a >> 12, z).first;
            }
            it->second[a & 0xFFF] = s[i];
        }
    }
    void u8(uint32_t a, uint8_t v) { write(a, &v, 1); }
    void u32(uint32_t a, uint32_t v) { write(a, &v, 4); }
    void i32(uint32_t a, int32_t v) { write(a, &v, 4); }
    void f32(uint32_t a, float v) { write(a, &v, 4); }
    void vec3(uint32_t a, float x, float y, float z) {
        float v[3] = {x, y, z};
        write(a, v, sizeof v);
    }
    void unmap(uint32_t a) { pages_.erase(a >> 12); }
    mutable int reads = 0;

private:
    std::map<uint32_t, std::array<uint8_t, 4096>> pages_;
};
