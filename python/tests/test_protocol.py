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


def _good_dict():
    return json.loads(encode_state(make_state([Car(1.0, 2.0, 3.0, 4.0, 0.5)])))


@pytest.mark.parametrize("tok", ["NaN", "Infinity", "-Infinity"])
def test_parse_rejects_non_finite(tok):
    line = encode_state(make_state([])).replace('"t": 1.5', '"t": ' + tok)
    assert tok in line
    with pytest.raises(ValueError):
        parse_state(line)
    line = encode_state(make_state([])).replace('"frame": 42', '"frame": ' + tok)
    with pytest.raises(ValueError):
        parse_state(line)


def test_parse_rejects_non_finite_in_rival():
    line = encode_state(make_state([Car(1.0, 2.0, 3.0, 4.0, 0.5)]))
    line = line.replace('"speed": 4.0', '"speed": NaN')
    with pytest.raises(ValueError):
        parse_state(line)


@pytest.mark.parametrize("bad", ["false", 5, 1, None])
@pytest.mark.parametrize("key", ["collided", "wrong_way"])
def test_parse_rejects_non_bool(key, bad):
    d = _good_dict()
    d[key] = bad
    with pytest.raises(ValueError):
        parse_state(json.dumps(d))


@pytest.mark.parametrize("bad", [float("nan"), float("inf"), float("-inf")])
def test_encode_action_rejects_non_finite(bad):
    for args in [(bad, 0.5, 0.5), (0.0, bad, 0.5), (0.0, 0.5, bad)]:
        with pytest.raises(ValueError):
            encode_action(*args)


@pytest.mark.parametrize("bad", [float("nan"), float("inf")])
def test_encode_non_finite_raises(bad):
    with pytest.raises(ValueError):
        encode_timescale(bad)
    s = make_state([])
    s.t = bad
    with pytest.raises(ValueError):
        encode_state(s)
    s = make_state([Car(bad, 0.0, 0.0, 0.0, 0.0)])
    with pytest.raises(ValueError):
        encode_state(s)
