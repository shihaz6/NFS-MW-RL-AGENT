#include "protocol.h"

#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <memory>

namespace nfsrl {
namespace {

// ---- minimal JSON value + parser -------------------------------------------
struct Json {
    enum Kind { Null, Bool, Num, Str, Arr, Obj } kind = Null;
    bool b = false;
    double n = 0;
    std::string s;
    std::vector<Json> a;
    std::map<std::string, Json> o;
};

struct Parser {
    const std::string& src;
    size_t i = 0;
    explicit Parser(const std::string& s) : src(s) {}

    void ws() { while (i < src.size() && std::isspace((unsigned char)src[i])) ++i; }
    bool lit(const char* w) {
        size_t n = std::char_traits<char>::length(w);
        if (src.compare(i, n, w) != 0) return false;
        i += n;
        return true;
    }
    bool str(std::string& out) {
        if (i >= src.size() || src[i] != '"') return false;
        ++i;
        out.clear();
        while (i < src.size() && src[i] != '"') {
            char c = src[i++];
            if (c == '\\') {
                if (i >= src.size()) return false;
                char e = src[i++];
                switch (e) {
                    case 'n': out += '\n'; break;
                    case 't': out += '\t'; break;
                    case 'r': out += '\r'; break;
                    case 'b': out += '\b'; break;
                    case 'f': out += '\f'; break;
                    case '"': case '\\': case '/': out += e; break;
                    default: return false;  // \u not needed by this protocol
                }
            } else {
                out += c;
            }
        }
        if (i >= src.size()) return false;
        ++i;
        return true;
    }
    bool value(Json& v, int depth = 0) {
        if (depth > 16) return false;
        ws();
        if (i >= src.size()) return false;
        char c = src[i];
        if (c == '{') {
            ++i;
            v.kind = Json::Obj;
            ws();
            if (i < src.size() && src[i] == '}') { ++i; return true; }
            for (;;) {
                ws();
                std::string k;
                if (!str(k)) return false;
                ws();
                if (i >= src.size() || src[i++] != ':') return false;
                if (!value(v.o[k], depth + 1)) return false;
                ws();
                if (i >= src.size()) return false;
                if (src[i] == ',') { ++i; continue; }
                if (src[i] == '}') { ++i; return true; }
                return false;
            }
        }
        if (c == '[') {
            ++i;
            v.kind = Json::Arr;
            ws();
            if (i < src.size() && src[i] == ']') { ++i; return true; }
            for (;;) {
                v.a.emplace_back();
                if (!value(v.a.back(), depth + 1)) return false;
                ws();
                if (i >= src.size()) return false;
                if (src[i] == ',') { ++i; continue; }
                if (src[i] == ']') { ++i; return true; }
                return false;
            }
        }
        if (c == '"') { v.kind = Json::Str; return str(v.s); }
        if (lit("true")) { v.kind = Json::Bool; v.b = true; return true; }
        if (lit("false")) { v.kind = Json::Bool; v.b = false; return true; }
        if (lit("null")) { v.kind = Json::Null; return true; }
        const char* start = src.c_str() + i;
        char* end = nullptr;
        double d = std::strtod(start, &end);
        if (end == start || !std::isfinite(d)) return false;
        i += (size_t)(end - start);
        v.kind = Json::Num;
        v.n = d;
        return true;
    }
};

bool parse_json(const std::string& line, Json& root) {
    Parser p(line);
    if (!p.value(root)) return false;
    p.ws();
    return p.i == line.size() && root.kind == Json::Obj;
}

const Json* field(const Json& o, const char* k, Json::Kind kind) {
    auto it = o.o.find(k);
    if (it == o.o.end() || it->second.kind != kind) return nullptr;
    return &it->second;
}

bool get_num(const Json& o, const char* k, double& out) {
    const Json* j = field(o, k, Json::Num);
    if (!j) return false;
    out = j->n;
    return true;
}
bool get_int(const Json& o, const char* k, long long& out) {
    double d;
    if (!get_num(o, k, d)) return false;
    out = (long long)d;
    return true;
}
bool get_bool(const Json& o, const char* k, bool& out) {
    const Json* j = field(o, k, Json::Bool);
    if (!j) return false;
    out = j->b;
    return true;
}

bool car_from_json(const Json& j, Car& c) {
    if (j.kind != Json::Obj) return false;
    return get_num(j, "x", c.x) && get_num(j, "y", c.y) && get_num(j, "z", c.z) &&
           get_num(j, "speed", c.speed) && get_num(j, "progress", c.progress);
}

// ---- encoding ---------------------------------------------------------------
// Non-finite values are never emitted; encode_state returns "" instead
// (the Python side raises ValueError for the same input).
std::string num(double d) {
    char buf[40];
    std::snprintf(buf, sizeof buf, "%.17g", d);
    return buf;
}

bool car_finite(const Car& c) {
    return std::isfinite(c.x) && std::isfinite(c.y) && std::isfinite(c.z) &&
           std::isfinite(c.speed) && std::isfinite(c.progress);
}

std::string car_json(const Car& c) {
    return "{\"x\":" + num(c.x) + ",\"y\":" + num(c.y) + ",\"z\":" + num(c.z) +
           ",\"speed\":" + num(c.speed) + ",\"progress\":" + num(c.progress) + "}";
}

double clampd(double v, double lo, double hi) { return v < lo ? lo : (v > hi ? hi : v); }

bool valid_race_state(const std::string& s) {
    return s == "loading" || s == "countdown" || s == "running" || s == "finished";
}

}  // namespace

std::string encode_state(const GameState& s) {
    if (!std::isfinite(s.t) || !std::isfinite(s.heading) || !std::isfinite(s.steer) ||
        !car_finite(s.player))
        return std::string();
    for (const Car& r : s.rivals)
        if (!car_finite(r)) return std::string();
    std::string out = "{\"type\":\"state\",\"frame\":" + std::to_string(s.frame) +
                      ",\"t\":" + num(s.t) + ",\"player\":" + car_json(s.player) +
                      ",\"heading\":" + num(s.heading) + ",\"steer\":" + num(s.steer) +
                      ",\"collided\":" + (s.collided ? "true" : "false") +
                      ",\"wrong_way\":" + (s.wrong_way ? "true" : "false") + ",\"rivals\":[";
    for (size_t i = 0; i < s.rivals.size(); ++i) {
        if (i) out += ",";
        out += car_json(s.rivals[i]);
    }
    out += "],\"position\":" + std::to_string(s.position) +
           ",\"num_racers\":" + std::to_string(s.num_racers) +
           ",\"lap\":" + std::to_string(s.lap) + ",\"laps\":" + std::to_string(s.laps) +
           ",\"race_state\":\"" + s.race_state + "\"}\n";
    return out;
}

bool parse_state(const std::string& line, GameState& out) {
    Json r;
    if (!parse_json(line, r)) return false;
    const Json* type = field(r, "type", Json::Str);
    if (!type || type->s != "state") return false;
    GameState g;
    long long v;
    if (!get_int(r, "frame", g.frame) || !get_num(r, "t", g.t)) return false;
    const Json* p = field(r, "player", Json::Obj);
    if (!p || !car_from_json(*p, g.player)) return false;
    if (!get_num(r, "heading", g.heading) || !get_num(r, "steer", g.steer)) return false;
    if (!get_bool(r, "collided", g.collided) || !get_bool(r, "wrong_way", g.wrong_way)) return false;
    const Json* rv = field(r, "rivals", Json::Arr);
    if (!rv) return false;
    for (const Json& j : rv->a) {
        Car c;
        if (!car_from_json(j, c)) return false;
        g.rivals.push_back(c);
    }
    if (!get_int(r, "position", v)) return false;
    g.position = (int)v;
    if (!get_int(r, "num_racers", v)) return false;
    g.num_racers = (int)v;
    if (!get_int(r, "lap", v)) return false;
    g.lap = (int)v;
    if (!get_int(r, "laps", v)) return false;
    g.laps = (int)v;
    const Json* rs = field(r, "race_state", Json::Str);
    if (!rs || !valid_race_state(rs->s)) return false;
    g.race_state = rs->s;
    out = g;
    return true;
}

bool parse_command(const std::string& line, Command& out) {
    Json r;
    if (!parse_json(line, r)) return false;
    const Json* type = field(r, "type", Json::Str);
    if (!type) return false;
    Command c;
    if (type->s == "action") {
        c.type = CommandType::Action;
        if (!get_num(r, "steer", c.steer) || !get_num(r, "throttle", c.throttle) ||
            !get_num(r, "brake", c.brake))
            return false;
        c.steer = clampd(c.steer, -1.0, 1.0);
        c.throttle = clampd(c.throttle, 0.0, 1.0);
        c.brake = clampd(c.brake, 0.0, 1.0);
    } else if (type->s == "reset") {
        c.type = CommandType::Reset;
    } else if (type->s == "timescale") {
        c.type = CommandType::Timescale;
        if (!get_num(r, "value", c.timescale)) return false;
    } else {
        return false;
    }
    out = c;
    return true;
}

}  // namespace nfsrl
