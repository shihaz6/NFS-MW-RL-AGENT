import json

import pytest

from nfsrl.protocol import (
    Car,
    GameState,
    encode_action,
    encode_reset,
    encode_timescale,
    encode_state,
    parse_state,
)


def make_state(rivals):
    return GameState(
        frame=42,
        t=1.5,
        player=Car(x=1.0, y=2.0, z=3.0, speed=55.5, progress=0.25),
        heading=0.5,
        steer=-0.25,
        collided=True,
        wrong_way=False,
        rivals=rivals,
        position=2,
        num_racers=3,
        lap=1,
        laps=2,
        race_state="running",
    )


def test_roundtrip_state():
    rivals = [
        Car(x=10.0, y=11.0, z=12.0, speed=60.0, progress=0.3),
        Car(x=-1.5, y=0.0, z=9.25, speed=40.0, progress=0.1),
    ]
    s = make_state(rivals)
    line = encode_state(s)
    assert line.endswith("\n")
    assert parse_state(line) == s


def test_action_clamps():
    line = encode_action(2, -1, 5)
    assert line.endswith("\n")
    d = json.loads(line)
    assert d["steer"] == 1
    assert d["throttle"] == 0
    assert d["brake"] == 1
    assert json.loads(encode_action(-9, 0.5, 0.25))["steer"] == -1


def test_other_commands():
    assert json.loads(encode_reset()) == {"type": "reset"}
    assert encode_reset().endswith("\n")
    assert json.loads(encode_timescale(2.5)) == {"type": "timescale", "value": 2.5}
    assert encode_timescale(2.5).endswith("\n")


def test_parse_rejects_garbage():
    for bad in ["not json", "{}", '{"type":"state"}', "[1,2]", ""]:
        with pytest.raises(ValueError):
            parse_state(bad)


def test_zero_rivals():
    s = parse_state(encode_state(make_state([])))
    assert s.rivals == []
