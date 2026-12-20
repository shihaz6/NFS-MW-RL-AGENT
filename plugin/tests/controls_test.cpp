// Offline tests of the player controls: action injection (with the 0.5 s
// release), the reset state machine, time scale (clamp, FullSpeedMode toggle,
// pacing) and ProcessMemory::write. The game is a fake address space; the
// game's restart events are a fake IGameActions.
#include <windows.h>

#include <cmath>
#include <cstring>
#include <limits>
#include <string>

#include "../src/controls.h"
#include "../src/game_state.h"
#include "test_util.h"

using namespace nfsrl;
using namespace nfsrl::addr;

namespace {

constexpr double NAN_ = std::numeric_limits<double>::quiet_NaN();
constexpr double INF_ = std::numeric_limits<double>::infinity();

// Fake memory that is also writable by the code under test.
class Mem : public FakeMemory, public IMemoryWriter {
public:
    bool write(uint32_t addr, const void* src, size_t n) override {
        ++writes;
        FakeMemory::write(addr, src, n);
        return true;
    }
    int writes = 0;
};

struct FakeActions : IGameActions {
    int calls = 0;
    bool result = true;
    bool restart_race() override {
        ++calls;
        return result;
    }
};

constexpr uint32_t LIST = 0x20000000, V = 0x20001000, INP = 0x20002000;

// A player vehicle whose input object has the player vtable.
void build_player(Mem& m, uint32_t vt_inp = 0x8AC670) {
    m.i32(GAMEFLOW_STATE, FLOW_IN_GAME);
    m.u32(PLAYERS_BEGIN, LIST);
    m.i32(PLAYERS_COUNT, 1);
    m.u32(LIST, V);
    m.u32(V, VT_PVEHICLE_IVEHICLE);
    m.u32(V + PV_INPUT, INP);
    m.u32(INP, vt_inp);
}

float f32_at(Mem& m, uint32_t a) {
    float f = -99.0f;
    m.read(a, &f, 4);
    return f;
}
uint8_t u8_at(Mem& m, uint32_t a) {
    uint8_t b = 0xEE;
    m.read(a, &b, 1);
    return b;
}

void test_clamp_timescale() {
    CHECK(clamp_timescale(100.0) == MAX_TIMESCALE);
    CHECK(MAX_TIMESCALE == 4.0);
    CHECK(clamp_timescale(INF_) == MAX_TIMESCALE);
    CHECK(clamp_timescale(2.5) == 2.5);
    CHECK(clamp_timescale(1.0) == 1.0);
    CHECK(clamp_timescale(0.5) == 1.0);
    CHECK(clamp_timescale(-3.0) == 1.0);
    CHECK(clamp_timescale(NAN_) == 1.0);
}

void test_pacer() {
    Pacer p;
    // scale 2, 1/60 s ticks: one pass is 4 ticks = 66.7 ms of sim time = 33.3 ms real
    double target = 4.0 / 60.0 / 2.0;
    CHECK(p.next(10.0, target) == 0.0);  // first call only starts the schedule
    CHECK(std::fabs(p.next(10.0, target) - target) < 1e-9);
    // we slept one budget, then the game pass took 10 ms: the next sleep is the remaining budget
    CHECK(std::fabs(p.next(10.0 + target + 0.010, target) - (target - 0.010)) < 1e-9);
    // the game pass took longer than the budget: no sleep (catch-up debt is bounded by the resync)
    CHECK(p.next(10.0 + 2 * target + 0.100, target) == 0.0);
    // far behind (the game stalled): resync, no catch-up burst
    Pacer q;
    q.next(0.0, target);
    CHECK(q.next(5.0, target) == 0.0);
    CHECK(std::fabs(q.next(5.0, target) - target) < 1e-9);
    // a sleep is never longer than one budget
    Pacer r;
    r.next(0.0, target);
    CHECK(r.next(0.0, target) <= target + 1e-12);
    // bad input never sleeps
    Pacer s;
    CHECK(s.next(1.0, NAN_) == 0.0);
    CHECK(s.next(1.0, -1.0) == 0.0);
}

void test_action_injection() {
    Mem m;
    FakeActions ga;
    build_player(m);
    Controls c(m, m, ga);

    CHECK(m.writes == 0);
    c.inject(1.0);  // no action yet: nothing is overridden
    CHECK(m.writes == 0);

    c.apply_action(2.0, 0.7, -1.0, 10.0);  // out-of-range values are clamped
    c.inject(10.1);
    CHECK(f32_at(m, INP + INP_STEER) == 1.0f);
    CHECK(std::fabs(f32_at(m, INP + INP_GAS) - 0.7f) < 1e-6);
    CHECK(f32_at(m, INP + INP_BRAKE) == 0.0f);
    c.apply_action(-0.25, 0.0, 1.0, 10.2);
    c.inject(10.3);
    CHECK(f32_at(m, INP + INP_STEER) == -0.25f);
    CHECK(f32_at(m, INP + INP_GAS) == 0.0f);
    CHECK(f32_at(m, INP + INP_BRAKE) == 1.0f);

    // no new command for more than 0.5 s: inputs go neutral exactly once
    c.inject(10.65);
    CHECK(f32_at(m, INP + INP_STEER) == -0.25f);  // 0.45 s after the last command: still held
    c.inject(10.8);
    CHECK(f32_at(m, INP + INP_STEER) == 0.0f);
    CHECK(f32_at(m, INP + INP_BRAKE) == 0.0f);
    int w = m.writes;
    c.inject(10.9);
    c.inject(11.0);
    CHECK(m.writes == w);  // released: the game's own input is no longer touched

    // a new command re-arms it
    c.apply_action(0.5, 1.0, 0.0, 12.0);
    c.inject(12.0);
    CHECK(f32_at(m, INP + INP_GAS) == 1.0f);

    // non-finite values mean neutral, never garbage written into the game
    c.apply_action(NAN_, INF_, NAN_, 13.0);
    c.inject(13.0);
    CHECK(f32_at(m, INP + INP_STEER) == 0.0f);
    CHECK(f32_at(m, INP + INP_GAS) == 0.0f);
    CHECK(f32_at(m, INP + INP_BRAKE) == 0.0f);
}

void test_injection_guards() {
    // not in game: no write
    {
        Mem m;
        FakeActions ga;
        build_player(m);
        m.i32(GAMEFLOW_STATE, 3);
        Controls c(m, m, ga);
        c.apply_action(1, 1, 0, 1.0);
        c.inject(1.0);
        CHECK(m.writes == 0);
    }
    // input object with an unexpected vtable: no write
    {
        Mem m;
        FakeActions ga;
        build_player(m, 0x12345678);
        Controls c(m, m, ga);
        c.apply_action(1, 1, 0, 1.0);
        c.inject(1.0);
        CHECK(m.writes == 0);
    }
    // the drag-race input class is accepted too
    {
        Mem m;
        FakeActions ga;
        build_player(m, 0x8AC708);
        Controls c(m, m, ga);
        c.apply_action(1, 1, 0, 1.0);
        c.inject(1.0);
        CHECK(f32_at(m, INP + INP_GAS) == 1.0f);
    }
    // no vehicle at all: no write, no crash
    {
        Mem m;
        FakeActions ga;
        Controls c(m, m, ga);
        c.apply_action(1, 1, 0, 1.0);
        c.inject(1.0);
        CHECK(m.writes == 0);
    }
}

void test_time_scale() {
    Mem m;
    FakeActions ga;
    build_player(m);
    m.f32(SCHED_PTR, 0.0f);  // scheduler unreadable: falls back to 1/60 s ticks
    Controls c(m, m, ga);

    CHECK(c.time_scale() == 1.0);
    CHECK(c.set_time_scale(100.0) == MAX_TIMESCALE);  // clamped
    CHECK(c.time_scale() == MAX_TIMESCALE);

    // full speed only while a client is connected, in game, and scale > 1
    c.on_frame(1.0, false, "running");
    CHECK(u8_at(m, FULL_SPEED_MODE) == 0);
    c.on_frame(1.1, true, "running");
    CHECK(u8_at(m, FULL_SPEED_MODE) == 1);
    c.on_frame(1.2, false, "running");  // client gone: back to normal at once
    CHECK(u8_at(m, FULL_SPEED_MODE) == 0);
    c.on_frame(1.3, true, "running");
    CHECK(u8_at(m, FULL_SPEED_MODE) == 1);
    m.i32(GAMEFLOW_STATE, 3);  // frontend / loading screen
    c.on_frame(1.4, true, "loading");
    CHECK(u8_at(m, FULL_SPEED_MODE) == 0);
    m.i32(GAMEFLOW_STATE, FLOW_IN_GAME);
    c.on_frame(1.5, true, "countdown");
    CHECK(u8_at(m, FULL_SPEED_MODE) == 1);
    c.set_time_scale(1.0);  // normal speed: rendering back on
    c.on_frame(1.6, true, "running");
    CHECK(u8_at(m, FULL_SPEED_MODE) == 0);

    // an unchanged state is not rewritten every frame
    int w = m.writes;
    c.on_frame(1.7, true, "running");
    c.on_frame(1.8, true, "running");
    CHECK(m.writes == w);

    // pacing: a pass takes 4 ticks / scale of real time
    c.set_time_scale(2.0);
    c.on_frame(5.0, true, "running");
    double sleep = c.on_frame(5.0, true, "running");
    CHECK(std::fabs(sleep - 4.0 / 60.0 / 2.0) < 1e-9);
    c.set_time_scale(1.0);
    CHECK(c.on_frame(5.1, true, "running") == 0.0);  // normal speed: the game paces itself

    // the scheduler period is read when it is valid
    c.set_time_scale(2.0);
    m.u32(SCHED_PTR, 0x20003000);
    m.f32(0x20003000 + SCHED_PERIOD, 1.0f / 120.0f);
    c.on_frame(6.0, true, "running");
    double sleep2 = c.on_frame(6.0, true, "running");
    CHECK(std::fabs(sleep2 - 4.0 / 120.0 / 2.0) < 1e-6);

    // shutdown always restores normal rendering
    c.on_frame(7.0, true, "running");
    CHECK(u8_at(m, FULL_SPEED_MODE) == 1);
    c.shutdown();
    CHECK(u8_at(m, FULL_SPEED_MODE) == 0);
}

void test_reset() {
    Mem m;
    FakeActions ga;
    build_player(m);
    Controls c(m, m, ga);
    CHECK(c.reset_state() == ResetState::Idle);

    // requested during a loading screen: waits
    c.request_reset();
    CHECK(c.reset_state() == ResetState::Pending);
    c.on_frame(1.0, true, "loading");
    CHECK(ga.calls == 0);
    // racing: the game's own restart is posted once
    c.on_frame(2.0, true, "running");
    CHECK(ga.calls == 1);
    CHECK(c.reset_state() == ResetState::InFlight);
    c.on_frame(2.01, true, "running");  // restart not visible yet: no second post
    CHECK(ga.calls == 1);
    c.on_frame(2.02, true, "countdown");  // the game is back at the grid
    CHECK(c.reset_state() == ResetState::Idle);
    CHECK(ga.calls == 1);
    c.on_frame(3.0, true, "running");
    CHECK(ga.calls == 1);

    // a request while a restart is in flight does not post a second one
    c.request_reset();
    c.on_frame(4.0, true, "finished");  // a finished race can be restarted
    CHECK(ga.calls == 2);
    c.request_reset();
    c.on_frame(4.01, true, "finished");
    CHECK(ga.calls == 2);
    c.on_frame(4.02, true, "countdown");
    CHECK(c.reset_state() == ResetState::Idle);
}

void test_reset_retry_and_giveup() {
    Mem m;
    FakeActions ga;
    build_player(m);
    Controls c(m, m, ga);

    // restart never shows up: retried after 5 s, then given up after 3 tries
    c.request_reset();
    c.on_frame(1.0, true, "running");
    CHECK(ga.calls == 1);
    c.on_frame(5.9, true, "running");
    CHECK(ga.calls == 1);
    c.on_frame(6.1, true, "running");
    CHECK(ga.calls == 2);
    c.on_frame(11.2, true, "running");
    CHECK(ga.calls == 3);
    c.on_frame(16.3, true, "running");
    CHECK(ga.calls == 3);
    CHECK(c.reset_state() == ResetState::Idle);
    CHECK(c.reset_failures() == 1);

    // the game call itself failing counts too
    FakeActions bad;
    bad.result = false;
    Controls d(m, m, bad);
    d.request_reset();
    d.on_frame(1.0, true, "running");
    d.on_frame(1.1, true, "running");
    d.on_frame(1.2, true, "running");
    CHECK(bad.calls == 3);
    CHECK(d.reset_state() == ResetState::Idle);
    CHECK(d.reset_failures() == 1);
    d.on_frame(1.3, true, "running");
    CHECK(bad.calls == 3);  // given up: no endless retries

    // a client that disconnects drops a pending reset (the next client starts clean)
    FakeActions ga2;
    Controls e(m, m, ga2);
    e.request_reset();
    e.on_frame(1.0, false, "running");
    CHECK(ga2.calls == 0);
    CHECK(e.reset_state() == ResetState::Idle);
}

void test_commands() {
    Mem m;
    FakeActions ga;
    build_player(m);
    Controls c(m, m, ga);

    Command a;
    a.type = CommandType::Action;
    a.steer = 0.5;
    a.throttle = 1.0;
    a.brake = 0.0;
    c.on_command(a, 20.0);
    c.inject(20.0);
    CHECK(f32_at(m, INP + INP_STEER) == 0.5f);
    CHECK(f32_at(m, INP + INP_GAS) == 1.0f);

    Command r;
    r.type = CommandType::Reset;
    c.on_command(r, 20.0);
    CHECK(c.reset_state() == ResetState::Pending);

    Command t;
    t.type = CommandType::Timescale;
    t.timescale = 100.0;
    c.on_command(t, 20.0);
    CHECK(c.time_scale() == MAX_TIMESCALE);

    Command n;  // CommandType::None
    c.on_command(n, 20.0);
    CHECK(c.time_scale() == MAX_TIMESCALE);
}

void test_process_write() {
    ProcessMemory pm;
    uint32_t v = 0xAABBCCDD;
    CHECK(!pm.write(0, &v, 4));
    CHECK(!pm.write(0x10, &v, 4));
    CHECK(!pm.write(0xFFFFFFF0u, &v, 32));  // wraps the address space
    uint8_t* page = (uint8_t*)VirtualAlloc(nullptr, 8192, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    uint32_t base = (uint32_t)(uintptr_t)page;
    CHECK(pm.write(base + 8, &v, 4));
    uint32_t back = 0;
    std::memcpy(&back, page + 8, 4);
    CHECK(back == v);
    DWORD old;
    VirtualProtect(page + 4096, 4096, PAGE_NOACCESS, &old);
    CHECK(!pm.write(base + 4094, &v, 4));  // straddles into a no-access page
    VirtualFree(page, 0, MEM_RELEASE);
    CHECK(!pm.write(base, &v, 4));  // freed memory
}

}  // namespace

int main() {
    test_clamp_timescale();
    test_pacer();
    test_action_injection();
    test_injection_guards();
    test_time_scale();
    test_reset();
    test_reset_retry_and_giveup();
    test_commands();
    test_process_write();
    return test_summary("controls_test");
}
