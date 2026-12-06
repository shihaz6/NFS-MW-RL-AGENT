"""Wire protocol: newline-delimited JSON over TCP (plugin is the server).

State (plugin -> agent):
  {"type":"state","frame":int,"t":float,"player":CAR,"heading":float,"steer":float,
   "collided":bool,"wrong_way":bool,"rivals":[CAR,...],"position":int,
   "num_racers":int,"lap":int,"laps":int,"race_state":str}
  CAR = {"x","y","z","speed","progress"}
Commands (agent -> plugin):
  {"type":"action","steer":-1..1,"throttle":0..1,"brake":0..1}
  {"type":"reset"}
  {"type":"timescale","value":float}
"""
from __future__ import annotations

import json
import math
from dataclasses import dataclass, field

RACE_STATES = ("loading", "countdown", "running", "finished")


@dataclass
class Car:
    x: float
    y: float
    z: float
    speed: float
    progress: float


@dataclass
class GameState:
    frame: int
    t: float
    player: Car
    heading: float
    steer: float
    collided: bool
    wrong_way: bool
    rivals: list[Car] = field(default_factory=list)
    position: int = 1
    num_racers: int = 1
    lap: int = 0
    laps: int = 1
    race_state: str = "loading"


def _dumps(obj) -> str:
    # allow_nan=False raises ValueError on NaN/inf instead of emitting bad JSON
    return json.dumps(obj, allow_nan=False) + "\n"


def _reject_constant(name):
    raise ValueError(f"non-finite JSON constant {name}")


def _fin(v) -> float:
    if isinstance(v, bool) or not isinstance(v, (int, float)):
        raise ValueError(f"expected number, got {v!r}")
    f = float(v)
    if not math.isfinite(f):
        raise ValueError("non-finite number")
    return f


def _int(v) -> int:
    f = _fin(v)
    if f != int(f):
        raise ValueError(f"expected integer, got {v!r}")
    return int(f)


def _bool(v) -> bool:
    if not isinstance(v, bool):
        raise ValueError(f"expected bool, got {v!r}")
    return v


def _car_to_dict(c: Car) -> dict:
    return {"x": c.x, "y": c.y, "z": c.z, "speed": c.speed, "progress": c.progress}


def _car_from_dict(d) -> Car:
    return Car(
        x=_fin(d["x"]), y=_fin(d["y"]), z=_fin(d["z"]),
        speed=_fin(d["speed"]), progress=_fin(d["progress"]),
    )


def encode_state(s: GameState) -> str:
    return _dumps({
        "type": "state",
        "frame": s.frame,
        "t": s.t,
        "player": _car_to_dict(s.player),
        "heading": s.heading,
        "steer": s.steer,
        "collided": s.collided,
        "wrong_way": s.wrong_way,
        "rivals": [_car_to_dict(r) for r in s.rivals],
        "position": s.position,
        "num_racers": s.num_racers,
        "lap": s.lap,
        "laps": s.laps,
        "race_state": s.race_state,
    })


def parse_state(line: str) -> GameState:
    try:
        d = json.loads(line, parse_constant=_reject_constant)
        if not isinstance(d, dict) or d.get("type") != "state":
            raise ValueError("not a state message")
        rs = d["race_state"]
        if rs not in RACE_STATES:
            raise ValueError(f"bad race_state {rs!r}")
        return GameState(
            frame=_int(d["frame"]),
            t=_fin(d["t"]),
            player=_car_from_dict(d["player"]),
            heading=_fin(d["heading"]),
            steer=_fin(d["steer"]),
            collided=_bool(d["collided"]),
            wrong_way=_bool(d["wrong_way"]),
            rivals=[_car_from_dict(r) for r in d["rivals"]],
            position=_int(d["position"]),
            num_racers=_int(d["num_racers"]),
            lap=_int(d["lap"]),
            laps=_int(d["laps"]),
            race_state=rs,
        )
    except ValueError:
        raise
    except (KeyError, TypeError, OverflowError, AttributeError) as e:
        raise ValueError(f"malformed state: {e!r}") from e


def _clamp(v: float, lo: float, hi: float) -> float:
    f = _fin(v)
    return max(lo, min(hi, f))


def encode_action(steer: float, throttle: float, brake: float) -> str:
    return _dumps({
        "type": "action",
        "steer": _clamp(steer, -1.0, 1.0),
        "throttle": _clamp(throttle, 0.0, 1.0),
        "brake": _clamp(brake, 0.0, 1.0),
    })


def encode_reset() -> str:
    return _dumps({"type": "reset"})


def encode_timescale(v: float) -> str:
    return _dumps({"type": "timescale", "value": float(v)})
