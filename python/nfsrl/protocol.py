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


def _car_to_dict(c: Car) -> dict:
    return {"x": c.x, "y": c.y, "z": c.z, "speed": c.speed, "progress": c.progress}


def _car_from_dict(d) -> Car:
    return Car(
        x=float(d["x"]), y=float(d["y"]), z=float(d["z"]),
        speed=float(d["speed"]), progress=float(d["progress"]),
    )


def encode_state(s: GameState) -> str:
    return json.dumps({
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
    }) + "\n"


def parse_state(line: str) -> GameState:
    try:
        d = json.loads(line)
        if not isinstance(d, dict) or d.get("type") != "state":
            raise ValueError("not a state message")
        rs = d["race_state"]
        if rs not in RACE_STATES:
            raise ValueError(f"bad race_state {rs!r}")
        return GameState(
            frame=int(d["frame"]),
            t=float(d["t"]),
            player=_car_from_dict(d["player"]),
            heading=float(d["heading"]),
            steer=float(d["steer"]),
            collided=bool(d["collided"]),
            wrong_way=bool(d["wrong_way"]),
            rivals=[_car_from_dict(r) for r in d["rivals"]],
            position=int(d["position"]),
            num_racers=int(d["num_racers"]),
            lap=int(d["lap"]),
            laps=int(d["laps"]),
            race_state=rs,
        )
    except ValueError:
        raise
    except (KeyError, TypeError) as e:
        raise ValueError(f"malformed state: {e!r}") from e


def _clamp(v: float, lo: float, hi: float) -> float:
    return max(lo, min(hi, float(v)))


def encode_action(steer: float, throttle: float, brake: float) -> str:
    return json.dumps({
        "type": "action",
        "steer": _clamp(steer, -1.0, 1.0),
        "throttle": _clamp(throttle, 0.0, 1.0),
        "brake": _clamp(brake, 0.0, 1.0),
    }) + "\n"


def encode_reset() -> str:
    return json.dumps({"type": "reset"}) + "\n"


def encode_timescale(v: float) -> str:
    return json.dumps({"type": "timescale", "value": float(v)}) + "\n"
