// nfsrl.asi entry point (loaded by Ultimate ASI Loader from game\scripts\).
// On load: open nfsrl.log next to speed.exe, log "nfsrl loaded", verify the
// build and either refuse (log only, patch nothing) or install the per-frame
// hook and start the TCP server on 127.0.0.1:5555.
#include <windows.h>

#include <string>

#include "log.h"
#include "plugin.h"
#include "version_check.h"

namespace {

std::wstring module_path(HMODULE m) {
    std::wstring buf(32768, L'\0');
    DWORD n = GetModuleFileNameW(m, &buf[0], (DWORD)buf.size());
    buf.resize(n);
    return buf;
}

std::wstring dir_of(const std::wstring& p) {
    size_t i = p.find_last_of(L"\\/");
    return i == std::wstring::npos ? std::wstring() : p.substr(0, i + 1);
}

void attach(HINSTANCE inst) {
    std::wstring exe = module_path(nullptr);
    nfsrl::log_open(dir_of(exe) + L"nfsrl.log");
    nfsrl::log_line("nfsrl loaded (built " __DATE__ " " __TIME__ ") module=%ls host=%ls",
                    module_path(inst).c_str(), exe.c_str());

    static nfsrl::ProcessMemory mem;
    nfsrl::PluginConfig cfg;
    cfg.version.exe_path = exe;
    cfg.version.image_base = (uintptr_t)GetModuleHandleW(nullptr);
    cfg.mem = &mem;
    cfg.version.allow_chained_callsite = true;  // coexist with the widescreen ASI, which hooks the same call
    cfg.input_site = 0x6F0F0F;    // push DoFetchInput in SimSystem::OnTask (docs/recon/hooks.md)
    cfg.input_target = 0x6E8AC0;  // DoFetchInput
#ifdef NFSRL_FORCE_WRONG_HASH
    // Self-test build (nfsrl_wronghash.asi): must always refuse.
    cfg.version.expected_sha256 = std::string(64, '0');
    nfsrl::log_line("SELF-TEST BUILD: expected SHA-256 deliberately wrong; the plugin must refuse");
#endif
    nfsrl::plugin_start(cfg);
}

}  // namespace

extern "C" BOOL WINAPI DllMain(HINSTANCE inst, DWORD reason, LPVOID reserved) {
    try {
        if (reason == DLL_PROCESS_ATTACH) {
            DisableThreadLibraryCalls(inst);
            attach(inst);
        } else if (reason == DLL_PROCESS_DETACH) {
            bool terminating = reserved != nullptr;
            nfsrl::plugin_stop(terminating);
            nfsrl::log_line_nowait("nfsrl unloading (%s)", terminating ? "process exit" : "FreeLibrary");
            if (!terminating) nfsrl::log_close();
        }
    } catch (...) {
        // Never let an exception escape into the loader; the game keeps running.
    }
    return TRUE;
}
