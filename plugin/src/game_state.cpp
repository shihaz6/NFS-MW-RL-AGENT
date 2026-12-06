#include "game_state.h"

#include <cmath>
#include <cstring>

namespace nfsrl {

using namespace addr;

namespace {

bool finite3(const float v[3]) {
    return std::isfinite(v[0]) && std::isfinite(v[1]) && std::isfinite(v[2]);
}

// ISimable* -> RigidBody::Volatile*, as probe.py's rigid().
bool volatile_of(const IMemory& m, uint32_t simable, uint32_t& vol) {
    uint32_t rb, sp;
    return valid_ptr(simable) && rd_ptr(m, simable + SIMABLE_RIGIDBODY, rb) &&
           rd_ptr(m, rb + RB_DATA, sp) && rd_ptr(m, sp, vol);
}

// Racer handle -> ISimable* via the sorted {handle, ISimable*} table.
bool simable_of(const IMemory& m, uint32_t handle, uint32_t& simable) {
    uint32_t begin;
    int32_t n;
    if (!rd_ptr(m, SIMABLE_TABLE_BEGIN, begin) || !rd(m, SIMABLE_TABLE_COUNT, n)) return false;
    if (n <= 0 || n > 1024) return false;
    uint32_t pairs[2 * 1024];
    if (!m.read(begin, pairs, 8u * (uint32_t)n)) return false;
    for (int i = 0; i < n; ++i) {
        if (pairs[2 * i] == handle) {
            simable = pairs[2 * i + 1];
            return valid_ptr(simable);
        }
    }
    return false;
}

struct RacerInfo {
    uint32_t hsim = 0, character = 0;
    int32_t rank = 0, laps = 0;
    float pct = 0;
    uint8_t finished = 0;
};

bool read_racer(const IMemory& m, uint32_t ri, RacerInfo& out) {
    uint8_t b[0x2C];
    if (!valid_ptr(ri) || !m.read(ri, b, sizeof b)) return false;
    std::memcpy(&out.hsim, b + RI_HSIM, 4);
    std::memcpy(&out.character, b + RI_CHAR, 4);
    std::memcpy(&out.rank, b + RI_RANK, 4);
    std::memcpy(&out.pct, b + RI_PCTRACE, 4);
    out.finished = b[RI_FINISHED];
    std::memcpy(&out.laps, b + RI_LAPS, 4);
    return true;
}

GameState loading_state(StateTracker& tr, double t) {
    GameState s;  // protocol defaults: zeros, race_state "loading"
    s.frame = tr.frame;
    s.t = t;
    s.position = tr.last_rank = 0;
    tr.have_prev = false;
    return s;
}

}  // namespace

const char* derive_race_state(bool in_game, bool finished, uint8_t staging, uint8_t active) {
    if (!in_game) return "loading";
    if (staging) return "countdown";  // pre-race and every restart (run 3), whatever else is set
    if (finished) return "finished";  // before running: active stays 1 after the finish (run 2)
    return active ? "running" : "loading";
}

int derive_laps(float race_len, float first_lap_len, float lap_len) {
    if (!std::isfinite(race_len) || !std::isfinite(first_lap_len) || !std::isfinite(lap_len))
        return 0;
    if (race_len <= 0.0f || lap_len <= 1e-3f) return 0;
    long n = 1 + std::lround((double)(race_len - first_lap_len) / (double)lap_len);
    return (n >= 1 && n <= 99) ? (int)n : 0;
}

bool collision_proxy(const MotionSample& prev, const MotionSample& cur, double brake) {
    double dt = cur.t - prev.t;
    if (!(dt > 0.0)) return false;
    double dx = cur.x - prev.x, dy = cur.y - prev.y, dz = cur.z - prev.z;
    if (dx * dx + dy * dy + dz * dz > COLLISION_MAX_JUMP_M * COLLISION_MAX_JUMP_M) return false;
    if (!(brake < COLLISION_MAX_BRAKE)) return false;
    return (prev.speed - cur.speed) / dt > COLLISION_DECEL_MS2;
}

double heading_from_forward(float fwd_x, float fwd_z) {
    if (fwd_x == 0.0f && fwd_z == 0.0f) return 0.0;
    return std::atan2((double)fwd_z, (double)fwd_x);
}

GameState read_game_state(const IMemory& m, StateTracker& tr) {
    ++tr.frame;
    float t32 = 0.0f;
    double t = (rd(m, SIM_TIME, t32) && std::isfinite(t32)) ? (double)t32 : 0.0;

    // ---- in game?
    int32_t flow = 0;
    if (!rd(m, GAMEFLOW_STATE, flow) || flow != FLOW_IN_GAME) return loading_state(tr, t);

    // ---- player vehicle (PLAYERS list entry 0) and its physics state
    uint32_t list, v, vt;
    int32_t count = 0;
    if (!rd_ptr(m, PLAYERS_BEGIN, list) || !rd(m, PLAYERS_COUNT, count) || count <= 0 || count > 64)
        return loading_state(tr, t);
    if (!rd_ptr(m, list, v) || !rd(m, v, vt) || vt != VT_PVEHICLE_IVEHICLE) return loading_state(tr, t);
    uint8_t pv[0xB4];
    if (!m.read(v, pv, sizeof pv)) return loading_state(tr, t);
    float speed;
    uint32_t inp, ai;
    std::memcpy(&speed, pv + PV_SPEED, 4);
    std::memcpy(&inp, pv + PV_INPUT, 4);
    std::memcpy(&ai, pv + PV_AI, 4);
    uint8_t staging = pv[PV_STAGING];

    uint32_t vol;
    if (!volatile_of(m, v + (uint32_t)PV_TO_SIMABLE, vol)) return loading_state(tr, t);
    uint8_t vb[0xA0];
    if (!m.read(vol, vb, sizeof vb)) return loading_state(tr, t);
    float pos[3], vel[3], fwd[3];
    std::memcpy(pos, vb + VOL_POS, sizeof pos);
    std::memcpy(vel, vb + VOL_VEL, sizeof vel);
    std::memcpy(fwd, vb + VOL_FWD, sizeof fwd);
    if (!finite3(pos) || !finite3(vel) || !finite3(fwd) || !std::isfinite(speed))
        return loading_state(tr, t);

    // ---- race status
    uint32_t rs;
    int32_t racers = 0;
    uint8_t active = 0;
    if (!rd_ptr(m, GRACESTATUS, rs) || !rd(m, rs + RS_RACERCOUNT, racers) || racers < 1 ||
        racers > MAX_RACERS || !rd(m, rs + RS_ACTIVE, active))
        return loading_state(tr, t);

    GameState s;
    s.frame = tr.frame;
    s.t = t;
    s.player.x = pos[0];
    s.player.y = pos[2];
    s.player.z = pos[1];
    s.player.speed = speed;
    s.heading = heading_from_forward(fwd[0], fwd[2]);
    float steer = 0.0f, brake = 0.0f;
    if (valid_ptr(inp) && rd(m, inp + INP_STEER, steer) && std::isfinite(steer)) s.steer = steer;
    if (!valid_ptr(inp) || !rd(m, inp + INP_BRAKE, brake) || !std::isfinite(brake)) brake = 0.0f;
    uint32_t aivt = 0;
    uint8_t ww = 0;
    s.wrong_way = valid_ptr(ai) && rd(m, ai, aivt) && aivt == VT_AIHUMAN_IVEHICLEAI &&
                  rd(m, ai + AI_WRONGWAY, ww) && ww != 0;
    s.num_racers = racers;

    // ---- racers: first human entry is the player, the others are rivals
    bool have_player = false;
    RacerInfo me;
    for (int i = 0; i < racers; ++i) {
        RacerInfo r;
        if (!read_racer(m, rs + RS_RACERINFO + (uint32_t)i * RI_STRIDE, r)) continue;
        if (r.character == 0) {
            if (!have_player) {
                me = r;
                have_player = true;
            }
            continue;
        }
        uint32_t simable, rvol;
        float rpv[6];  // position (VOL+0x10), velocity (VOL+0x20)
        if (!simable_of(m, r.hsim, simable) || !volatile_of(m, simable, rvol) ||
            !m.read(rvol + VOL_POS, rpv, sizeof rpv))
            continue;
        if (!finite3(rpv) || !finite3(rpv + 3) || !std::isfinite(r.pct)) continue;
        Car c;
        c.x = rpv[0];
        c.y = rpv[2];
        c.z = rpv[1];
        c.speed = std::sqrt((double)rpv[3] * rpv[3] + (double)rpv[4] * rpv[4] + (double)rpv[5] * rpv[5]);
        c.progress = r.pct / 100.0;
        s.rivals.push_back(c);
    }

    // No readable human racer entry: no progress, lap or finish flag -> not usable.
    if (!have_player || !std::isfinite(me.pct)) return loading_state(tr, t);
    s.race_state = derive_race_state(true, me.finished != 0, staging, active);
    if (s.race_state == "loading") return loading_state(tr, t);
    if (s.race_state == "countdown") tr.last_rank = 0;  // new race (or restart): forget old rank

    s.player.progress = me.pct / 100.0;
    s.lap = me.laps > 0 ? me.laps : 0;
    if (me.rank >= 1 && me.rank <= racers) tr.last_rank = me.rank;
    s.position = tr.last_rank;

    float rl = 0, fl = 0, sl = 0;
    int laps = 0;
    if (rd(m, rs + RS_RACELEN, rl) && rd(m, rs + RS_FIRSTLAP, fl) && rd(m, rs + RS_LAPLEN, sl))
        laps = derive_laps(rl, fl, sl);
    if (laps == 0) {
        uint32_t parms, idx;
        uint8_t n = 0;
        if (rd_ptr(m, rs + RS_PARMS, parms) && rd_ptr(m, parms + PARMS_INDEX, idx) &&
            rd(m, idx + INDEX_NUMLAPS, n) && n >= 1)
            laps = n;
    }
    s.laps = laps > 0 ? laps : 1;

    // ---- collision: UNCALIBRATED deceleration proxy, running frames only
    if (s.race_state == "running") {
        MotionSample cur;
        cur.t = t;
        cur.speed = std::sqrt((double)vel[0] * vel[0] + (double)vel[1] * vel[1] + (double)vel[2] * vel[2]);
        cur.x = s.player.x;
        cur.y = s.player.y;
        cur.z = s.player.z;
        s.collided = tr.have_prev && collision_proxy(tr.prev, cur, brake);
        tr.prev = cur;
        tr.have_prev = true;
    } else {
        tr.have_prev = false;
    }
    return s;
}

GameState read_game_state() {
    static ProcessMemory mem;
    static StateTracker tracker;
    return read_game_state(mem, tracker);
}

}  // namespace nfsrl
