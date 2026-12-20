import numpy as np

from dummy_envs import DummyRaceEnv
from nfsrl.actions import ScaledActions, to_agent_space, to_env_space


def test_roundtrip_and_bounds():
    env_a = np.array([[-1, 0, 0], [0.5, 1, 0.25], [1, 0.5, 1]], dtype=np.float32)
    agent = to_agent_space(env_a)
    assert agent.min() >= -1 and agent.max() <= 1
    assert np.allclose(to_env_space(agent), env_a, atol=1e-6)


def test_agent_space_maps_to_valid_game_actions():
    out = to_env_space(np.array([-5.0, -1.0, 7.0]))  # out-of-range agent output is clipped
    assert list(out) == [-1.0, 0.0, 1.0]


def test_wrapper_gives_the_policy_a_symmetric_box_and_passes_game_actions():
    inner = DummyRaceEnv(scaled=False)
    env = ScaledActions(inner)
    assert np.all(env.action_space.low == -1) and np.all(env.action_space.high == 1)
    env.reset()
    env.step(np.array([0.5, -1.0, 1.0], dtype=np.float32))
    assert np.allclose(inner.actions[-1], [0.5, 0.0, 1.0])
