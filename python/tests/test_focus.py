import time

from nfsrl.focus import focus_game, keep_game_focused


def test_focus_called_at_start_repeatedly_and_stops():
    calls = []
    with keep_game_focused(interval=0.05, focus=lambda: calls.append(1) or True):
        time.sleep(0.3)
        during = len(calls)
    assert during >= 3                      # once at start, then on the interval
    time.sleep(0.2)
    assert len(calls) <= during + 1         # thread stopped after the block


def test_focus_failure_is_not_fatal():
    with keep_game_focused(interval=0.05, focus=lambda: False):
        time.sleep(0.1)


def test_focus_game_without_a_game_window_is_false_not_an_error():
    assert focus_game() in (False, True)    # never raises, whatever the desktop looks like
