#include "plugin.h"

#include <windows.h>

#include "game_state.h"
#include "hook.h"
#include "log.h"
#include "protocol.h"
#include "server.h"

namespace nfsrl {
namespace {

constexpr long STATS_EVERY_FRAMES = 18000;  // ~5 min at 60 fps

const IMemory* g_mem = nullptr;
TcpServer* g_server = nullptr;
StateTracker g_tracker;
volatile long g_frames = 0;
bool g_active = false;
uint16_t g_last_port = 0;
std::string g_last_state;
long g_encode_failures = 0;
long g_ignored_commands = 0;

// Runs on the game thread once per main-loop pass, before MainLoop.
// Never blocks: memory reads are ReadProcessMemory on our own process,
// publish() / poll_command() only try-lock in-memory queues.
void on_frame() {
    long n = InterlockedIncrement(&g_frames);
    GameState s = read_game_state(*g_mem, g_tracker);
    if (s.race_state != g_last_state) {
        log_line("race_state %s -> %s (frame %lld, t=%.3f, racers=%d, laps=%d)",
                 g_last_state.empty() ? "(start)" : g_last_state.c_str(), s.race_state.c_str(), s.frame,
                 s.t, s.num_racers, s.laps);
        g_last_state = s.race_state;
    }
    // `collided` is latched until a frame carrying it has been taken by the
    // server thread, so a slower client cannot miss it (publish_state).
    bool encode_failed = false;
    g_server->publish_state(s, &encode_failed);
    if (encode_failed) {  // non-finite value slipped through: frame skipped, never send fakes
        if (++g_encode_failures <= 5 || g_encode_failures % 1000 == 0)
            log_line("encode_state failed (non-finite field), frame %lld skipped (%ld so far)", s.frame,
                     g_encode_failures);
    }
    Command c;
    while (g_server->poll_command(c)) {
        if (g_ignored_commands++ == 0)
            log_line("command received; controls are not implemented yet (Task 5), ignoring");
    }
    if (n % STATS_EVERY_FRAMES == 0) {
        TcpServer::Stats st = g_server->stats();
        log_line("stats: frames=%ld published=%ld sent=%ld clients=%ld connected=%d ignored_cmds=%ld",
                 n, st.published, st.sent, st.clients, st.client_connected ? 1 : 0, g_ignored_commands);
    }
}

}  // namespace

bool plugin_start(const PluginConfig& cfg) {
    if (g_active) return true;
    static ProcessMemory process_memory;
    g_mem = cfg.mem ? cfg.mem : &process_memory;

    VersionReport r = check_version(*g_mem, cfg.version);
    log_line("version check: sha256=%s hash=%s image_base=%s mainloop_sig=%s callsite=%s",
             r.actual_sha256.empty() ? "(unreadable)" : r.actual_sha256.c_str(), r.hash_ok ? "ok" : "MISMATCH",
             r.base_ok ? "ok" : "MISMATCH", r.sig_ok ? "ok" : "MISMATCH", r.callsite_ok ? "ok" : "MISMATCH");
    if (!r.allow_patch()) {
        log_line("REFUSED to patch: %s-- plugin inactive, the game runs unmodified", r.detail.c_str());
        return false;
    }

    g_server = new TcpServer();
    g_tracker = StateTracker();
    g_frames = 0;
    g_last_state.clear();
    g_encode_failures = g_ignored_commands = 0;

    std::string err;
    if (!install_frame_hook(*g_mem, cfg.version.callsite, cfg.version.callsite_target, &on_frame, err)) {
        log_line("REFUSED to patch: hook not installed: %s", err.c_str());
        delete g_server;
        g_server = nullptr;
        return false;
    }
    log_line("hook installed: call at 0x%08X -> frame stub -> 0x%08X", cfg.version.callsite,
             cfg.version.callsite_target);
    if (!g_server->start(cfg.port, cfg.bind_ip.c_str())) {
        log_line("server thread could not be created; removing the hook");
        remove_frame_hook(err);
        delete g_server;
        g_server = nullptr;
        return false;
    }
    log_line("server thread started for %s:%u (state export only; controls come in Task 5)",
             cfg.bind_ip.c_str(), (unsigned)cfg.port);
    if (cfg.pin_module) {
        HMODULE self = nullptr;
        if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN,
                                reinterpret_cast<LPCWSTR>(reinterpret_cast<void*>(&plugin_start)), &self))
            log_line("warning: could not pin the module (error %lu)", GetLastError());
    }
    g_active = true;
    return true;
}

void plugin_stop(bool process_terminating) {
    if (!g_active) return;
    std::string err;
    bool removed = remove_frame_hook(err);
    if (process_terminating) {
        // Other threads are already gone; never wait on them here.
        if (removed)
            log_line_nowait("hook removed, original call bytes restored");
        else
            log_line_nowait("hook not removed: %s", err.c_str());
        g_active = false;
        return;  // g_server intentionally left: its thread no longer exists
    }
    if (removed)
        log_line("hook removed, original call bytes restored");
    else
        log_line("hook not removed: %s", err.c_str());
    g_last_port = g_server->port();
    g_server->stop();
    if (removed) {  // only free what no frame callback can reach any more
        delete g_server;
        g_server = nullptr;
    }
    g_active = false;
}

PluginStatus plugin_status() {
    PluginStatus s;
    s.active = g_active;
    s.frames = g_frames;
    s.port = (g_server && g_active) ? g_server->port() : g_last_port;
    return s;
}

bool plugin_wait_listening(int timeout_ms) {
    if (!g_server || !g_server->wait_listening(timeout_ms)) return false;
    g_last_port = g_server->port();
    return true;
}

}  // namespace nfsrl
