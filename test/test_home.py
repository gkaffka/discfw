import math
import pathlib
import re

import pytest

from harness.ui import PLAY
from harness.util import until

pytestmark = pytest.mark.ui

TILES = {"Playing": "nowplaying", "Folders": "folders", "Playlists": "playlists", "Library": "library",
         "Queue": "queue", "Settings": "settings"}


def shade_open(ui):
    ui.swipe(180, 6, 180, 200)
    assert ui.state()["shade"] == 1


def shade_buttons(ui):
    return [t for t in ui.targets() if t.kind == "button"]


def test_home_shows_six_tiles(ui):
    assert ui.state()["nav"] == "home"
    assert sorted(t.text for t in ui.targets()) == sorted(TILES)


@pytest.mark.parametrize("layout", ["grid", "ring", "dial", "pills", "wheel"])
def test_home_layout_geometry_and_navigation(make_stack, layout):
    ui = make_stack(settings={"ui.home_layout": layout}).ui
    targets = [t for t in ui.targets() if t.text in TILES]
    assert sorted(t.text for t in targets) == sorted(TILES)
    if layout in ("ring", "dial"):
        assert all(t.w == t.h for t in targets)
    else:
        assert all(t.w > t.h for t in targets)

    # Every tile stays inside the 360x360 circular display, clears the top status bar, and never overlaps.
    for t in targets:
        assert t.y - t.h / 2 >= 32, f"{layout}: {t.text} overlaps status bar (top={t.y - t.h / 2})"
        if layout in ("ring", "dial"):
            assert math.hypot(t.x - 180, t.y - 180) + t.w / 2 <= 180, f"{layout}: {t.text} clips bezel"
        elif layout == "pills":
            # Stadium capsule: straight segment of half-width (w - h) / 2, semicircular endcaps of radius h / 2.
            r = t.h / 2
            seg = (t.w - t.h) / 2
            for ex in (t.x - seg, t.x + seg):
                assert math.hypot(ex - 180, t.y - 180) + r <= 180, f"{layout}: {t.text} endcap clips bezel"
        else:
            for cx in (t.x - t.w / 2, t.x + t.w / 2):
                for cy in (t.y - t.h / 2, t.y + t.h / 2):
                    assert math.hypot(cx - 180, cy - 180) <= 180, f"{layout}: {t.text} corner clips bezel"

    for i, a in enumerate(targets):
        for b in targets[i + 1:]:
            # Axis-aligned bounding boxes must not overlap (prevents any cross-tile hit-test bleed).
            assert abs(a.x - b.x) >= (a.w + b.w) / 2 or abs(a.y - b.y) >= (a.h + b.h) / 2, \
                f"{layout}: {a.text} & {b.text} bounding boxes overlap"
            if layout in ("ring", "dial"):
                d = math.hypot(a.x - b.x, a.y - b.y)
                assert d >= (a.w + b.w) / 2 + 12, f"{layout}: {a.text} & {b.text} too close ({d:.1f})"

    ui.shot(f"home-{layout}")
    for tile, screen in TILES.items():
        ui.tapt(tile)
        assert ui.state()["nav"] == "home>" + screen
        ui.back()
        assert ui.state()["nav"] == "home"


def test_home_wheel_polar_hit_testing_and_shade(make_stack):
    ui = make_stack(settings={"ui.home_layout": "wheel"}).ui

    def pt(deg, r):
        rad = math.radians(deg)
        return round(180 + r * math.cos(rad)), round(188 + r * math.sin(rad))

    # Taps outside the 78x58 interior buttons (outer rims, inner necks, and outer wedge corners) navigate cleanly.
    wedge_taps = [
        ("nowplaying", pt(240, 144)),  # Playing outer rim
        ("nowplaying", pt(240, 44)),   # Playing inner neck
        ("nowplaying", pt(218, 140)),  # Playing lower-left outer corner (adjacent to Playlists)
        ("folders", pt(322, 140)),     # Folders lower-right outer corner (adjacent to Library)
        ("library", pt(338, 140)),     # Library upper-right outer corner (wraps across 0 deg)
        ("library", pt(18, 140)),      # Library lower-right outer corner (positive side of 0 deg)
        ("queue", pt(60, 144)),        # Queue outer rim
        ("settings", pt(120, 44)),     # Settings inner neck
        ("playlists", pt(180, 144)),   # Playlists outer rim
    ]
    for screen, (x, y) in wedge_taps:
        ui.tap(x, y)
        assert ui.state()["nav"] == "home>" + screen, f"tap ({x},{y}) expected {screen}"
        ui.back()
        assert ui.state()["nav"] == "home"

    # Center hub, 4-degree divider gap, and outside the wheel ignore taps.
    for x, y in [(180, 188), (180, 90), (180, 350)]:
        ui.tap(x, y)
        assert ui.state()["nav"] == "home", f"dead zone tap ({x},{y}) unexpectedly navigated"

    # Dragging from one wedge to another (from either outer rim or interior button) cancels navigation.
    x0, y0 = pt(240, 140)
    x1, y1 = pt(300, 140)
    ui.swipe(x0, y0, x1, y1, 150)
    assert ui.state()["nav"] == "home"
    ui.swipe(130, 101, 230, 101, 150)
    assert ui.state()["nav"] == "home"
    ui.swipe(130, 101, 180, 188, 150)
    assert ui.state()["nav"] == "home"

    # Dragging between the interior button and outer rim of the same wedge still navigates.
    ui.swipe(130, 101, x0, y0, 150)
    assert ui.state()["nav"] == "home>nowplaying"
    ui.back()
    assert ui.state()["nav"] == "home"

    # Shade swipe-down works cleanly on Wheel layout.
    shade_open(ui)
    ui.back()
    assert ui.state()["shade"] == 0


def test_home_ring_circular_hit_testing_and_shade(make_stack):
    ui = make_stack(settings={"ui.home_layout": "ring"}).ui

    # Points along the upper edge of Playing's visible circle must hit Playing (never Folders/Library).
    assert ui.at(161, 144)["text"] == "Playing"
    assert ui.at(199, 144)["text"] == "Playing"
    assert ui.at(113, 134)["text"] == "Folders"
    assert ui.at(247, 134)["text"] == "Library"

    ui.tap(161, 144)
    assert ui.state()["nav"] == "home>nowplaying"
    ui.back()
    assert ui.state()["nav"] == "home"

    # Shade swipe-down works cleanly on Ring layout.
    shade_open(ui)
    ui.back()
    assert ui.state()["shade"] == 0


def test_home_layout_switches_live_persists_and_resets(stack, ui, dsys):
    assert dsys.get("ui.home_layout") == "grid"
    grid_playing = ui.find("Playing")
    assert grid_playing["w"] > grid_playing["h"]

    ui.tapt("Settings")
    ui.tap_row("Display")
    ui.tap_row("Home layout")
    ui.shot("home-layout-picker")
    mark = stack.watch.mark()
    ui.tapt("Ring")
    stack.watch.wait("set", lambda kv: kv["key"] == "ui.home_layout", since=mark)
    assert dsys.get("ui.home_layout") == "ring"
    ui.home()
    ui.wait(lambda _: (p := ui.find("Playing")) and p["w"] == p["h"] and abs(p["x"] - 180) <= 2,
            what="Ring layout applied live")

    # Verify live rebuild through Dial, Pills, and Wheel, and ensure Wheel polar tap works after live switch.
    dsys.set("ui.home_layout", "dial")
    ui.wait(lambda _: (p := ui.find("Playing")) and p["w"] == p["h"] and p["x"] < 150,
            what="Dial layout applied live")
    dsys.set("ui.home_layout", "pills")
    ui.wait(lambda _: (p := ui.find("Playing")) and p["w"] >= 160 and abs(p["x"] - 180) <= 2,
            what="Pills layout applied live")
    dsys.set("ui.home_layout", "wheel")
    ui.wait(lambda _: (p := ui.find("Playing")) and p["w"] == 78 and p["h"] == 58,
            what="Wheel layout applied live")
    ui.tap(108, 63)
    assert ui.state()["nav"] == "home>nowplaying"
    ui.back()
    assert ui.state()["nav"] == "home"

    # Wait for discsys debounced settings save, then verify persistence across discui restart
    cfg = pathlib.Path(stack.path("data", "settings"))
    until(lambda: cfg.exists() and "ui.home_layout=wheel" in cfg.read_text(), "settings saved to disk")
    stack.restart_discui()
    ui = stack.ui
    wheel_playing = ui.find("Playing")
    assert wheel_playing["w"] == 78 and wheel_playing["h"] == 58

    # Ensure restarted discui is registered with discsys before resetting live
    stack.ui_barrier()
    dsys.reset("ui.home_layout")
    ui.wait(lambda _: (p := ui.find("Playing")) and p["w"] == 120 and p["h"] == 74,
            what="Grid layout restored on reset")
    # Outer-rim point that belongs to Wheel's Playing wedge must not trigger navigation on Grid.
    ui.tap(108, 63)
    assert ui.state()["nav"] == "home"


@pytest.mark.parametrize("layout", ["ring", "dial", "pills", "wheel"])
@pytest.mark.parametrize("font", ["small", "medium", "large"])
def test_home_layout_labels_fit_in_all_fonts(make_stack, layout, font):
    ui = make_stack(settings={"ui.font": font, "ui.home_layout": layout}).ui
    targets = {t.text: t for t in ui.targets() if t.text in TILES}
    assert set(targets) == set(TILES)

    wheel_sectors = {
        "Playing": (212, 268),
        "Folders": (272, 328),
        "Library": (332, 28),
        "Queue": (32, 88),
        "Settings": (92, 148),
        "Playlists": (152, 208),
    }

    # Parse every text label rectangle from dump() and verify all 4 corners lie inside its tile geometry.
    pat = re.compile(r"label\s+(\d+),(\d+)\s+(\d+)x(\d+)\s+text=(.+)$")
    checked = set()
    for line in ui.dump():
        m = pat.search(line)
        if not m:
            continue
        x, y, w, h, text = int(m.group(1)), int(m.group(2)), int(m.group(3)), int(m.group(4)), m.group(5)
        if text not in targets:
            continue
        t = targets[text]
        for cx in (x, x + w):
            for cy in (y, y + h):
                if layout in ("ring", "dial"):
                    r = t.w / 2
                    assert math.hypot(cx - t.x, cy - t.y) <= r, \
                        f"{layout}/{font}: label {text!r} corner ({cx},{cy}) overflows circle ({t.x},{t.y},r={r})"
                elif layout == "pills":
                    r = t.h / 2
                    seg = (t.w - t.h) / 2
                    dx = max(0.0, abs(cx - t.x) - seg)
                    assert math.hypot(dx, cy - t.y) <= r, \
                        f"{layout}/{font}: label {text!r} corner ({cx},{cy}) overflows pill ({t.x},{t.y},{t.w}x{t.h})"
                else:
                    assert t.x - t.w / 2 <= cx <= t.x + t.w / 2 and t.y - t.h / 2 <= cy <= t.y + t.h / 2, \
                        f"{layout}/{font}: label {text!r} corner ({cx},{cy}) clips button ({t.x},{t.y},{t.w}x{t.h})"
                    r = math.hypot(cx - 180, cy - 188)
                    deg = math.degrees(math.atan2(cy - 188, cx - 180)) % 360
                    a0, a1 = wheel_sectors[text]
                    in_ang = (a0 <= deg <= a1) if a0 < a1 else (deg >= a0 or deg <= a1)
                    assert 38 <= r <= 148 and in_ang, \
                        f"{layout}/{font}: label {text!r} corner ({cx},{cy}) overflows wedge (r={r:.1f}, deg={deg:.1f})"
        checked.add(text)
    assert checked == set(TILES)
    if font == "large":
        ui.shot(f"home-{layout}-large")


@pytest.mark.parametrize("tile", TILES)
def test_tile_opens_screen_and_back_returns(ui, tile):
    ui.tapt(tile)
    assert ui.state()["nav"] == "home>" + TILES[tile]
    ui.back()
    assert ui.state()["nav"] == "home"


def test_back_swipe_from_left_edge(ui):
    ui.tapt("Library")
    ui.swipe(4, 180, 140, 182, 220)
    assert ui.state()["nav"] == "home"


def test_home_command_pops_everything(ui):
    ui.tapt("Settings")
    ui.tapt("Display")
    assert ui.state()["nav"] == "home>settings>settings_page"
    ui.home()
    st = ui.state()
    assert (st["nav"], st["modal"], st["shade"]) == ("home", 0, 0)


@pytest.mark.parametrize("name", ["home", "folders", "nowplaying", "queue", "playlists", "library", "settings",
                                  "wifi", "bluetooth", "eq"])
def test_goto_every_named_screen(ui, name):
    ui.goto(name)
    assert ui.state()["nav"].split(">")[-1] == name


def test_goto_unknown_screen_is_an_error(ui):
    assert ui.raw("goto", "nowhere").error == "unknown screen"


def test_shade_opens_and_closes(ui):
    shade_open(ui)
    ui.swipe(180, 300, 180, 100)
    assert ui.state()["shade"] == 0
    shade_open(ui)
    ui.back()
    assert ui.state()["shade"] == 0


def test_shade_transport_controls_drive_mpd(stack, ui, mpd):
    mpd.cmd('add "Alpha Band/First Light"')
    shade_open(ui)
    prev, play, nxt = shade_buttons(ui)[:3]
    ui.tap(play.x, play.y)
    mpd.wait(lambda s: s["state"] == "play", what="playing")
    first = mpd.current()["file"]
    ui.tap(nxt.x, nxt.y)
    mpd.wait(lambda s: s.get("song") == "1", what="next song")
    assert mpd.current()["file"] != first
    ui.tap(prev.x, prev.y)
    mpd.wait(lambda s: s.get("song") == "0", what="previous song")
    ui.tap(play.x, play.y)
    mpd.wait(lambda s: s["state"] == "pause", what="paused")
    assert ui.wait(lambda s: s["state"] != PLAY)["shade"] == 1


def test_shade_song_card_opens_now_playing(ui, mpd):
    mpd.cmd('add "Alpha Band/First Light/01 Dawn.flac"')
    mpd.cmd("play 0")
    ui.wait(lambda s: s["title"] == "Dawn", what="song in UI")
    shade_open(ui)
    ui.tapt("Dawn")
    st = ui.state()
    assert (st["shade"], st["nav"]) == (0, "home>nowplaying")


@pytest.mark.parametrize("key, idx", [("wifi.enabled", 3), ("bt.enabled", 4)])
def test_shade_radio_toggles_flip_setting(stack, ui, dsys, key, idx):
    before = dsys.get(key)
    shade_open(ui)
    b = shade_buttons(ui)[idx]
    mark = stack.watch.mark()
    ui.tap(b.x, b.y)
    stack.watch.wait("set", lambda kv: kv["key"] == key, since=mark)
    assert dsys.get(key) != before


@pytest.mark.parametrize("idx, screen", [(3, "wifi"), (4, "bluetooth")])
def test_shade_radio_long_press_opens_screen(ui, idx, screen):
    shade_open(ui)
    b = shade_buttons(ui)[idx]
    ui.hold(b.x, b.y, 700)
    st = ui.state()
    assert (st["shade"], st["nav"]) == (0, "home>" + screen)


@pytest.mark.parametrize("idx, nav", [(-2, "home"), (-1, "home>settings")])
def test_shade_home_and_settings_buttons(ui, idx, nav):
    ui.tapt("Library")
    shade_open(ui)
    b = shade_buttons(ui)[idx]
    ui.tap(b.x, b.y)
    assert ui.state()["nav"] == nav


def test_shade_volume_slider_sets_volume(stack, ui, dsys):
    shade_open(ui)
    vol = [t for t in ui.targets() if t.kind == "slider"][0]
    mark = stack.watch.mark()
    ui.tap(vol.x - vol.w // 2 + vol.w // 5, vol.y)
    stack.watch.wait("vol", since=mark)
    v = int(dsys.state()["vol"])
    assert 10 <= v <= 30
