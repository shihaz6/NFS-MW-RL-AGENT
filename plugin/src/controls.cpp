#include "controls.h"

#include <algorithm>
#include <cmath>
#include <cstring>

#include "game_state.h"

namespace nfsrl {

// Largest time scale the plugin will apply, whatever the client asks for.
const double MAX_TIMESCALE = 4.0;

double clamp_timescale(double requested) {
    if (!std::isfinite(requested)) return std::isinf(requested) && requested > 0 ? MAX_TIMESCALE : 1.0;
    return std::min(std::max(requested, 1.0), MAX_TIMESCALE);
}

double Pacer::next(double now_s, double budget_s) {
    if (!std::isfinite(now_s) || !std::isfinite(budget_s) || budget_s <= 0) return 0.0;
    if (!started_) {
        started_ = true;
        due_ = now_s;
        return 0.0;
    }
    due_ += budget_s;
    if (now_s > due_ + 0.25) {  // the game stalled: resync instead of racing to catch up
        due_ = now_s;
        return 0.0;
    }
    double sleep = due_ - now_s;
    return sleep > 0 ? std::min(sleep, budget_s) : 0.0;
}

namespace {

double finite_or(double v, double fallback) { return std::isfinite(v) ? v : fallback; }
double clampd(double v, double lo, double hi) { return std::min(std::max(v, lo), hi); }

}  // namespace

void Controls::apply_action(double steer, double throttle, double brake, double now_s) {
    steer_ = clampd(finite_or(steer, 0.0), -1.0, 1.0);
    throttle_ = clampd(finite_or(throttle, 0.0), 0.0, 1.0);
    brake_ = clampd(finite_or(brake, 0.0), 0.0, 1.0);
    action_t_ = now_s;
    have_action_ = true;
}

void Controls::request_reset() {
    if (reset_ != ResetState::Idle) return;  // one restart at a time
    reset_ = ResetState::Pending;
    attempts_ = 0;
}

double Controls::set_time_scale(double scale) {
    scale_ = clamp_timescale(scale);
    return scale_;
}

void Controls::on_command(const Command& c, double now_s) {
    switch (c.type) {
        case CommandType::Action: apply_action(c.steer, c.throttle, c.brake, now_s); break;
        case CommandType::Reset: request_reset(); break;
        case CommandType::Timescale: set_time_scale(c.timescale); break;
        case CommandType::None: break;
    }
}

bool Controls::in_game() const {
    int32_t flow = 0;
    return rd(mem_, addr::GAMEFLOW_STATE, flow) && flow == addr::FLOW_IN_GAME;
}

// The human player's input object (same chain as game_state.cpp).
bool Controls::player_input(uint32_t& inp) const {
    using namespace addr;
    if (!in_game()) return false;
    uint32_t list, v, vt, obj, obj_vt;
    int32_t count = 0;
    if (!rd_ptr(mem_, PLAYERS_BEGIN, list) || !rd(mem_, PLAYERS_COUNT, count) || count <= 0 || count > 64)
        return false;
    if (!rd_ptr(mem_, list, v) || !rd(mem_, v, vt) || vt != VT_PVEHICLE_IVEHICLE) return false;
    if (!rd_ptr(mem_, v + PV_INPUT, obj) || !rd(mem_, obj, obj_vt)) return false;
    if (obj_vt != VT_INPUT_PLAYER && obj_vt != VT_INPUT_PLAYER_DRAG) return false;
    inp = obj;
    return true;
}

void Controls::inject(double now_s) {
    if (!have_action_) return;
    bool expired = now_s - action_t_ > ACTION_TIMEOUT_S;
    uint32_t inp;
    if (player_input(inp)) {
        float steer = expired ? 0.0f : (float)steer_;
        float gas = expired ? 0.0f : (float)throttle_;
        float brake = expired ? 0.0f : (float)brake_;
        writer_.write(inp + addr::INP_STEER, &steer, 4);
        writer_.write(inp + addr::INP_GAS, &gas, 4);
        writer_.write(inp + addr::INP_BRAKE, &brake, 4);
    }
    // After the release the game's own input (keyboard) is left alone again.
    if (expired) have_action_ = false;
}

double Controls::tick_period() const {
    uint32_t sched;
    float p = 0;
    if (rd_ptr(mem_, addr::SCHED_PTR, sched) && rd(mem_, sched + addr::SCHED_PERIOD, p) && std::isfinite(p) &&
        p > 1.0f / 1000.0f && p < 1.0f / 10.0f)
        return p;
    return DEFAULT_TICK_PERIOD_S;
}

void Controls::set_full_speed(bool on) {
    if (on == full_speed_) return;
    uint8_t b = on ? 1 : 0;
    if (writer_.write(addr::FULL_SPEED_MODE, &b, 1)) full_speed_ = on;
}

void Controls::shutdown() { set_full_speed(false); }

double Controls::on_frame(double now_s, bool client_connected, const std::string& race_state) {
    bool want_full = client_connected && scale_ > 1.0 && in_game();
    set_full_speed(want_full);
    double sleep = 0.0;
    if (want_full && full_speed_) {
        // FullSpeedMode runs exactly 4 fixed ticks per pass: that many sim seconds in budget/scale real seconds.
        sleep = pacer_.next(now_s, 4.0 * tick_period() / scale_);
    } else {
        pacer_.reset();
    }
    if (!client_connected) reset_ = ResetState::Idle;  // the next client starts clean
    drive_reset(now_s, race_state);
    return sleep;
}

void Controls::drive_reset(double now_s, const std::string& race_state) {
    if (reset_ == ResetState::Idle) return;
    if (reset_ == ResetState::InFlight) {
        ++frames_since_post_;
        if (race_state == "countdown" && frames_since_post_ >= 1) {  // the game is back at the grid
            reset_ = ResetState::Idle;
            return;
        }
        if (now_s - posted_t_ < RESET_RETRY_S) return;
        if (attempts_ >= RESET_MAX_ATTEMPTS) {  // never seen: give up rather than loop
            ++reset_failures_;
            reset_ = ResetState::Idle;
            return;
        }
        reset_ = ResetState::Pending;  // post it again below
    }
    // Pending: wait for a loaded race (the game ignores restarts otherwise)
    if (race_state == "loading" || !in_game()) return;
    ++attempts_;
    bool ok = actions_.restart_race();
    posted_t_ = now_s;
    frames_since_post_ = 0;
    if (ok) {
        reset_ = ResetState::InFlight;
    } else if (attempts_ >= RESET_MAX_ATTEMPTS) {
        ++reset_failures_;
        reset_ = ResetState::Idle;
    }
}

bool LiveGameActions::restart_race() {
    using NewFn = void* (__cdecl*)(size_t);
    using CtorFn = void* (__attribute__((thiscall)) *)(void*);
    static const ProcessMemory mem;
    // Refuse unless the three functions still start with the bytes seen in the v1.3 disassembly.
    static const uint8_t new_sig[] = {0x8B, 0x54, 0x24, 0x04, 0x8B, 0x0D};
    static const uint8_t restart_sig[] = {0x6A, 0xFF, 0x68, 0x47, 0x82, 0x87, 0x00};
    static const uint8_t unpause_sig[] = {0x8B, 0xC1, 0xC7, 0x40, 0x04, 0x10};
    auto matches = [&](uint32_t a, const uint8_t* sig, size_t n) {
        uint8_t b[8];
        return n <= sizeof b && mem.read(a, b, n) && std::memcmp(b, sig, n) == 0;
    };
    if (!matches(addr::EVENT_NEW, new_sig, sizeof new_sig) ||
        !matches(addr::ERESTARTRACE_CTOR, restart_sig, sizeof restart_sig) ||
        !matches(addr::EUNPAUSE_CTOR, unpause_sig, sizeof unpause_sig))
        return false;
    // Same sequence as the pause menu's "Restart Race" confirm (0x550400..0x550449).
    NewFn event_new = reinterpret_cast<NewFn>(static_cast<uintptr_t>(addr::EVENT_NEW));
    CtorFn restart = reinterpret_cast<CtorFn>(static_cast<uintptr_t>(addr::ERESTARTRACE_CTOR));
    CtorFn unpause = reinterpret_cast<CtorFn>(static_cast<uintptr_t>(addr::EUNPAUSE_CTOR));
    void* a = event_new(8);
    if (!a) return false;
    restart(a);
    void* b = event_new(8);
    if (!b) return false;
    unpause(b);
    return true;
}

}  // namespace nfsrl
