// Wire protocol mirror of python/nfsrl/protocol.py (newline-delimited JSON).
// Dependency-free: a small built-in JSON encoder/parser lives in protocol.cpp.
#pragma once
#include <string>
#include <vector>

namespace nfsrl {

struct Car {
    double x = 0, y = 0, z = 0, speed = 0, progress = 0;
};

struct GameState {
    long long frame = 0;
    double t = 0;
    Car player;
    double heading = 0;
    double steer = 0;
    bool collided = false;
    bool wrong_way = false;
    std::vector<Car> rivals;
    int position = 1;
    int num_racers = 1;
    int lap = 0;
    int laps = 1;
    std::string race_state = "loading";  // loading|countdown|running|finished
};

enum class CommandType { None, Action, Reset, Timescale };

struct Command {
    CommandType type = CommandType::None;
    double steer = 0, throttle = 0, brake = 0;  // Action (clamped on parse)
    double timescale = 1.0;                     // Timescale
};

// Returns an empty string if any float field is NaN/inf (never emits fake values).
// Encodes one state message, terminated by '\n'.
std::string encode_state(const GameState& s);
// Parses a state line (used by tests / tools). Returns false on malformed input.
bool parse_state(const std::string& line, GameState& out);
// Parses a command line. Action values are clamped (steer -1..1, throttle/brake 0..1).
// Returns false on malformed or unknown input.
bool parse_command(const std::string& line, Command& out);

}  // namespace nfsrl
