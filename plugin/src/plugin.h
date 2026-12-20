// Plugin core, independent of DllMain so it can be tested offline:
// version gate -> per-frame hook -> state read + encode -> TCP server.
#pragma once
#include <cstdint>
#include <string>

#include "controls.h"
#include "mem.h"
#include "version_check.h"

namespace nfsrl {

struct PluginConfig {
    VersionCheckInput version;           // what to verify and where to hook
    uint16_t port = 5555;                // 0 = ephemeral (tests)
    std::string bind_ip = "127.0.0.1";
    const IMemory* mem = nullptr;        // game memory reader (ProcessMemory in the game)
    bool pin_module = true;              // keep the DLL mapped while hooked
    // Controls. input_site = the `push DoFetchInput` in SimSystem::OnTask (0 = no input hook, tests).
    uint32_t input_site = 0;
    uint32_t input_target = 0;           // the function that push must hold (DoFetchInput)
    IMemoryWriter* writer = nullptr;     // game memory writer (default ProcessMemory)
    IGameActions* actions = nullptr;     // restart events (default LiveGameActions)
};

// Verifies the build; on any mismatch logs "REFUSED ..." and patches nothing.
// Otherwise installs the frame hook and starts the server thread.
// Returns true when active. Safe from DllMain (no waiting, no Winsock calls).
bool plugin_start(const PluginConfig& cfg);
// Removes the hook (restoring the original bytes). With process_terminating
// the server thread is already gone and is not joined (loader lock);
// otherwise the server is stopped and joined.
void plugin_stop(bool process_terminating);

struct PluginStatus {
    bool active = false;
    long frames = 0;    // frame callbacks since the last start
    uint16_t port = 0;  // bound port of the current/last server
};
PluginStatus plugin_status();
bool plugin_wait_listening(int timeout_ms);

}  // namespace nfsrl
