"""Behaviour cloning: pre-train a PPO policy to imitate a teacher (e.g. the scripted driver)
so RL starts from a car that already drives, which saves most of the early samples."""
from __future__ import annotations

import numpy as np
import torch

from .actions import to_agent_space


def _policy_mean(model, obs: torch.Tensor) -> torch.Tensor:
    return model.policy.get_distribution(obs).distribution.mean


def _tensors(model, obs, acts):
    obs = np.asarray(obs, dtype=np.float32)
    acts = np.asarray(acts, dtype=np.float32)
    if obs.ndim != 2 or acts.ndim != 2 or len(obs) != len(acts) or len(obs) == 0:
        raise ValueError(f"need matching non-empty (N,obs) and (N,act) arrays, got {obs.shape}, {acts.shape}")
    if not (np.all(np.isfinite(obs)) and np.all(np.isfinite(acts))):
        raise ValueError("demonstrations contain non-finite values")
    dev = model.policy.device
    return torch.as_tensor(obs, device=dev), torch.as_tensor(acts, device=dev)


def bc_loss(model, obs, acts) -> float:
    o, a = _tensors(model, obs, acts)
    with torch.no_grad():
        return float(torch.mean((_policy_mean(model, o) - a) ** 2))


def behaviour_clone(model, obs, acts, epochs: int, lr: float = 1e-3, batch_size: int = 256,
                    seed: int = 0) -> float:
    """Trains `model.policy` toward `acts` (agent space). Returns the last epoch's mean MSE."""
    o, a = _tensors(model, obs, acts)
    gen = torch.Generator().manual_seed(seed)
    opt = torch.optim.Adam(model.policy.parameters(), lr=lr)
    model.policy.set_training_mode(True)
    last = float("nan")
    for _ in range(max(epochs, 1)):
        perm = torch.randperm(len(o), generator=gen)
        total, n = 0.0, 0
        for i in range(0, len(o), batch_size):
            idx = perm[i:i + batch_size].to(o.device)
            loss = torch.mean((_policy_mean(model, o[idx]) - a[idx]) ** 2)
            opt.zero_grad()
            loss.backward()
            opt.step()
            total += loss.item() * len(idx)
            n += len(idx)
        last = total / n
    model.policy.set_training_mode(False)
    return last


def collect_demos(env, teacher, steps: int):
    """Runs `teacher(obs) -> game action` in the (unscaled) env. Returns (obs, agent-space actions)."""
    obs_list, act_list = [], []
    obs, _ = env.reset()
    for _ in range(steps):
        action = np.asarray(teacher(obs), dtype=np.float32)
        obs_list.append(np.array(obs, dtype=np.float32))
        act_list.append(to_agent_space(action))
        obs, _, terminated, truncated, _ = env.step(action)
        if terminated or truncated:
            obs, _ = env.reset()
    return np.stack(obs_list), np.stack(act_list)
