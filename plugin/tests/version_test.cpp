// Offline tests of SHA-256 and of the refuse-to-patch decision.
// Optional argv[1]: path to the real game\speed.exe, checked against the v1.3 hash.
#include <windows.h>

#include <cstdio>
#include <string>

#include "../src/version_check.h"
#include "test_util.h"

using namespace nfsrl;

namespace {

void test_sha256_vectors() {
    CHECK(sha256_hex("", 0) == "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
    CHECK(sha256_hex("abc", 3) == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
    const char* m = "abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq";
    CHECK(sha256_hex(m, strlen(m)) == "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1");
    std::string a(1000000, 'a');
    CHECK(sha256_hex(a.data(), a.size()) == "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0");
}

std::wstring temp_file(const char* content) {
    wchar_t dir[MAX_PATH], path[MAX_PATH];
    GetTempPathW(MAX_PATH, dir);
    GetTempFileNameW(dir, L"nfs", 0, path);
    FILE* f = _wfopen(path, L"wb");
    fwrite(content, 1, strlen(content), f);
    fclose(f);
    return path;
}

VersionCheckInput good_input(FakeMemory& m, const std::wstring& file) {
    VersionCheckInput in;
    in.exe_path = file;
    in.image_base = 0x400000;
    in.expected_image_base = 0x400000;
    in.expected_sha256 = sha256_hex("abc", 3);
    in.mainloop_addr = 0x663D30;
    in.mainloop_sig = {0xE8, 0x0B, 0x91, 0xDF, 0xFF, 0xE8, 0x16, 0x39};
    in.callsite = 0x66667D;
    in.callsite_target = 0x663D30;
    uint8_t site[5] = {0xE8, 0xAE, 0xD6, 0xFF, 0xFF};
    m.write(0x66667D, site, 5);
    m.write(0x663D30, in.mainloop_sig.data(), in.mainloop_sig.size());
    return in;
}

void test_decision() {
    std::wstring f = temp_file("abc");
    {
        FakeMemory m;
        VersionReport r = check_version(m, good_input(m, f));
        CHECK(r.hash_ok && r.base_ok && r.sig_ok && r.callsite_ok && r.allow_patch());
        CHECK(r.actual_sha256 == sha256_hex("abc", 3));
    }
    {   // wrong hash
        FakeMemory m;
        VersionCheckInput in = good_input(m, f);
        in.expected_sha256 = std::string(64, '0');
        VersionReport r = check_version(m, in);
        CHECK(!r.hash_ok && !r.allow_patch());
        CHECK(r.detail.find("SHA-256") != std::string::npos);
    }
    {   // exe unreadable
        FakeMemory m;
        VersionCheckInput in = good_input(m, f);
        in.exe_path = L"Z:\\definitely\\missing\\speed.exe";
        CHECK(!check_version(m, in).allow_patch());
    }
    {   // relocated image
        FakeMemory m;
        VersionCheckInput in = good_input(m, f);
        in.image_base = 0x10000000;
        VersionReport r = check_version(m, in);
        CHECK(!r.base_ok && !r.allow_patch());
    }
    {   // MainLoop signature differs
        FakeMemory m;
        VersionCheckInput in = good_input(m, f);
        m.u8(0x663D31, 0x90);
        VersionReport r = check_version(m, in);
        CHECK(!r.sig_ok && !r.allow_patch());
    }
    {   // call site already patched by someone else
        FakeMemory m;
        VersionCheckInput in = good_input(m, f);
        m.u32(0x66667E, 0x12345678);
        VersionReport r = check_version(m, in);
        CHECK(!r.callsite_ok && !r.allow_patch());
        CHECK(r.detail.find("call site") != std::string::npos);
    }
    {   // another mod hooked the call: refused by default, accepted (chained) when allowed
        FakeMemory m;
        VersionCheckInput in = good_input(m, f);
        uint32_t other = 0x710CCF60;  // e.g. the widescreen ASI's stub
        uint8_t code[4] = {0x55, 0x8B, 0xEC, 0xC3};
        m.write(other, code, 4);
        m.i32(0x66667E, (int32_t)(other - (0x66667D + 5)));
        CHECK(!check_version(m, in).allow_patch());
        in.allow_chained_callsite = true;
        VersionReport r = check_version(m, in);
        CHECK(r.callsite_ok && r.callsite_chained && r.chained_target == other && r.allow_patch());
        CHECK(r.detail.find("chained") != std::string::npos);
        // the chained target must be readable code
        FakeMemory m2;
        VersionCheckInput in2 = good_input(m2, f);
        in2.allow_chained_callsite = true;
        m2.i32(0x66667E, (int32_t)(other - (0x66667D + 5)));
        CHECK(!check_version(m2, in2).allow_patch());
        // an untouched call site is not reported as chained
        FakeMemory m3;
        VersionCheckInput in3 = good_input(m3, f);
        in3.allow_chained_callsite = true;
        VersionReport r3 = check_version(m3, in3);
        CHECK(r3.allow_patch() && !r3.callsite_chained);
        // not a call instruction: refused even when chaining is allowed
        m.u8(0x66667D, 0x90);
        CHECK(!check_version(m, in).allow_patch());
        // the other checks still apply
        FakeMemory m4;
        VersionCheckInput in4 = good_input(m4, f);
        in4.allow_chained_callsite = true;
        m4.i32(0x66667E, (int32_t)(other - (0x66667D + 5)));
        m4.write(other, code, 4);
        m4.u8(0x663D31, 0x90);  // MainLoop signature differs
        CHECK(!check_version(m4, in4).allow_patch());
    }
    {   // nothing mapped: refuse, no crash
        FakeMemory m;
        FakeMemory empty;
        VersionCheckInput in = good_input(m, f);
        CHECK(!check_version(empty, in).allow_patch());
    }
    DeleteFileW(f.c_str());
}

void test_real_exe(const char* path) {
    std::wstring w(path, path + strlen(path));
    std::string hex;
    CHECK(sha256_file_hex(w, hex));
    std::printf("  %s sha256=%s\n", path, hex.c_str());
    CHECK(hex == EXPECTED_SPEED_EXE_SHA256);
}

}  // namespace

int main(int argc, char** argv) {
    test_sha256_vectors();
    test_decision();
    if (argc > 1) test_real_exe(argv[1]);
    return test_summary("version_test");
}
