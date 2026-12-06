"""Recon probe for NFS Most Wanted (PC v1.3, speed.exe).

Attaches to a running ``speed.exe`` with pymem and prints the candidate values
from ``docs/recon/addresses.md`` once per interval (default 1 s), so a human
driving the game can confirm each item (checklist C1..C16 and L1..L2).

All addresses are UNVERIFIED candidates from static analysis and community
sources. The probe only reads memory, unless one of the explicit test flags
(--set-game-speed / --set-full-speed) is given. Those write a single global
tweak and restore it on exit. Never use this tool to write positions, timers
or rival data.

Usage (from the repo root):
    python\\.venv\\Scripts\\python.exe python\\tools\\probe.py [--once] [--log FILE]
"""

from __future__ import annotations

import argparse
import ctypes
import hashlib
import math
import struct
import sys
import time
from ctypes import wintypes
from pathlib import Path

try:
    import pymem
    import pymem.exception
except ImportError:  # pragma: no cover - environment problem, reported to the user
    print("pymem is not installed in this interpreter (pip install pymem)", file=sys.stderr)
    raise SystemExit(3)

PROCESS_NAME = "speed.exe"
EXPECTED_SHA256 = "80774c2e5d619b4f120b48d4462896fd504c263399d203a238769cffde1d253c"
IMAGE_BASE = 0x400000
MAINLOOP_SIG = (0x663D30, bytes.fromhex("e80b91dfffe81639"))  # MainLoop entry bytes in v1.3
DEFAULT_EXE = Path(__file__).resolve().parents[2] / "game" / "speed.exe"

# ---- candidate addresses (see docs/recon/addresses.md) -------------------------
GAMEFLOW_STATE = 0x925E90      # i32, 6 = racing / in game
SIM_TIME = 0x9885D8            # f32, Sim::_mTime
SIM_TICK = 0x9885D4            # u32, Sim::_mTick
SIM_SYSTEM = 0x9885E0          # ptr, Sim::_mSystem (+0x18 base step, +0x1C timestep, +0x24 speed)
SCHEDULER = 0x9203B0           # ptr, Scheduler::fgScheduler (+0x20 tick period)
TWEAK_GAME_SPEED = 0x901B1C    # f32, default 1.0
TWEAK_FULL_SPEED = 0x925854    # u8, default 0
GRACESTATUS = 0x91E000         # ptr, GRaceStatus::fObj
VEHLIST_BASE = 0x92CD18        # ListableSet<IVehicle>::_mLists, stride 0x60, +4 begin, +0xC count
VEHLIST_STRIDE = 0x60
VEHLIST_PLAYERS = 1
VEHLIST_AIRACERS = 3
PLAYER_PVEHICLE_ALT = 0x92CD28  # ExOpts _PlayerPVehicle (ALL list, inline entry 0)
SIMABLE_TABLE_BEGIN = 0x92FEB4  # sorted {u32 handle, ISimable*} pairs
SIMABLE_TABLE_COUNT = 0x92FEBC
STATIC_SPEED_MPH = 0x914654    # f32, muki01 (S5)
STATIC_POS = 0x9386D8          # 3 x f32, muki01 teleporter (S5); READ ONLY

VT_PVEHICLE_IVEHICLE = 0x8AA828
VT_RBVEHICLE_IRIGIDBODY = 0x8AC880
VT_AIHUMAN_IVEHICLEAI = 0x8929F0
VT_INPUTPLAYER = {0x8AC670: "InputPlayer", 0x8AC708: "InputPlayerDrag"}

# PVehicle offsets relative to the IVehicle* pointer
PV_SPEED, PV_ABSSPEED, PV_SPEEDO = 0x70, 0x74, 0x78
PV_TIMEINAIR, PV_SLIP, PV_WHEELS, PV_LOCALVEL = 0x7C, 0x80, 0x84, 0x88
PV_STAGING, PV_PHYSMODE = 0xB1, 0xAC
PV_INPUT, PV_AI = 0x3C, 0x54
PV_TO_SIMABLE = -0x80
SIMABLE_RIGIDBODY = 0x4C
RB_DATA = 0x30
VOL_QUAT, VOL_POS, VOL_STATUSPREV, VOL_VEL, VOL_STATUS = 0x00, 0x10, 0x1C, 0x20, 0x4C
VOL_INDEX, VOL_RIGHT, VOL_UP, VOL_FWD = 0x5E, 0x70, 0x80, 0x90
INP_STEER, INP_GAS, INP_BRAKE, INP_HANDBRAKE, INP_NOS = 0x0C, 0x1C, 0x20, 0x24, 0x29
AI_WRONGWAY, AI_AICONTROL = 0x79C, 0x788

# GRaceStatus (PC layout)
RS_RACERINFO, RI_STRIDE, RS_RACERCOUNT = 0x18, 0x194, 0x1958
RS_PLAYMODE, RS_CONTEXT, RS_PARMS = 0x1960, 0x1964, 0x1968
RS_MASTERTIMER, RS_ACTIVE, RS_HASBEENWON = 0x1970, 0x198A, 0x4554
RS_RACELEN, RS_FIRSTLAP, RS_LAPLEN = 0x4484, 0x4488, 0x448C
RI_HSIM, RI_CHAR, RI_NAME, RI_RANK, RI_PCTRACE = 0x00, 0x04, 0x08, 0x10, 0x18
RI_FINISHED, RI_PCTLAP, RI_LAPS, RI_DISTNEXT, RI_DIST = 0x21, 0x24, 0x28, 0xF8, 0xFC
RI_RACETIMER = 0x14C

FLOW_NAMES = {0: "none", 1: "loading-FE", 2: "unloading-FE", 3: "frontend", 4: "loading-region",
              5: "loading-track", 6: "racing", 7: "unloading-track", 8: "unloading-region", 9: "exit"}


def valid_ptr(p: int | None) -> bool:
    return p is not None and 0x10000 <= p < 0x7FFF0000


class Mem:
    """Safe reads: every accessor returns None instead of raising."""

    def __init__(self, pm: "pymem.Pymem"):
        self.pm = pm

    def raw(self, addr: int | None, size: int) -> bytes | None:
        if not valid_ptr(addr):
            return None
        try:
            return self.pm.read_bytes(addr, size)
        except Exception:
            return None

    def u8(self, a):
        b = self.raw(a, 1)
        return None if b is None else b[0]

    def u32(self, a):
        b = self.raw(a, 4)
        return None if b is None else struct.unpack("<I", b)[0]

    def i32(self, a):
        b = self.raw(a, 4)
        return None if b is None else struct.unpack("<i", b)[0]

    def f32(self, a):
        b = self.raw(a, 4)
        return None if b is None else struct.unpack("<f", b)[0]

    def vec(self, a, n=3):
        b = self.raw(a, 4 * n)
        return None if b is None else struct.unpack("<%df" % n, b)

    def cstr(self, a, n=32):
        p = self.u32(a)
        if not valid_ptr(p):
            return None
        b = self.raw(p, n)
        if b is None:  # string may end near a page boundary: read byte by byte
            out = bytearray()
            for i in range(n):
                c = self.u8(p + i)
                if c is None or c == 0:
                    break
                out.append(c)
            b = bytes(out)
        return b.split(b"\0", 1)[0].decode("latin-1", "replace")

    def ptr(self, a):
        p = self.u32(a)
        return p if valid_ptr(p) else None


def fmt(v, spec=".3f"):
    if v is None:
        return "?"
    if isinstance(v, (tuple, list)):
        return "(" + ", ".join(fmt(x, spec) for x in v) + ")"
    if isinstance(v, float):
        return format(v, spec)
    return str(v)


def hx(v):
    return "?" if v is None else "0x%08X" % v


def norm(v):
    return None if v is None else math.sqrt(sum(c * c for c in v))


def process_image_path(pm) -> Path | None:
    try:
        k32 = ctypes.WinDLL("kernel32", use_last_error=True)
        fn = k32.QueryFullProcessImageNameW
        fn.argtypes = [wintypes.HANDLE, wintypes.DWORD, wintypes.LPWSTR, ctypes.POINTER(wintypes.DWORD)]
        fn.restype = wintypes.BOOL
        buf = ctypes.create_unicode_buffer(1024)
        size = wintypes.DWORD(len(buf))
        if fn(pm.process_handle, 0, buf, ctypes.byref(size)):
            return Path(buf.value)
    except Exception:
        pass
    return None


def sha256_of(path: Path) -> str | None:
    try:
        h = hashlib.sha256()
        with open(path, "rb") as f:
            for chunk in iter(lambda: f.read(1 << 20), b""):
                h.update(chunk)
        return h.hexdigest()
    except OSError:
        return None


class Probe:
    def __init__(self, args):
        self.args = args
        self.pm = None
        self.m: Mem | None = None
        self.prev_tick = None
        self.prev_time = None
        self.prev_wall = None
        self.restore: list[tuple[str, int, object]] = []
        self.log = open(args.log, "a", encoding="utf-8") if args.log else None

    # -- output ------------------------------------------------------------------
    def out(self, line: str = ""):
        print(line, flush=True)
        if self.log:
            self.log.write(line + "\n")
            self.log.flush()

    # -- attach ------------------------------------------------------------------
    def attach(self) -> bool:
        try:
            self.pm = pymem.Pymem(PROCESS_NAME)
        except pymem.exception.ProcessNotFound:
            return False
        except Exception as e:  # e.g. access denied
            self.out(f"[probe] cannot open {PROCESS_NAME}: {e!r} (try an elevated terminal)")
            return False
        self.m = Mem(self.pm)
        self.prev_tick = self.prev_time = self.prev_wall = None
        self.header()
        self.apply_test_writes()
        return True

    def header(self):
        m = self.m
        path = process_image_path(self.pm) or DEFAULT_EXE
        digest = sha256_of(path)
        mz = m.raw(IMAGE_BASE, 2)
        sig = m.raw(MAINLOOP_SIG[0], len(MAINLOOP_SIG[1]))
        self.out("=" * 78)
        self.out(f"[probe] attached pid={self.pm.process_id} image={path}")
        self.out(f"[probe] base=0x{IMAGE_BASE:X} MZ={'ok' if mz == b'MZ' else 'MISSING'} "
                 f"MainLoop-sig={'MATCH' if sig == MAINLOOP_SIG[1] else 'MISMATCH'}")
        if digest is None:
            self.out("[probe] SHA-256: could not read image file")
        else:
            self.out(f"[probe] SHA-256 {digest} {'MATCH v1.3' if digest == EXPECTED_SHA256 else 'MISMATCH - addresses may be wrong'}")
        if sig != MAINLOOP_SIG[1]:
            self.out("[probe] WARNING: code signature differs; this is not the expected v1.3 build")
        self.out("=" * 78)

    def apply_test_writes(self):
        a = self.args
        try:
            if a.set_game_speed is not None:
                old = self.pm.read_float(TWEAK_GAME_SPEED)
                self.restore.append(("f32", TWEAK_GAME_SPEED, old))
                self.pm.write_float(TWEAK_GAME_SPEED, float(a.set_game_speed))
                self.out(f"[probe] TEST WRITE Tweak_GameSpeed {old} -> {a.set_game_speed} (restored on exit)")
            if a.set_full_speed:
                old = self.pm.read_uchar(TWEAK_FULL_SPEED)
                self.restore.append(("u8", TWEAK_FULL_SPEED, old))
                self.pm.write_uchar(TWEAK_FULL_SPEED, 1)
                self.out(f"[probe] TEST WRITE Tweak_FullSpeedMode {old} -> 1 (restored on exit)")
        except Exception as e:
            self.out(f"[probe] test write failed: {e!r}")

    def undo_test_writes(self):
        for kind, addr, old in reversed(self.restore):
            try:
                if kind == "f32":
                    self.pm.write_float(addr, float(old))
                else:
                    self.pm.write_uchar(addr, int(old))
                self.out(f"[probe] restored 0x{addr:X} -> {old}")
            except Exception as e:
                self.out(f"[probe] could not restore 0x{addr:X}: {e!r}")
        self.restore.clear()

    def alive(self) -> bool:
        return self.m is not None and self.m.raw(IMAGE_BASE, 2) == b"MZ"

    # -- helpers -----------------------------------------------------------------
    def vehicle_list(self, k: int):
        m = self.m
        hdr = VEHLIST_BASE + k * VEHLIST_STRIDE
        begin, count = m.u32(hdr + 4), m.i32(hdr + 0xC)
        if not valid_ptr(begin) or count is None or not (0 <= count <= 64):
            return [], count
        b = m.raw(begin, 4 * count) or b""
        return [x for x in struct.unpack("<%dI" % (len(b) // 4), b)], count

    def rigid(self, simable: int | None):
        """ISimable* -> (IRigidBody*, Volatile*)."""
        m = self.m
        rb = m.ptr(simable + SIMABLE_RIGIDBODY) if valid_ptr(simable) else None
        sp = m.ptr(rb + RB_DATA) if rb else None
        vol = m.ptr(sp) if sp else None
        return rb, vol

    def simable_table(self) -> dict[int, int]:
        m = self.m
        begin, n = m.u32(SIMABLE_TABLE_BEGIN), m.i32(SIMABLE_TABLE_COUNT)
        if not valid_ptr(begin) or n is None or not (0 < n <= 1024):
            return {}
        b = m.raw(begin, 8 * n)
        if b is None:
            return {}
        vals = struct.unpack("<%dI" % (2 * n), b)
        return {vals[i]: vals[i + 1] for i in range(0, len(vals), 2)}

    # -- one sample ----------------------------------------------------------------
    def sample(self):
        m = self.m
        now = time.perf_counter()
        flow = m.i32(GAMEFLOW_STATE)
        sim_t, sim_tick = m.f32(SIM_TIME), m.u32(SIM_TICK)
        sysp = m.ptr(SIM_SYSTEM)
        sched = m.ptr(SCHEDULER)
        rate_t = rate_k = None
        if self.prev_wall is not None and None not in (sim_t, sim_tick, self.prev_time, self.prev_tick):
            dt = now - self.prev_wall
            if dt > 0:
                rate_t = (sim_t - self.prev_time) / dt
                rate_k = (sim_tick - self.prev_tick) / dt
        self.prev_wall, self.prev_time, self.prev_tick = now, sim_t, sim_tick

        self.out(f"--- {time.strftime('%H:%M:%S')} ---------------------------------------------")
        self.out(f"flow={flow}({FLOW_NAMES.get(flow, '?')}) simTime={fmt(sim_t)} simTick={sim_tick} "
                 f"simTime/s={fmt(rate_t, '.2f')} simTick/s={fmt(rate_k, '.1f')}")
        self.out(f"sim: speed={fmt(m.f32(sysp + 0x24) if sysp else None)} timestep={fmt(m.f32(sysp + 0x1C) if sysp else None, '.5f')} "
                 f"base={fmt(m.f32(sysp + 0x18) if sysp else None, '.5f')} sched.period={fmt(m.f32(sched + 0x20) if sched else None, '.5f')} "
                 f"Tweak_GameSpeed={fmt(m.f32(TWEAK_GAME_SPEED))} FullSpeed={m.u8(TWEAK_FULL_SPEED)}")

        # ---- player
        plist, pcount = self.vehicle_list(VEHLIST_PLAYERS)
        v = plist[0] if plist and valid_ptr(plist[0]) else None
        v_alt = m.ptr(PLAYER_PVEHICLE_ALT)
        vt = m.u32(v) if v else None
        self.out(f"player V={hx(v)} (PLAYERS count={pcount}) alt[0x92CD28]={hx(v_alt)} same={v == v_alt if v else '?'} "
                 f"vt={hx(vt)} {'OK' if vt == VT_PVEHICLE_IVEHICLE else 'UNEXPECTED' if vt else ''}")
        vol = None
        if v:
            sp, asp, spd = m.f32(v + PV_SPEED), m.f32(v + PV_ABSSPEED), m.f32(v + PV_SPEEDO)
            s = v + PV_TO_SIMABLE
            rb, vol = self.rigid(s)
            vel = m.vec(vol + VOL_VEL) if vol else None
            self.out(f"speed: mSpeed={fmt(sp)} (x3.6={fmt(sp * 3.6 if sp is not None else None, '.1f')} km/h, "
                     f"x2.237={fmt(sp * 2.237 if sp is not None else None, '.1f')} mph) mAbsSpeed={fmt(asp)} "
                     f"mSpeedometer={fmt(spd)} |vel|={fmt(norm(vel))} static_mph={fmt(m.f32(STATIC_SPEED_MPH), '.1f')}")
            self.out(f"car: staging={m.u8(v + PV_STAGING)} physMode={m.i32(v + PV_PHYSMODE)} air={fmt(m.f32(v + PV_TIMEINAIR))} "
                     f"slip={fmt(m.f32(v + PV_SLIP))} wheelsOnGround={m.u32(v + PV_WHEELS)} localVel={fmt(m.vec(v + PV_LOCALVEL), '.2f')}")
            rbvt = m.u32(rb) if rb else None
            pos = m.vec(vol + VOL_POS) if vol else None
            self.out(f"pos: {fmt(pos, '.2f')} static_pos={fmt(m.vec(STATIC_POS), '.2f')} RB={hx(rb)} vt={hx(rbvt)} "
                     f"{'OK' if rbvt == VT_RBVEHICLE_IRIGIDBODY else 'UNEXPECTED' if rbvt else ''} VOL={hx(vol)} idx={m.u8(vol + VOL_INDEX) if vol else '?'}")
            fwd = m.vec(vol + VOL_FWD) if vol else None
            if fwd:
                h_y = math.degrees(math.atan2(fwd[0], fwd[2]))
                h_z = math.degrees(math.atan2(fwd[1], fwd[0]))
            else:
                h_y = h_z = None
            self.out(f"fwd={fmt(fwd)} up={fmt(m.vec(vol + VOL_UP) if vol else None)} heading_yup={fmt(h_y, '.1f')} "
                     f"heading_zup={fmt(h_z, '.1f')} quat={fmt(m.vec(vol + VOL_QUAT, 4) if vol else None)}")
            st, stp = (m.u32(vol + VOL_STATUS), m.u32(vol + VOL_STATUSPREV)) if vol else (None, None)
            bits = "" if st is None else f" world={st >> 2 & 1} object={st >> 3 & 1} ground={st >> 15 & 1}"
            self.out(f"volStatus={hx(st)}{bits} prev={hx(stp)}")
            inp = m.ptr(v + PV_INPUT)
            ivt = m.u32(inp) if inp else None
            if inp:
                self.out(f"input: INP={hx(inp)} vt={hx(ivt)}({VT_INPUTPLAYER.get(ivt, '?')}) steer={fmt(m.f32(inp + INP_STEER))} "
                         f"gas={fmt(m.f32(inp + INP_GAS))} brake={fmt(m.f32(inp + INP_BRAKE))} "
                         f"handbrake={fmt(m.f32(inp + INP_HANDBRAKE))} nos={m.u8(inp + INP_NOS)}")
            else:
                self.out("input: INP=?")
            ai = m.ptr(v + PV_AI)
            aivt = m.u32(ai) if ai else None
            self.out(f"ai: AI={hx(ai)} vt={hx(aivt)} {'OK' if aivt == VT_AIHUMAN_IVEHICLEAI else 'UNEXPECTED' if aivt else ''} "
                     f"wrongWay={m.u8(ai + AI_WRONGWAY) if ai else '?'} aiControl={m.u8(ai + AI_AICONTROL) if ai else '?'}")

        # ---- race status
        rs = m.ptr(GRACESTATUS)
        if not rs:
            self.out("race: GRaceStatus=null")
            return
        count = m.i32(rs + RS_RACERCOUNT)
        parms = m.ptr(rs + RS_PARMS)
        idx = m.ptr(parms + 4) if parms else None
        total_laps = m.u8(idx + 0x28) if idx else None
        mt = rs + RS_MASTERTIMER
        rl, fl, sl = m.f32(rs + RS_RACELEN), m.f32(rs + RS_FIRSTLAP), m.f32(rs + RS_LAPLEN)
        laps_est = None
        if None not in (rl, fl, sl) and sl and sl > 1e-3:
            laps_est = 1 + round((rl - fl) / sl)
        self.out(f"race: RS={hx(rs)} racers={count} playMode={m.i32(rs + RS_PLAYMODE)} context={m.i32(rs + RS_CONTEXT)} "
                 f"activelyRacing={m.u8(rs + RS_ACTIVE)} hasBeenWon={m.u8(rs + RS_HASBEENWON)} "
                 f"masterTimer(start={fmt(m.f32(mt))}, total={fmt(m.f32(mt + 4))}, running={m.u8(mt + 8)})")
        self.out(f"laps: totalLaps={total_laps} (PARMS={hx(parms)} idx={hx(idx)}) raceLen={fmt(rl, '.1f')} "
                 f"firstLap={fmt(fl, '.1f')} lapLen={fmt(sl, '.1f')} lapsFromLengths={laps_est}")
        if self.args.no_racers or count is None or not (0 < count <= 16):
            return
        table = self.simable_table()
        humans = ais = 0
        for i in range(count):
            ri = rs + RS_RACERINFO + i * RI_STRIDE
            hsim, char = m.u32(ri + RI_HSIM), m.u32(ri + RI_CHAR)
            human = char == 0
            humans += human
            ais += (not human) and char is not None
            timer_start, timer_total, timer_run = m.f32(ri + RI_RACETIMER), m.f32(ri + RI_RACETIMER + 4), m.u8(ri + RI_RACETIMER + 8)
            race_time = None
            if None not in (timer_total, timer_run):
                race_time = timer_total + ((sim_t - timer_start) if timer_run and None not in (sim_t, timer_start) else 0.0)
            simable = table.get(hsim) if hsim is not None else None
            _, rvol = self.rigid(simable)
            rpos = m.vec(rvol + VOL_POS) if rvol else None
            rvel = m.vec(rvol + VOL_VEL) if rvol else None
            self.out(f"  racer[{i}] {'HUMAN' if human else 'ai   '} name={m.cstr(ri + RI_NAME)!r} rank={m.i32(ri + RI_RANK)} "
                     f"pctRace={fmt(m.f32(ri + RI_PCTRACE), '.2f')} pctLap={fmt(m.f32(ri + RI_PCTLAP), '.2f')} "
                     f"laps={m.i32(ri + RI_LAPS)} finished={m.u8(ri + RI_FINISHED)} "
                     f"distNext={fmt(m.f32(ri + RI_DISTNEXT), '.1f')} dist={fmt(m.f32(ri + RI_DIST), '.1f')} "
                     f"raceTime={fmt(race_time, '.2f')}")
            self.out(f"           hSim={hx(hsim)} S={hx(simable)} pos={fmt(rpos, '.2f')} spd={fmt(norm(rvel), '.2f')}")
        alist, acount = self.vehicle_list(VEHLIST_AIRACERS)
        self.out(f"racers: humans={humans} ai={ais} | airacers list count={acount}")
        for j, av in enumerate(alist[:16]):
            if not valid_ptr(av):
                continue
            _, avol = self.rigid(av + PV_TO_SIMABLE)
            self.out(f"  airacer[{j}] V={hx(av)} mSpeed={fmt(m.f32(av + PV_SPEED), '.2f')} "
                     f"pos={fmt(m.vec(avol + VOL_POS) if avol else None, '.2f')}")

    # -- main loop -----------------------------------------------------------------
    def run(self) -> int:
        a = self.args
        waiting_said = False
        try:
            while True:
                if self.pm is None or not self.alive():
                    if self.pm is not None:
                        self.out("[probe] lost the process; waiting for it to come back")
                        self.pm = self.m = None
                        self.restore.clear()
                    if not self.attach():
                        if a.once:
                            self.out(f"[probe] {PROCESS_NAME} is not running")
                            return 2
                        if not waiting_said:
                            self.out(f"[probe] waiting for {PROCESS_NAME} ... (Ctrl+C to quit)")
                            waiting_said = True
                        time.sleep(a.interval)
                        continue
                    waiting_said = False
                try:
                    self.sample()
                except Exception as e:  # never die on a bad read path
                    self.out(f"[probe] sample error: {e!r}")
                if a.once:
                    return 0
                time.sleep(a.interval)
        except KeyboardInterrupt:
            self.out("[probe] stopped")
            return 0
        finally:
            if self.pm is not None and self.restore:
                self.undo_test_writes()
            if self.log:
                self.log.close()


def parse_args(argv=None):
    p = argparse.ArgumentParser(description="NFS MW v1.3 recon probe (pymem)")
    p.add_argument("--interval", type=float, default=1.0, help="seconds between samples (default 1)")
    p.add_argument("--once", action="store_true", help="print one sample (or report not running) and exit")
    p.add_argument("--log", metavar="FILE", help="also append output to FILE")
    p.add_argument("--no-racers", action="store_true", help="skip the per-racer block")
    p.add_argument("--set-game-speed", type=float, metavar="X",
                   help="TEST ONLY (check L2): write Tweak_GameSpeed=X, restored on exit")
    p.add_argument("--set-full-speed", action="store_true",
                   help="TEST ONLY (check L3): set Tweak_FullSpeedMode=1 (no rendering), restored on exit")
    return p.parse_args(argv)


def main(argv=None) -> int:
    return Probe(parse_args(argv)).run()


if __name__ == "__main__":
    raise SystemExit(main())
