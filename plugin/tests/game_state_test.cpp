// Offline tests of read_game_state() against a fake game address space that
// reproduces the pointer chains of python/tools/probe.py.
#include <cmath>
#include <limits>

#include "../src/game_state.h"
#include "../src/protocol.h"
#include "test_util.h"

using namespace nfsrl;

namespace {

// Fake heap addresses (anything inside valid_ptr range).
constexpr uint32_t PL_LIST = 0x20000000;
constexpr uint32_t V = 0x21000080;  // IVehicle*; ISimable = V - 0x80
constexpr uint32_t RB = 0x22000000, SP = 0x22100000, VOL = 0x23000000;
constexpr uint32_t RS = 0x24000000, INP = 0x25000000, AI = 0x26000000;
constexpr uint32_t SIMTAB = 0x27000000, PARMS = 0x2B000000, IDX = 0x2C000000;
constexpr uint32_t PLAYER_HSIM = 0x100;

uint32_t ri(int i) { return RS + 0x18 + (uint32_t)i * 0x194; }
uint32_t rival_s(int k) { return 0x28000000 + (uint32_t)k * 0x1000; }
uint32_t rival_rb(int k) { return 0x29000000 + (uint32_t)k * 0x1000; }
uint32_t rival_vol(int k) { return 0x2A000000 + (uint32_t)k * 0x1000; }

struct World {
    FakeMemory m;
};

void build(World& w, int rivals, uint8_t staging, uint8_t active) {
    FakeMemory& m = w.m;
    m.i32(0x925E90, 6);        // game flow: racing
    m.f32(0x9885D8, 12.5f);    // sim time
    m.u32(0x92CD7C, PL_LIST);  // PLAYERS list begin
    m.i32(0x92CD84, 1);        // PLAYERS list count
    m.u32(PL_LIST, V);
    m.u32(V, 0x8AA828);  // PVehicle IVehicle vtable
    m.f32(V + 0x70, 30.0f);
    m.u8(V + 0xB1, staging);
    m.u32(V + 0x3C, INP);
    m.u32(V + 0x54, AI);
    m.u32(V - 0x80 + 0x4C, RB);
    m.u32(RB + 0x30, SP);
    m.u32(SP, VOL);
    m.vec3(VOL + 0x10, 100.0f, 20.0f, -50.0f);  // game x, y(up), z
    m.vec3(VOL + 0x20, 30.0f, 0.0f, 0.0f);
    m.u32(VOL + 0x4C, 0);
    m.vec3(VOL + 0x90, 0.0f, 0.0f, 1.0f);  // forward = +z
    m.f32(INP + 0x0C, -0.5f);
    m.u32(AI, 0x8929F0);
    m.u8(AI + 0x79C, 0);
    m.u32(0x91E000, RS);
    m.i32(RS + 0x1958, 1 + rivals);
    m.u8(RS + 0x198A, active);
    m.u32(RS + 0x1968, PARMS);
    m.u32(PARMS + 4, 0);
    m.f32(RS + 0x4484, 2000.0f);
    m.f32(RS + 0x4488, 1000.0f);
    m.f32(RS + 0x448C, 1000.0f);
    // racer 0: the human player
    m.u32(ri(0) + 0x00, PLAYER_HSIM);
    m.u32(ri(0) + 0x04, 0);
    m.i32(ri(0) + 0x10, 2);
    m.f32(ri(0) + 0x18, 25.0f);
    m.u8(ri(0) + 0x21, 0);
    m.i32(ri(0) + 0x28, 1);
    // simable table {handle, ISimable*}, sorted by handle
    m.u32(0x92FEB4, SIMTAB);
    m.i32(0x92FEBC, 1 + rivals);
    m.u32(SIMTAB, PLAYER_HSIM);
    m.u32(SIMTAB + 4, V - 0x80);
    for (int k = 0; k < rivals; ++k) {
        uint32_t r = ri(1 + k);
        m.u32(r + 0x00, 0x200 + (uint32_t)k);
        m.u32(r + 0x04, 0x30000000);  // non-null game character = AI
        m.i32(r + 0x10, k == 0 ? 1 : 3 + k);
        m.f32(r + 0x18, 30.0f + (float)k);
        m.u32(SIMTAB + 8 + 8 * (uint32_t)k, 0x200 + (uint32_t)k);
        m.u32(SIMTAB + 12 + 8 * (uint32_t)k, rival_s(k));
        m.u32(rival_s(k) + 0x4C, rival_rb(k));
        m.u32(rival_rb(k) + 0x30, rival_rb(k) + 0x800);
        m.u32(rival_rb(k) + 0x800, rival_vol(k));
        m.vec3(rival_vol(k) + 0x10, 110.0f + (float)k, 21.0f, -40.0f);
        m.vec3(rival_vol(k) + 0x20, 3.0f, 4.0f, 0.0f);  // |v| = 5
    }
}

constexpr double kPi = 3.14159265358979323846;

bool near(double a, double b, double eps = 1e-5) { return std::fabs(a - b) <= eps; }

void test_running_full_mapping() {
    World w;
    build(w, 2, 0, 1);
    StateTracker tr;
    GameState s = read_game_state(w.m, tr);
    CHECK(s.race_state == "running");
    CHECK(s.frame == 1);
    CHECK(near(s.t, 12.5));
    // protocol (x, y) is the ground plane = game (x, z); protocol z = game y (height)
    CHECK(near(s.player.x, 100.0) && near(s.player.y, -50.0) && near(s.player.z, 20.0));
    CHECK(near(s.player.speed, 30.0));
    CHECK(near(s.player.progress, 0.25));
    CHECK(near(s.heading, kPi / 2));  // forward +z = +protocol y => atan2(1, 0)
    CHECK(near(s.steer, -0.5));
    CHECK(!s.wrong_way && !s.collided);
    CHECK(s.rivals.size() == 2);
    if (s.rivals.size() == 2) {
        CHECK(near(s.rivals[0].x, 110.0) && near(s.rivals[0].y, -40.0) && near(s.rivals[0].z, 21.0));
        CHECK(near(s.rivals[0].speed, 5.0));
        CHECK(near(s.rivals[0].progress, 0.30));
        CHECK(near(s.rivals[1].x, 111.0) && near(s.rivals[1].progress, 0.31));
    }
    CHECK(s.position == 2 && s.num_racers == 3);
    CHECK(s.lap == 1 && s.laps == 2);
    std::string line = encode_state(s);
    CHECK(!line.empty());
    GameState p;
    CHECK(parse_state(line, p));
    CHECK(p.race_state == "running" && p.rivals.size() == 2);
    GameState s2 = read_game_state(w.m, tr);
    CHECK(s2.frame == 2);
}

void expect_loading(World& w, const char* what) {
    StateTracker tr;
    GameState s = read_game_state(w.m, tr);
    if (s.race_state != "loading") std::printf("  (case: %s)\n", what);
    CHECK(s.race_state == "loading");
    CHECK(!encode_state(s).empty());
}

void test_guards_return_loading() {
    { World w; build(w, 2, 0, 1); w.m.u32(0x91E000, 0); expect_loading(w, "null GRaceStatus"); }
    { World w; build(w, 2, 0, 1); w.m.i32(0x925E90, 3); expect_loading(w, "flow=frontend"); }
    { World w; build(w, 2, 0, 1); w.m.i32(0x92CD84, 0); expect_loading(w, "no player"); }
    { World w; build(w, 2, 0, 1); w.m.u32(PL_LIST, 0); expect_loading(w, "null player"); }
    { World w; build(w, 2, 0, 1); w.m.u32(PL_LIST, 0x1234); expect_loading(w, "player ptr below 64K"); }
    { World w; build(w, 2, 0, 1); w.m.u32(V, 0xDEADBEEF); expect_loading(w, "bad vtable"); }
    { World w; build(w, 2, 0, 1); w.m.unmap(VOL); expect_loading(w, "unmapped Volatile"); }
    { World w; build(w, 2, 0, 1); w.m.unmap(V); expect_loading(w, "unmapped vehicle"); }
    { World w; build(w, 2, 0, 1); w.m.u32(SP, 0); expect_loading(w, "null VOL"); }
    {
        World w; build(w, 2, 0, 1);
        for (uint32_t a = RS; a < RS + 0x5000; a += 0x1000) w.m.unmap(a);
        expect_loading(w, "unmapped GRaceStatus");
    }
    { World w; build(w, 2, 0, 1); w.m.unmap(RS); expect_loading(w, "racer table unreadable"); }
    { World w; build(w, 2, 0, 1); w.m.u32(ri(0) + 0x04, 0x30000000); expect_loading(w, "no human racer"); }
    { World w; build(w, 2, 0, 1); w.m.i32(RS + 0x1958, 0); expect_loading(w, "racer count 0"); }
    { World w; build(w, 2, 0, 1); w.m.i32(RS + 0x1958, 999); expect_loading(w, "racer count garbage"); }
    {
        World w; build(w, 2, 0, 1);
        w.m.f32(VOL + 0x10, std::numeric_limits<float>::quiet_NaN());
        expect_loading(w, "NaN position");
    }
    { World w; build(w, 2, 0, 1); w.m.f32(V + 0x70, INFINITY); expect_loading(w, "inf speed"); }
    {
        FakeMemory empty;  // nothing mapped at all
        StateTracker tr;
        GameState s = read_game_state(empty, tr);
        CHECK(s.race_state == "loading" && !encode_state(s).empty());
    }
}

void test_race_state_matrix() {
    struct C { uint8_t staging, active; const char* want; } cases[] = {
        {0, 0, "loading"}, {1, 1, "countdown"}, {0, 1, "running"}, {1, 0, "countdown"}};
    for (const C& c : cases) {
        World w;
        build(w, 1, c.staging, c.active);
        StateTracker tr;
        CHECK(read_game_state(w.m, tr).race_state == c.want);
    }
    CHECK(std::string(derive_race_state(false, true, 0, 1)) == "loading");
    CHECK(std::string(derive_race_state(true, true, 0, 0)) == "finished");
}

void test_finished_flag() {
    World w;
    build(w, 1, 0, 1);
    w.m.u8(ri(0) + 0x21, 1);
    StateTracker tr;
    CHECK(read_game_state(w.m, tr).race_state == "finished");
    w.m.u8(RS + 0x198A, 0);  // finished wins even if no longer actively racing
    CHECK(read_game_state(w.m, tr).race_state == "finished");
    // a restart shows staging 1 (run 3): countdown even if the finished flag
    // were left over from the previous race
    w.m.u8(RS + 0x198A, 1);
    w.m.u8(V + 0xB1, 1);
    CHECK(read_game_state(w.m, tr).race_state == "countdown");
    CHECK(std::string(derive_race_state(true, true, 1, 1)) == "countdown");
}

void test_restart_resets_rank_memory() {
    World w;
    build(w, 1, 0, 1);
    StateTracker tr;
    CHECK(read_game_state(w.m, tr).position == 2);
    w.m.u8(V + 0xB1, 1);  // restart: countdown, sim time keeps counting (run 3)
    w.m.i32(ri(0) + 0x10, 0);
    w.m.f32(0x9885D8, 150.0f);
    GameState s = read_game_state(w.m, tr);
    CHECK(s.race_state == "countdown" && s.position == 0);
}

void test_rank_zero_is_transient() {
    World w;
    build(w, 1, 0, 1);
    w.m.i32(ri(0) + 0x10, 0);
    StateTracker fresh;
    CHECK(read_game_state(w.m, fresh).position == 0);  // nothing valid seen yet
    StateTracker tr;
    w.m.i32(ri(0) + 0x10, 2);
    CHECK(read_game_state(w.m, tr).position == 2);
    w.m.i32(ri(0) + 0x10, 0);
    CHECK(read_game_state(w.m, tr).position == 2);  // keeps last valid
    w.m.i32(ri(0) + 0x10, 7);                       // > racer count: invalid too
    CHECK(read_game_state(w.m, tr).position == 2);
    w.m.u8(RS + 0x198A, 0);  // back to loading: forget the last rank
    read_game_state(w.m, tr);
    w.m.u8(RS + 0x198A, 1);
    w.m.i32(ri(0) + 0x10, 0);
    CHECK(read_game_state(w.m, tr).position == 0);
}

void test_laps() {
    CHECK(derive_laps(2000.0f, 1000.0f, 1000.0f) == 2);
    CHECK(derive_laps(3100.0f, 1100.0f, 1000.0f) == 3);
    CHECK(derive_laps(1500.0f, 1500.0f, 0.0f) == 0);  // sprint: no lap length
    CHECK(derive_laps(NAN, 1.0f, 1.0f) == 0);
    CHECK(derive_laps(-5.0f, 1.0f, 1.0f) == 0);
    {   // no lap length, no race-parameters index: 1 lap
        World w; build(w, 1, 0, 1);
        w.m.f32(RS + 0x448C, 0.0f);
        StateTracker tr;
        CHECK(read_game_state(w.m, tr).laps == 1);
    }
    {   // no lap length but the parameters index exists: u8 at IDX+0x28
        World w; build(w, 1, 0, 1);
        w.m.f32(RS + 0x448C, 0.0f);
        w.m.u32(PARMS + 4, IDX);
        w.m.u8(IDX + 0x28, 3);
        StateTracker tr;
        CHECK(read_game_state(w.m, tr).laps == 3);
    }
}

void test_heading() {
    CHECK(near(heading_from_forward(1.0f, 0.0f), 0.0));
    CHECK(near(heading_from_forward(0.0f, -1.0f), -kPi / 2));
    CHECK(near(heading_from_forward(-1.0f, 0.0f), kPi));
    CHECK(near(heading_from_forward(0.0f, 0.0f), 0.0));
}

void test_wrong_way() {
    World w;
    build(w, 1, 0, 1);
    w.m.u8(AI + 0x79C, 1);
    StateTracker tr;
    CHECK(read_game_state(w.m, tr).wrong_way);
    w.m.u32(AI, 0x11111111);  // not AIVehicleHuman: do not trust the byte
    CHECK(!read_game_state(w.m, tr).wrong_way);
    w.m.u32(V + 0x54, 0);
    CHECK(!read_game_state(w.m, tr).wrong_way);
}

void test_missing_input_and_rivals() {
    World w;
    build(w, 2, 0, 1);
    w.m.u32(V + 0x3C, 0);                  // no input object
    w.m.u32(SIMTAB + 8, 0x999);            // rival 0 handle not found
    w.m.f32(rival_vol(1) + 0x10, NAN);     // rival 1 non-finite
    StateTracker tr;
    GameState s = read_game_state(w.m, tr);
    CHECK(s.race_state == "running");
    CHECK(s.steer == 0.0);
    CHECK(s.rivals.empty());  // unreadable rivals are skipped, never faked
    CHECK(s.num_racers == 3);
    CHECK(!encode_state(s).empty());
}

void test_collision_proxy_pure() {
    MotionSample prev{10.0, 30.0, 0, 0, 0};
    // sudden drop, no brake: 30 -> 20 m/s in 0.1 s = 100 m/s^2
    CHECK(collision_proxy(prev, {10.1, 20.0, 2.5, 0, 0}, 0.0));
    // normal braking: 30 -> 28 m/s in 0.1 s = 20 m/s^2 (below 25)
    CHECK(!collision_proxy(prev, {10.1, 28.0, 2.9, 0, 0}, 1.0));
    // hard drop but brake pressed: attributed to braking
    CHECK(!collision_proxy(prev, {10.1, 20.0, 2.5, 0, 0}, 0.5));
    // paused / frozen sim time: dt == 0
    CHECK(!collision_proxy(prev, {10.0, 0.0, 0, 0, 0}, 0.0));
    // time going backwards
    CHECK(!collision_proxy(prev, {9.9, 0.0, 0, 0, 0}, 0.0));
    // restart teleport: speed to 0 and the car jumps > 50 m
    CHECK(!collision_proxy(prev, {10.1, 0.0, 400.0, 0, 300.0}, 0.0));
    // speeding up is never a collision
    CHECK(!collision_proxy(prev, {10.1, 35.0, 3.0, 0, 0}, 0.0));
}

void test_collision_in_reader() {
    World w;
    build(w, 0, 0, 1);  // running, |vel| = 30 m/s, t = 12.5
    StateTracker tr;
    CHECK(!read_game_state(w.m, tr).collided);  // first frame: no previous sample
    // the Volatile status bits are NOT used (candidate failed live, run 3)
    w.m.u32(VOL + 0x4C, 0xFFFFFFFF);
    w.m.f32(0x9885D8, 12.52f);
    CHECK(!read_game_state(w.m, tr).collided);
    // gentle braking: 30 -> 29.5 m/s over 0.1 s
    w.m.vec3(VOL + 0x20, 29.5f, 0, 0);
    w.m.f32(0x9885D8, 12.62f);
    CHECK(!read_game_state(w.m, tr).collided);
    // impact: 29.5 -> 19.5 m/s over 0.1 s, no brake
    w.m.vec3(VOL + 0x20, 19.5f, 0, 0);
    w.m.f32(0x9885D8, 12.72f);
    CHECK(read_game_state(w.m, tr).collided);
    // next frame, no further drop: flag is per frame
    w.m.f32(0x9885D8, 12.74f);
    CHECK(!read_game_state(w.m, tr).collided);
    // same drop with the brake fully pressed: not a collision
    w.m.f32(INP + 0x20, 1.0f);
    w.m.vec3(VOL + 0x20, 9.5f, 0, 0);
    w.m.f32(0x9885D8, 12.84f);
    CHECK(!read_game_state(w.m, tr).collided);
    w.m.f32(INP + 0x20, 0.0f);
    // paused: sim time frozen while speed reads change
    w.m.vec3(VOL + 0x20, 0.0f, 0, 0);
    CHECK(!read_game_state(w.m, tr).collided);
    // restart teleport while running would not count either
    w.m.vec3(VOL + 0x20, 20.0f, 0, 0);
    w.m.f32(0x9885D8, 12.90f);
    read_game_state(w.m, tr);
    w.m.vec3(VOL + 0x10, 600.0f, 20.0f, 400.0f);
    w.m.vec3(VOL + 0x20, 0.0f, 0, 0);
    w.m.f32(0x9885D8, 12.92f);
    CHECK(!read_game_state(w.m, tr).collided);
    // never outside running
    w.m.vec3(VOL + 0x20, 30.0f, 0, 0);
    w.m.f32(0x9885D8, 13.0f);
    read_game_state(w.m, tr);
    w.m.u8(V + 0xB1, 1);  // countdown
    w.m.vec3(VOL + 0x20, 0.0f, 0, 0);
    w.m.f32(0x9885D8, 13.1f);
    CHECK(!read_game_state(w.m, tr).collided);
}

}  // namespace

int main() {
    test_running_full_mapping();
    test_guards_return_loading();
    test_race_state_matrix();
    test_finished_flag();
    test_restart_resets_rank_memory();
    test_rank_zero_is_transient();
    test_laps();
    test_heading();
    test_wrong_way();
    test_missing_input_and_rivals();
    test_collision_proxy_pure();
    test_collision_in_reader();
    return test_summary("game_state_test");
}
