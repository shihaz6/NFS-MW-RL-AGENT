import numpy as np
from stable_baselines3 import PPO

from dummy_envs import DummyRaceEnv
from nfsrl.bc import bc_loss, behaviour_clone, collect_demos


def make_model():
    return PPO("MlpPolicy", DummyRaceEnv(), device="cpu", n_steps=64, batch_size=64, seed=0,
               policy_kwargs=dict(net_arch=[32, 32]))


def test_bc_reduces_loss():
    model = make_model()
    rng = np.random.default_rng(0)
    obs = rng.normal(size=(512, 20)).astype(np.float32)
    acts = np.tanh(obs[:, :3]).astype(np.float32)  # a learnable function of the observation
    before = bc_loss(model, obs, acts)
    final = behaviour_clone(model, obs, acts, epochs=60)
    after = bc_loss(model, obs, acts)
    assert after < 0.5 * before
    assert abs(final - after) < 0.1  # the returned loss is the last-epoch training loss


def test_bc_rejects_bad_demos():
    import pytest
    model = make_model()
    with pytest.raises(ValueError):
        behaviour_clone(model, np.zeros((0, 20), np.float32), np.zeros((0, 3), np.float32), epochs=1)
    with pytest.raises(ValueError):
        behaviour_clone(model, np.zeros((4, 20), np.float32), np.zeros((5, 3), np.float32), epochs=1)


def test_collect_demos_records_obs_and_agent_space_actions():
    env = DummyRaceEnv(length=4, scaled=False)
    obs, acts = collect_demos(env, lambda o: np.array([0.5, 1.0, 0.0], dtype=np.float32), steps=10)
    assert obs.shape == (10, 20) and acts.shape == (10, 3)
    assert np.allclose(acts[0], [0.5, 1.0, -1.0])  # throttle 1 -> +1, brake 0 -> -1 in agent space
    assert np.all(np.isfinite(obs))
