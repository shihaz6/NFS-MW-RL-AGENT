"""Keeps the game window in the foreground while a tool drives it.

NFSMW stops its main loop when its window loses focus (about 0 CPU, no frames),
so the plugin has nothing to publish and the agent cannot act. Windows tools that
drive the game call keep_game_focused() so the game keeps running.
"""
from __future__ import annotations

import sys
import threading
from contextlib import contextmanager
from typing import Callable

GAME_EXE = "speed.exe"


def _find_and_focus_windows() -> bool:  # pragma: no cover - needs a live Windows desktop
    import ctypes
    from ctypes import wintypes

    u, k = ctypes.windll.user32, ctypes.windll.kernel32
    found = []

    def image_of(pid: int) -> str:
        h = k.OpenProcess(0x1000, False, pid)  # PROCESS_QUERY_LIMITED_INFORMATION
        if not h:
            return ""
        try:
            buf = ctypes.create_unicode_buffer(520)
            n = wintypes.DWORD(520)
            return buf.value if k.QueryFullProcessImageNameW(h, 0, buf, ctypes.byref(n)) else ""
        finally:
            k.CloseHandle(h)

    @ctypes.WINFUNCTYPE(wintypes.BOOL, wintypes.HWND, wintypes.LPARAM)
    def visit(hwnd, _):
        if u.IsWindowVisible(hwnd) and u.GetWindow(hwnd, 4) == 0:  # visible, unowned
            pid = wintypes.DWORD()
            u.GetWindowThreadProcessId(hwnd, ctypes.byref(pid))
            if image_of(pid.value).lower().endswith(GAME_EXE) and u.GetWindowTextLengthW(hwnd) > 0:
                found.append(hwnd)
        return True

    u.EnumWindows(visit, 0)
    if not found:
        return False
    hwnd = found[0]
    if u.GetForegroundWindow() == hwnd:
        return True
    if u.IsIconic(hwnd):
        u.ShowWindow(hwnd, 9)  # SW_RESTORE
    u.keybd_event(0x12, 0, 0, 0)  # an Alt tap lets SetForegroundWindow succeed from a background process
    u.keybd_event(0x12, 0, 2, 0)
    u.SetForegroundWindow(hwnd)
    return u.GetForegroundWindow() == hwnd


def focus_game() -> bool:
    """Brings the game window to the foreground. False if not possible (no window, not Windows)."""
    if sys.platform != "win32":
        return False
    try:
        return _find_and_focus_windows()
    except Exception:  # noqa: BLE001 - focusing is best effort, never fatal
        return False


@contextmanager
def keep_game_focused(interval: float = 2.0, focus: Callable[[], bool] = focus_game):
    """While active, re-asserts game focus every `interval` seconds on a daemon thread."""
    stop = threading.Event()
    focus()

    def loop():
        while not stop.wait(interval):
            focus()

    t = threading.Thread(target=loop, name="focus-keeper", daemon=True)
    t.start()
    try:
        yield
    finally:
        stop.set()
        t.join(timeout=interval + 1.0)
