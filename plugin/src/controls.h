// Player controls for the RL agent: input injection, race reset and time scale.
//
// All of it runs on the game thread:
//   on_command()  once per received command (from the per-frame callback)
//   on_frame()    once per main-loop pass (the per-frame callback)
//   inject()      once per sim tick, right after the game has fetched its own
//                 input (the per-sim-step input hook, see input_hook.h)
//
// Allowed effects only (design: no cheating): the player's steering / gas /
// brake fields, the game's own "restart race" events, and the game's
// FullSpeedMode flag (fixed 4-tick passes without rendering; physics dt is
// unchanged). Nothing touches timers, positions or rival cars.
#pragma once
#include <cstdint>
#include <string>

#include "mem.h"
#include "protocol.h"

namespace nfsrl {

namespace addr {
constexpr uint32_t FULL_SPEED_MODE = 0x925854;  // u8 Tweak_FullSpeedMode (BSS, default 0)
constexpr uint32_t SCHED_PTR = 0x9203B0;        // Scheduler::fgScheduler*
constexpr uint32_t SCHED_PERIOD = 0x20;         // f32 tick period, seconds
constexpr uint32_t INP_GAS = 0x1C;              // f32 0..1 (PInput; INP_STEER/INP_BRAKE: game_state.h)
constexpr uint32_t VT_INPUT_PLAYER = 0x8AC670;       // InputPlayer
constexpr uint32_t VT_INPUT_PLAYER_DRAG = 0x8AC708;  // InputPlayerDrag
constexpr uint32_t EVENT_NEW = 0x627400;        // cdecl void* Event::operator new(size_t) (bump allocator)
constexpr uint32_t ERESTARTRACE_CTOR = 0x6307F0;  // thiscall ERestartRace::ERestartRace()
constexpr uint32_t EUNPAUSE_CTOR = 0x625870;      // thiscall EUnPause::EUnPause()
}  // namespace addr

constexpr double ACTION_TIMEOUT_S = 0.5;  // no command for this long: release the inputs
constexpr int RESET_MAX_ATTEMPTS = 3;
constexpr double RESET_RETRY_S = 5.0;     // restart not visible after this long: post it again
constexpr double DEFAULT_TICK_PERIOD_S = 1.0 / 60.0;

// Largest accepted time scale. Anything above is clamped, below 1 means normal speed.
double clamp_timescale(double requested);  // [1.0, MAX_TIMESCALE]; NaN -> 1.0
extern const double MAX_TIMESCALE;

// Real-time pacing for FullSpeedMode: the game then runs a fixed 4 ticks per
// pass as fast as the CPU allows, so the frame hook sleeps to hold the
// requested scale. Schedule-based, so a slow pass is not made up by spinning.
class Pacer {
public:
    // Seconds to sleep this pass; `budget_s` = real seconds one pass should take.
    // 0 on the first call, on a bad budget, and after a stall (resync).
    double next(double now_s, double budget_s);
    void reset() { started_ = false; }

private:
    bool started_ = false;
    double due_ = 0;
};

// Posts the game's own restart (what the pause menu's "Restart Race" does).
class IGameActions {
public:
    virtual ~IGameActions() = default;
    virtual bool restart_race() = 0;  // true if both events were posted
};

// Live implementation: calls the game's event constructors (v1.3 addresses in addr::).
class LiveGameActions : public IGameActions {
public:
    bool restart_race() override;
};

enum class ResetState { Idle, Pending, InFlight };

class Controls {
public:
    Controls(const IMemory& mem, IMemoryWriter& writer, IGameActions& actions)
        : mem_(mem), writer_(writer), actions_(actions) {}

    // Latest agent action; held for ACTION_TIMEOUT_S. Values are clamped
    // (steer -1..1, throttle/brake 0..1); non-finite values mean neutral.
    void apply_action(double steer, double throttle, double brake, double now_s);
    void request_reset();
    // Returns the effective (clamped) scale.
    double set_time_scale(double scale);
    double time_scale() const { return scale_; }
    void on_command(const Command& c, double now_s);

    // Once per main-loop pass. Returns seconds the caller should sleep for pacing (0 = none).
    double on_frame(double now_s, bool client_connected, const std::string& race_state);
    // Once per sim tick, after the game's own input fetch.
    void inject(double now_s);
    // Plugin unload: normal rendering back on.
    void shutdown();

    ResetState reset_state() const { return reset_; }
    int reset_failures() const { return reset_failures_; }
    bool full_speed_on() const { return full_speed_; }

private:
    bool player_input(uint32_t& inp) const;
    bool in_game() const;
    void set_full_speed(bool on);
    double tick_period() const;
    void drive_reset(double now_s, const std::string& race_state);

    const IMemory& mem_;
    IMemoryWriter& writer_;
    IGameActions& actions_;

    bool have_action_ = false;
    double steer_ = 0, throttle_ = 0, brake_ = 0;
    double action_t_ = 0;

    double scale_ = 1.0;
    bool full_speed_ = false;
    Pacer pacer_;

    ResetState reset_ = ResetState::Idle;
    int attempts_ = 0;
    double posted_t_ = 0;
    int frames_since_post_ = 0;
    int reset_failures_ = 0;
};

}  // namespace nfsrl
