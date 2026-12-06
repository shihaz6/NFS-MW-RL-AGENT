#include <cmath>
#include <cstdio>
#include <cstdlib>

#include "../src/protocol.h"

using namespace nfsrl;

static int g_fail = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); ++g_fail; } } while (0)

static bool same(const Car& a, const Car& b) {
    return a.x == b.x && a.y == b.y && a.z == b.z && a.speed == b.speed && a.progress == b.progress;
}

static GameState make(int rivals) {
    GameState s;
    s.frame = 42; s.t = 1.5;
    s.player = {1.0, 2.0, 3.0, 55.5, 0.25};
    s.heading = 0.5; s.steer = -0.25; s.collided = true; s.wrong_way = false;
    for (int i = 0; i < rivals; ++i) s.rivals.push_back({10.0 + i, 0.1 * i, -1.5, 60.0, 0.3});
    s.position = 2; s.num_racers = 3; s.lap = 1; s.laps = 2; s.race_state = "running";
    return s;
}

static void test_roundtrip_state() {
    GameState s = make(2), p;
    std::string line = encode_state(s);
    CHECK(!line.empty() && line.back() == '\n');
    CHECK(parse_state(line, p));
    CHECK(p.frame == s.frame && p.t == s.t && same(p.player, s.player));
    CHECK(p.heading == s.heading && p.steer == s.steer);
    CHECK(p.collided == s.collided && p.wrong_way == s.wrong_way);
    CHECK(p.rivals.size() == 2 && same(p.rivals[0], s.rivals[0]) && same(p.rivals[1], s.rivals[1]));
    CHECK(p.position == 2 && p.num_racers == 3 && p.lap == 1 && p.laps == 2);
    CHECK(p.race_state == "running");
}

static void test_zero_rivals() {
    GameState p;
    CHECK(parse_state(encode_state(make(0)), p));
    CHECK(p.rivals.empty());
}

static void test_action_clamps() {
    Command c;
    CHECK(parse_command("{\"type\":\"action\",\"steer\":2,\"throttle\":-1,\"brake\":5}\n", c));
    CHECK(c.type == CommandType::Action && c.steer == 1 && c.throttle == 0 && c.brake == 1);
    CHECK(parse_command("{\"type\":\"action\",\"steer\":-9,\"throttle\":0.5,\"brake\":0.25}", c));
    CHECK(c.steer == -1 && c.throttle == 0.5 && c.brake == 0.25);
}

static void test_other_commands() {
    Command c;
    CHECK(parse_command("{\"type\":\"reset\"}\n", c) && c.type == CommandType::Reset);
    CHECK(parse_command("{\"type\":\"timescale\",\"value\":2.5}\n", c));
    CHECK(c.type == CommandType::Timescale && c.timescale == 2.5);
}

static void test_rejects_garbage() {
    Command c;
    GameState g;
    const char* bad[] = {"not json", "{}", "", "[1,2]", "{\"type\":\"bogus\"}",
                         "{\"type\":\"action\",\"steer\":1}", "{\"type\":\"timescale\"}"};
    for (const char* b : bad) CHECK(!parse_command(b, c));
    CHECK(!parse_state("{\"type\":\"state\"}", g));
    CHECK(!parse_state("garbage", g));
}

static void test_encode_rejects_non_finite() {
    const double nan = std::nan(""), inf = HUGE_VAL;
    GameState s = make(1);
    s.t = nan;
    CHECK(encode_state(s).empty());
    s = make(1);
    s.player.speed = inf;
    CHECK(encode_state(s).empty());
    s = make(2);
    s.rivals[1].x = -inf;
    CHECK(encode_state(s).empty());
    s = make(1);
    s.heading = nan;
    CHECK(encode_state(s).empty());
    CHECK(!encode_state(make(1)).empty());
}

int main() {
    test_roundtrip_state();
    test_zero_rivals();
    test_action_clamps();
    test_other_commands();
    test_rejects_garbage();
    test_encode_rejects_non_finite();
    if (g_fail) { std::printf("%d check(s) FAILED\n", g_fail); return 1; }
    std::printf("protocol_test: all passed\n");
    return 0;
}
