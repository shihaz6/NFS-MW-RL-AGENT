#include "version_check.h"

#include <windows.h>

#include <cstdio>
#include <cstring>

namespace nfsrl {
namespace {

// ---- SHA-256 (FIPS 180-4) ---------------------------------------------------
struct Sha256 {
    uint32_t h[8] = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a,
                     0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
    uint8_t buf[64];
    size_t used = 0;
    uint64_t total = 0;

    static uint32_t rotr(uint32_t x, int n) { return (x >> n) | (x << (32 - n)); }

    void block(const uint8_t* p) {
        static const uint32_t k[64] = {
            0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4,
            0xab1c5ed5, 0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe,
            0x9bdc06a7, 0xc19bf174, 0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f,
            0x4a7484aa, 0x5cb0a9dc, 0x76f988da, 0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7,
            0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967, 0x27b70a85, 0x2e1b2138, 0x4d2c6dfc,
            0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85, 0xa2bfe8a1, 0xa81a664b,
            0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070, 0x19a4c116,
            0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
            0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7,
            0xc67178f2};
        uint32_t w[64];
        for (int i = 0; i < 16; ++i)
            w[i] = (uint32_t)p[4 * i] << 24 | (uint32_t)p[4 * i + 1] << 16 |
                   (uint32_t)p[4 * i + 2] << 8 | (uint32_t)p[4 * i + 3];
        for (int i = 16; i < 64; ++i) {
            uint32_t s0 = rotr(w[i - 15], 7) ^ rotr(w[i - 15], 18) ^ (w[i - 15] >> 3);
            uint32_t s1 = rotr(w[i - 2], 17) ^ rotr(w[i - 2], 19) ^ (w[i - 2] >> 10);
            w[i] = w[i - 16] + s0 + w[i - 7] + s1;
        }
        uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4], f = h[5], g = h[6], hh = h[7];
        for (int i = 0; i < 64; ++i) {
            uint32_t t1 = hh + (rotr(e, 6) ^ rotr(e, 11) ^ rotr(e, 25)) + ((e & f) ^ (~e & g)) + k[i] + w[i];
            uint32_t t2 = (rotr(a, 2) ^ rotr(a, 13) ^ rotr(a, 22)) + ((a & b) ^ (a & c) ^ (b & c));
            hh = g; g = f; f = e; e = d + t1; d = c; c = b; b = a; a = t1 + t2;
        }
        h[0] += a; h[1] += b; h[2] += c; h[3] += d; h[4] += e; h[5] += f; h[6] += g; h[7] += hh;
    }

    void update(const void* data, size_t n) {
        const uint8_t* p = static_cast<const uint8_t*>(data);
        total += n;
        while (n > 0) {
            size_t take = 64 - used < n ? 64 - used : n;
            std::memcpy(buf + used, p, take);
            used += take;
            p += take;
            n -= take;
            if (used == 64) {
                block(buf);
                used = 0;
            }
        }
    }

    std::string hex() {
        uint64_t bits = total * 8;
        uint8_t pad = 0x80;
        update(&pad, 1);
        uint8_t zero = 0;
        while (used != 56) update(&zero, 1);
        uint8_t len[8];
        for (int i = 0; i < 8; ++i) len[i] = (uint8_t)(bits >> (56 - 8 * i));
        update(len, 8);
        char out[65];
        for (int i = 0; i < 8; ++i) std::snprintf(out + 8 * i, 9, "%08x", (unsigned)h[i]);
        return std::string(out, 64);
    }
};

std::string hex_bytes(const uint8_t* b, size_t n) {
    std::string s;
    char t[4];
    for (size_t i = 0; i < n; ++i) {
        std::snprintf(t, sizeof t, i ? " %02X" : "%02X", b[i]);
        s += t;
    }
    return s;
}

}  // namespace

std::string sha256_hex(const void* data, size_t n) {
    Sha256 s;
    s.update(data, n);
    return s.hex();
}

bool sha256_file_hex(const std::wstring& path, std::string& hex_out) {
    HANDLE f = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                           OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if (f == INVALID_HANDLE_VALUE) return false;
    Sha256 s;
    static thread_local uint8_t buf[1 << 16];
    bool ok = true;
    for (;;) {
        DWORD got = 0;
        if (!ReadFile(f, buf, sizeof buf, &got, nullptr)) {
            ok = false;
            break;
        }
        if (got == 0) break;
        s.update(buf, got);
    }
    CloseHandle(f);
    if (ok) hex_out = s.hex();
    return ok;
}

VersionReport check_version(const IMemory& m, const VersionCheckInput& in) {
    VersionReport r;
    std::string why;
    if (sha256_file_hex(in.exe_path, r.actual_sha256)) {
        r.hash_ok = r.actual_sha256 == in.expected_sha256;
        if (!r.hash_ok) why += "SHA-256 mismatch (got " + r.actual_sha256 + "); ";
    } else {
        why += "SHA-256: cannot read the executable file; ";
    }
    r.base_ok = in.image_base == in.expected_image_base;
    if (!r.base_ok) why += "image base is not the expected one (relocated); ";

    std::vector<uint8_t> sig(in.mainloop_sig.size());
    bool sig_read = !sig.empty() && valid_ptr(in.mainloop_addr) &&
                    m.read(in.mainloop_addr, sig.data(), sig.size());
    r.sig_ok = sig_read && sig == in.mainloop_sig;
    if (!r.sig_ok) {
        char t[64];
        std::snprintf(t, sizeof t, "MainLoop signature at 0x%08X ", in.mainloop_addr);
        why += t;
        why += sig_read ? "differs (" + hex_bytes(sig.data(), sig.size()) + "); " : "unreadable; ";
    }

    uint8_t site[5];
    bool site_read = valid_ptr(in.callsite) && m.read(in.callsite, site, sizeof site);
    if (site_read) {
        int32_t rel;
        std::memcpy(&rel, site + 1, 4);
        uint32_t target = in.callsite + 5 + (uint32_t)rel;
        r.callsite_ok = site[0] == 0xE8 && target == in.callsite_target;
        uint8_t probe;
        if (!r.callsite_ok && site[0] == 0xE8 && in.allow_chained_callsite && rd(m, target, probe)) {
            r.callsite_ok = r.callsite_chained = true;
            r.chained_target = target;
            char t[96];
            std::snprintf(t, sizeof t, "call site at 0x%08X is chained: another module hooked it (-> 0x%08X); ",
                          in.callsite, target);
            why += t;
        }
    }
    if (!r.callsite_ok) {
        char t[64];
        std::snprintf(t, sizeof t, "call site at 0x%08X ", in.callsite);
        why += t;
        why += site_read ? "has unexpected bytes (" + hex_bytes(site, 5) +
                               ", another mod may have hooked it); "
                         : "unreadable; ";
    }
    r.detail = why.empty() ? "all checks passed" : why;
    return r;
}

}  // namespace nfsrl
