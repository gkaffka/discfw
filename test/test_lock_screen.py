import math
import re
import zlib

import pytest

pytestmark = pytest.mark.ui

HINT = "swipe up"
CLOCK = re.compile(r"^\d\d:\d\d")
DATE = re.compile(r"^[A-Z][a-z]+day, \d\d ")
DAWN = "Alpha Band/First Light/01 Dawn.flac"
SHOWN = {"lock.enabled": "1", "lock.unsynced": "show"}


def lock_shown(ui):
    return any(HINT in t for t in ui.texts("top"))


def screen_timers(dsys, dim, off):
    dsys.set("power.performance.off_s", str(off))
    dsys.set("power.performance.dim_s", str(dim))


def sleep_screen(stack, ui, dsys):
    mark = stack.watch.mark()
    screen_timers(dsys, 1, 2)
    stack.watch.wait("screen", lambda kv: kv["state"] == "dim", since=mark, timeout=8)
    assert ui.state()["screen"] == 1
    kv = stack.watch.wait("screen", lambda kv: kv["state"] == "off", since=mark, timeout=8)
    ui.wait(lambda s: s["screen"] == 0, what="screen off in the UI")
    screen_timers(dsys, 0, 0)
    return kv


def wake(ui):
    ui.wake()
    return ui.wait(lambda s: s["screen"] == 1, what="screen on")


def lock_now(stack, ui, dsys):
    mark = stack.watch.mark()
    dsys.cmd("action", "lock")
    stack.watch.wait("screen", lambda kv: kv["state"] == "off", since=mark)
    ui.wait(lambda s: s["screen"] == 0, what="screen off in the UI")
    assert wake(ui)["locked"] == 1


def lock_texts(ui, pattern):
    return [t for t in ui.texts("top") if pattern.match(t)]


def date_y(ui):
    [y] = [int(m[1]) for line in ui.dump("top") if (m := re.search(r" \d+,(\d+) .* text=[A-Z][a-z]+day, ", line))]
    return y


def inside_round_screen(y, s, corner=12):
    return all(math.hypot(s / 2 - corner, abs(e - 180) - corner) + corner <= 180 for e in (y, y + s))


@pytest.mark.stack(settings={"lock.enabled": "1"})
def test_screen_off_then_wake_shows_lock(stack, ui, dsys):
    assert sleep_screen(stack, ui, dsys)["locked"] == "1"
    assert ui.raw("idle", 500).error == "screen off"
    st = wake(ui)
    assert st["locked"] == 1
    assert lock_shown(ui)
    assert dsys.state()["locked"] == "1"


def framebuffer(ui, path):
    ui.cmd("shot", str(path))
    png = path.read_bytes()
    at = png.index(b"IDAT")
    raw = zlib.decompress(png[at + 4 : at + 4 + int.from_bytes(png[at - 4 : at], "big")])
    row = 1 + 360 * 3
    return b"".join(raw[y * row + 1 + 60 * 3 : y * row + 1 + 300 * 3] for y in range(60, 300))


@pytest.mark.stack(settings=SHOWN)
def test_dark_framebuffer_keeps_no_old_picture(stack, ui, dsys, tmp_path):
    assert any(framebuffer(ui, tmp_path / "on.png"))
    sleep_screen(stack, ui, dsys)
    assert not any(framebuffer(ui, tmp_path / "off.png"))
    wake(ui)
    assert any(framebuffer(ui, tmp_path / "awake.png"))


@pytest.mark.stack(settings={"lock.enabled": "1"})
def test_swipe_up_unlocks(stack, ui, dsys):
    sleep_screen(stack, ui, dsys)
    wake(ui)
    mark = stack.watch.mark()
    ui.swipe(180, 300, 180, 150, 200)
    assert ui.state()["locked"] == 0
    assert not lock_shown(ui)
    kv = stack.watch.wait("screen", lambda kv: kv["locked"] == "0", since=mark)
    assert kv["state"] == "on"
    assert dsys.state()["locked"] == "0"
    ui.tapt("Settings")
    assert ui.state()["nav"] == "home>settings"


@pytest.mark.stack(settings={"lock.enabled": "1"})
def test_short_swipe_keeps_lock(stack, ui, dsys):
    sleep_screen(stack, ui, dsys)
    wake(ui)
    ui.swipe(180, 300, 180, 270, 200)
    assert ui.state()["locked"] == 1
    assert lock_shown(ui)
    assert dsys.state()["locked"] == "1"


@pytest.mark.stack(settings={"lock.enabled": "1"})
def test_taps_while_locked_do_not_reach_the_screen(stack, ui, dsys):
    tile = ui.find("Settings")
    assert tile
    sleep_screen(stack, ui, dsys)
    wake(ui)
    assert ui.find("Settings") is None
    ui.tap(tile["x"], tile["y"])
    ui.swipe(180, 6, 180, 200)
    st = ui.state()
    assert (st["nav"], st["shade"], st["locked"]) == ("home", 0, 1)
    assert lock_shown(ui)


@pytest.mark.stack(settings={"lock.enabled": "1"})
def test_lock_closes_open_modal(stack, ui, dsys):
    ui.page("system")
    ui.tap_row("Reboot")
    assert ui.state()["modalk"] == "confirm"
    sleep_screen(stack, ui, dsys)
    wake(ui)
    st = ui.state()
    assert (st["modal"], st["locked"]) == (0, 1)
    assert stack.watch.since(0, "shutdown") == []


def test_no_lock_when_disabled(stack, ui, dsys):
    assert sleep_screen(stack, ui, dsys)["locked"] == "0"
    st = wake(ui)
    assert st["locked"] == 0
    assert not lock_shown(ui)
    ui.tapt("Settings")
    assert ui.state()["nav"] == "home>settings"


def test_lock_action_locks_even_when_disabled(stack, ui, dsys):
    mark = stack.watch.mark()
    dsys.cmd("action", "lock")
    kv = stack.watch.wait("screen", lambda kv: kv["state"] == "off", since=mark)
    assert kv["locked"] == "1"
    ui.wait(lambda s: s["screen"] == 0, what="screen off in the UI")
    st = wake(ui)
    assert st["locked"] == 1
    assert lock_shown(ui)


def test_touch_wakes_dimmed_screen(stack, ui, dsys):
    mark = stack.watch.mark()
    dsys.set("power.performance.dim_s", "1")
    stack.watch.wait("screen", lambda kv: kv["state"] == "dim", since=mark, timeout=8)
    dsys.set("power.performance.dim_s", "0")
    mark = stack.watch.mark()
    ui.tapt("Library")
    stack.watch.wait("screen", lambda kv: kv["state"] == "on", since=mark)
    assert dsys.state()["screen"] == "on"


@pytest.mark.stack(settings={**SHOWN, "lock.time": "0"})
def test_hidden_time_moves_date_up(stack, ui, dsys):
    lock_now(stack, ui, dsys)
    assert lock_texts(ui, CLOCK) == []
    assert date_y(ui) == 54
    dsys.set("lock.time", "1")
    ui.wait(lambda s: lock_texts(ui, CLOCK), what="clock shown")
    assert date_y(ui) > 130


@pytest.mark.stack(settings={**SHOWN, "lock.cover": "1"})
def test_cover_fills_space_of_hidden_rows(stack, ui, dsys, mpd):
    mpd.cmd(f'add "{DAWN}"')
    mpd.cmd("play 0")
    ui.wait(lambda s: s["cover"] == 1, what="cover loaded")
    lock_now(stack, ui, dsys)
    st = ui.wait(lambda s: s["lockcov"] > 0, what="cover on the lock screen")
    sizes = [(st["lockcovy"], st["lockcov"])]
    ui.shot("lock-all-rows")
    for key in ("lock.time", "lock.date", "lock.battery", "lock.song"):
        dsys.set(key, "0")
        st = ui.wait(lambda s: s["lockcov"] > sizes[-1][1], what=f"cover larger without {key}")
        sizes.append((st["lockcovy"], st["lockcov"]))
        ui.shot(f"lock-no-{key}")
    assert abs(sizes[0][0] - 166) <= 1 and abs(sizes[0][1] - 96) <= 1, sizes
    assert all(inside_round_screen(y, s) for y, s in sizes), sizes
