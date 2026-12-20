#include "plugin.h"

#include <windows.h>

#include <algorithm>

#include "controls.h"
#include "game_state.h"
#include "hook.h"
#include "input_hook.h"
#include "log.h"
#include "protocol.h"
#include "server.h"

namespace nfsrl {
namespace {

constexpr long STATS_EVERY_FRAMES = 18000;  // ~5 min at 60 fps

const IMemory* g_mem = nullptr;
TcpServer* g_server = nullptr;
Controls* g_controls = nullptr;
LiveGameActions g_live_actions;
bool g_input_hooked = false;
StateTracker g_tracker;
volatile long g_frames = 0;
bool g_active = false;
uint16_t g_last_port = 0;
std::string g_last_state;
long g_encode_failures = 0;
long g_commands = 0;
bool g_action_logged = false;
bool g_last_full_speed = false;
ResetState g_last_reset = ResetState::Idle;
int g_last_reset_failures = 0;

double now_s() {
    static LARGE_INTEGER freq = [] {
        LARGE_INTEGER f;
        QueryPerformanceFrequency(&f);
        return f;
    }();
    LARGE_INTEGER t;
    QueryPerformanceCounter(&t);
    return (double)t.QuadPart / (double)freq.QuadPart;
}

const char* reset_name(ResetState r) {
    return r == ResetState::Idle ? "idle" : r == ResetState::Pending ? "pending" : "in flight";
}

// Once per sim tick, right after the game fetched its own input.
void on_input() {
    if (g_controls) g_controls->inject(now_s());
}

void handle_command(const Command& c, double now) {
    ++g_commands;
    switch (c.type) {
        case CommandType::Action:
            if (!g_action_logged) {
                g_action_logged = true;
                log_line("first action command: controls active");
            }
            break;
        case CommandType::Reset: log_line("reset requested"); break;
        case CommandType::Timescale: break;  // logged below with the effective value
        case CommandType::None: break;
    }
    g_controls->on_command(c, now);
    if (c.type == CommandType::Timescale)
        log_line("timescale requested %.3f -> %.3f (max %.1f)", c.timescale, g_controls->time_scale(),
                 MAX_TIMESCALE);
}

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
    double now = now_s();
    Command c;
    while (g_server->poll_command(c)) handle_command(c, now);
    bool connected = g_server->stats().client_connected;
    double pace_s = g_controls->on_frame(now, connected, s.race_state);
    if (g_controls->full_speed_on() != g_last_full_speed) {
        g_last_full_speed = g_controls->full_speed_on();
        log_line("full speed mode %s (time scale %.3f)", g_last_full_speed ? "ON" : "off",
                 g_controls->time_scale());
    }
    if (g_controls->reset_state() != g_last_reset) {
        g_last_reset = g_controls->reset_state();
        log_line("reset: %s (race_state %s)", reset_name(g_last_reset), s.race_state.c_str());
    }
    if (g_controls->reset_failures() != g_last_reset_failures) {
        g_last_reset_failures = g_controls->reset_failures();
        log_line("reset FAILED: the restart was not seen after %d attempts (%d failures so far)",
                 RESET_MAX_ATTEMPTS, g_last_reset_failures);
    }
    if (pace_s > 0) Sleep((DWORD)(std::min(pace_s, 0.1) * 1000.0 + 0.5));  // hold the requested time scale
    if (n % STATS_EVERY_FRAMES == 0) {
        TcpServer::Stats st = g_server->stats();
        log_line("stats: frames=%ld published=%ld sent=%ld clients=%ld connected=%d cmds=%ld",
                 n, st.published, st.sent, st.clients, st.client_connected ? 1 : 0, g_commands);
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
    static IGameActions* default_actions = &g_live_actions;
    g_controls = new Controls(*g_mem, cfg.writer ? *cfg.writer : static_cast<IMemoryWriter&>(process_memory),
                              cfg.actions ? *cfg.actions : *default_actions);
    g_tracker = StateTracker();
    g_frames = 0;
    g_last_state.clear();
    g_encode_failures = g_commands = 0;
    g_action_logged = false;
    g_last_full_speed = false;
    g_last_reset = ResetState::Idle;
    g_last_reset_failures = 0;

    std::string err;
    // When another mod already redirected the call, we chain in front of it: our stub ends by jumping
    // to its stub, which goes on to call MainLoop as before.
    uint32_t frame_target = r.callsite_chained ? r.chained_target : cfg.version.callsite_target;
    if (!install_frame_hook(*g_mem, cfg.version.callsite, frame_target, &on_frame, err)) {
        log_line("REFUSED to patch: hook not installed: %s", err.c_str());
        delete g_server;
        g_server = nullptr;
        delete g_controls;
        g_controls = nullptr;
        return false;
    }
    log_line("hook installed: call at 0x%08X -> frame stub -> 0x%08X%s", cfg.version.callsite, frame_target,
             r.callsite_chained ? " (chained in front of another mod)" : "");
    if (cfg.input_site) {
        std::string ierr;
        g_input_hooked = install_input_hook(*g_mem, cfg.input_site, cfg.input_target, &on_input, ierr);
        if (g_input_hooked)
            log_line("input hook installed: push at 0x%08X -> input stub -> 0x%08X", cfg.input_site,
                     cfg.input_target);
        else
            log_line("input hook NOT installed (actions will have no effect): %s", ierr.c_str());
    }
    if (!g_server->start(cfg.port, cfg.bind_ip.c_str())) {
        log_line("server thread could not be created; removing the hooks");
        remove_input_hook(err);
        g_input_hooked = false;
        bool frame_removed = remove_frame_hook(err);
        delete g_server;
        g_server = nullptr;
        if (frame_removed) {  // a frame callback could still reach the controls otherwise
            delete g_controls;
            g_controls = nullptr;
        }
        return false;
    }
    log_line("server thread started for %s:%u (state export and controls)",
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
    bool input_removed = true;
    if (g_input_hooked) {
        input_removed = remove_input_hook(err);
        if (input_removed) g_input_hooked = false;
        else log_line("input hook not removed: %s", err.c_str());
    }
    bool removed = remove_frame_hook(err);
    if (g_controls && !process_terminating) g_controls->shutdown();  // normal rendering back on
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
        if (input_removed) {
            delete g_controls;
            g_controls = nullptr;
        }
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
