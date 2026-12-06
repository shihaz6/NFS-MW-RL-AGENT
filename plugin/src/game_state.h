// Reads the game state for the wire protocol, on the game thread.
//
// Addresses and pointer chains are exactly those of python/tools/probe.py
// (docs/recon/addresses.md), with the live findings of
// docs/recon/verification-run1/2/3.md applied. Every read is guarded; any null or
// invalid link on the player path (vehicle, physics state, GRaceStatus, the
// player's human GRacerInfo entry) yields race_state "loading" with zeroed
// values (never a crash, never invented values).
//
// Field mapping (game -> protocol):
//   player.x, player.y  = game x, game z      (ground plane; game y is up, verified C4/C5)
//   player.z            = game y              (height)
//   player.speed        = PVehicle mSpeed, m/s, signed (negative reversing; verified C3)
//   player.progress     = mPctRaceComplete / 100 (whole race, 0..1; verified C11 scale 0..100)
//   heading             = atan2(fwd.z, fwd.x) in radians (-pi..pi), the same plane and
//                         convention as python/nfsrl/track.py's tangent heading
//   steer               = PInput steering (-1..1). Run 1: positive steer increases probe's
//                         heading_yup = atan2(fwd.x, fwd.z); since heading here is
//                         pi/2 - heading_yup, positive steer DECREASES protocol heading
//   rivals[i]           = AI racers (GRacerInfo order); speed = |linear velocity| (unsigned),
//                         progress = pct/100. A rival whose chain is unreadable is skipped.
//   position            = GRacerInfo mRanking. 0 (seen transiently after load, C9) or a value
//                         above the racer count is invalid: the last valid rank of this race
//                         is reported, or 0 if none has been seen yet (forgotten on loading
//                         and during countdown, so a restart starts fresh).
//   num_racers          = GRaceStatus racer count
//   lap                 = laps completed (GRacerInfo +0x28; 0 at the start, +1 at each line
//                         crossing, 2 at the finish of a 2-lap race; verified run 2, C10)
//   laps                = 1 + round((raceLen - firstLapLen) / lapLen) (verified to give 2 for a
//                         2-lap circuit), else u8 [[PARMS+4]+0x28] if that index exists, else 1
//   wrong_way           = AIVehicleHuman wrong-way byte (verified to track reversing, C13)
//   collided            = UNCALIBRATED proxy, see collision_proxy(): true for one frame here when the
//                         car decelerates harder than COLLISION_DECEL_MS2 with brake < 0.5 while
//                         running. The Volatile status-bit candidate FAILED live (run 3: 0 at
//                         every confirmed impact) and is not used.
//                         TcpServer::publish_state() latches it until a frame carrying it has
//                         been handed to the client (CollisionLatch in mailbox.h).
//   race_state          = see derive_race_state()
#pragma once
#include <cstdint>
#include <string>

#include "mem.h"
#include "protocol.h"

namespace nfsrl {

// ---- collision proxy tuning (UNCALIBRATED; see collision_proxy) ----
constexpr double COLLISION_DECEL_MS2 = 25.0;   // ~2.5 g; live impacts: 52.9 -> 25.6 m/s in 1 s
constexpr double COLLISION_MAX_BRAKE = 0.5;    // brake >= this: a drop is attributed to braking
constexpr double COLLISION_MAX_JUMP_M = 50.0;  // larger position jump = teleport (restart), ignore

namespace addr {
constexpr uint32_t GAMEFLOW_STATE = 0x925E90;  // i32, 6 = racing / in game
constexpr int32_t FLOW_IN_GAME = 6;
constexpr uint32_t SIM_TIME = 0x9885D8;        // f32 seconds, frozen while paused / pre-race
constexpr uint32_t GRACESTATUS = 0x91E000;     // GRaceStatus* (null while loading)
constexpr uint32_t PLAYERS_BEGIN = 0x92CD7C;   // vehicle list 1 (PLAYERS): IVehicle** begin
constexpr uint32_t PLAYERS_COUNT = 0x92CD84;   // vehicle list 1 count
constexpr uint32_t SIMABLE_TABLE_BEGIN = 0x92FEB4;  // {u32 handle, ISimable*} pairs
constexpr uint32_t SIMABLE_TABLE_COUNT = 0x92FEBC;

constexpr uint32_t VT_PVEHICLE_IVEHICLE = 0x8AA828;
constexpr uint32_t VT_AIHUMAN_IVEHICLEAI = 0x8929F0;

// PVehicle, relative to IVehicle*
constexpr uint32_t PV_INPUT = 0x3C, PV_AI = 0x54, PV_SPEED = 0x70, PV_STAGING = 0xB1;
constexpr int32_t PV_TO_SIMABLE = -0x80;
constexpr uint32_t SIMABLE_RIGIDBODY = 0x4C, RB_DATA = 0x30;
// RigidBody::Volatile
constexpr uint32_t VOL_POS = 0x10, VOL_VEL = 0x20, VOL_FWD = 0x90;
constexpr uint32_t INP_STEER = 0x0C, INP_BRAKE = 0x20;
constexpr uint32_t AI_WRONGWAY = 0x79C;

// GRaceStatus (PC layout)
constexpr uint32_t RS_RACERINFO = 0x18, RI_STRIDE = 0x194, RS_RACERCOUNT = 0x1958;
constexpr uint32_t RS_PARMS = 0x1968, RS_ACTIVE = 0x198A;
constexpr uint32_t RS_RACELEN = 0x4484, RS_FIRSTLAP = 0x4488, RS_LAPLEN = 0x448C;
constexpr uint32_t PARMS_INDEX = 0x4, INDEX_NUMLAPS = 0x28;
// GRacerInfo
constexpr uint32_t RI_HSIM = 0x00, RI_CHAR = 0x04, RI_RANK = 0x10, RI_PCTRACE = 0x18;
constexpr uint32_t RI_FINISHED = 0x21, RI_LAPS = 0x28;
constexpr int MAX_RACERS = 16;
}  // namespace addr

// One frame of player motion for the collision proxy (protocol coordinates).
struct MotionSample {
    double t = 0;      // sim time, s
    double speed = 0;  // |linear velocity|, m/s
    double x = 0, y = 0, z = 0;
};

// UNCALIBRATED collision proxy (controller ruling after run 3). True when
//   dt = cur.t - prev.t > 0                       (not paused / frozen sim time)
//   and |cur.pos - prev.pos| <= COLLISION_MAX_JUMP_M  (not a restart teleport)
//   and brake < COLLISION_MAX_BRAKE                (not ordinary braking)
//   and (prev.speed - cur.speed) / dt > COLLISION_DECEL_MS2.
// The caller only evaluates it while the race is running.
bool collision_proxy(const MotionSample& prev, const MotionSample& cur, double brake);

// Per-race memory carried between frames (game thread only).
struct StateTracker {
    long long frame = 0;  // frames read since plugin load
    int last_rank = 0;
    bool have_prev = false;  // prev is a running frame of the current race
    MotionSample prev;
};

// Checked in this order:
// loading   : not in game (flow != 6, null/invalid pointers)
// countdown : staging 1 (verified: pre-race countdown is staging 1 & activelyRacing 1 with sim
//             time frozen; a race restart also shows staging 1, run 3). Staging 1 wins over
//             the finished flag, so a restart always reads as a new, non-running race even if
//             the flag were left over (its reset on restart is not yet observed). Staging 1 &
//             active 0 (older recon hypothesis, never seen live) is countdown as well.
// finished  : player's GRacerInfo finished flag (verified run 2, C15). Checked before running:
//             after the finish activelyRacing stays 1 and staging stays 0, so without the
//             priority a finished race would read as running. Sim time freezes ~0.05 s later.
//             GRaceStatus hasBeenWon is never used (not reset on restart, run 3); a win is
//             finished + position 1.
// running   : staging 0 & activelyRacing 1 (verified)
// loading   : staging 0 & activelyRacing 0 (verified: seen while loading)
// Note: sim time (t) and frame are NOT reset by a restart (run 3); detect a new episode by the
// countdown state, not by t or frame going backwards.
const char* derive_race_state(bool in_game, bool finished, uint8_t staging, uint8_t active);
// Number of laps from the race lengths; 0 if they do not give a sane value.
int derive_laps(float race_len, float first_lap_len, float lap_len);
// Heading (radians) of the forward vector in the protocol ground plane.
double heading_from_forward(float fwd_x, float fwd_z);

GameState read_game_state(const IMemory& m, StateTracker& tr);
// Live variant used by the plugin: ProcessMemory + a process-wide tracker.
// Game thread only.
GameState read_game_state();

}  // namespace nfsrl
