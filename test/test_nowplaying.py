import re

import pytest

from harness.ui import PAUSE, PLAY, STOP

pytestmark = pytest.mark.ui


DAWN = "Alpha Band/First Light/01 Dawn.flac"
LONG = "Long/Long Song.flac"
MENU = ["Play order", "Queue", "Add to playlist…", "Go to folder", "Lyrics", "Song info", "Cover style", "Sleep timer"]
ORDERS = {"Sequential": ("1", "0", "0"), "Shuffle": ("1", "1", "0"), "Sequential, no loop": ("0", "0", "0"),
          "Repeat one": ("1", "0", "1"), "Single track": ("0", "0", "1")}


def now_playing(ui, mpd, *uris, play=True):
    for u in uris:
        mpd.cmd(f'add "{u}"')
    if play:
        mpd.cmd("play 0")
    ui.goto("nowplaying")
    if play:
        title = mpd.current()["Title"]
        return ui.wait(lambda s: s["title"] == title and s["state"] == PLAY, what="song in UI")
    return ui.state()


def buttons(ui):
    return sorted((t for t in ui.targets() if t.kind == "button"), key=lambda t: (t.y > 250, t.x > 180, t.y, t.x))


def transport(ui):
    return sorted((b for b in buttons(ui) if b.y > 250), key=lambda t: t.x)


def fav_button(ui):
    return buttons(ui)[2]


def tap(ui, t):
    ui.tap(t.x, t.y)


def cover(ui):
    return next(t for t in ui.targets() if t.kind == "obj" and abs(t.x - 180) < 10 and t.w > 80)


def open_menu(ui):
    tap(ui, buttons(ui)[1])
    st = ui.state()
    assert (st["modalk"], st["modalt"]) == ("menu", "Now playing")
    return ui.rows().texts()


def menu(ui, item):
    open_menu(ui)
    ui.tap_row(item)
    return ui.state()


def flags(st):
    return st["repeat"], st["random"], st["single"]


def active(ui):
    return [r.text for r in ui.rows().items if r.active]


def lyric_line(ui, text):
    for line in ui.dump("top"):
        m = re.search(r"label (-?\d+),(-?\d+) (\d+)x(\d+).* text=(.*)$", line)
        if m and m.group(5) == text:
            x, y, w, h = map(int, m.groups()[:4])
            return x + w // 2, y + h // 2
    raise AssertionError(f"no lyric line {text!r}")


def test_buttons_layout(ui, mpd):
    now_playing(ui, mpd, LONG)
    queue, menu_btn, fav_btn = buttons(ui)[:3]
    assert queue.x < 100 < 260 < menu_btn.x
    assert fav_btn.x > 260 and fav_btn.y > menu_btn.y
    assert fav_btn.text == "♡"
    prev, play, nxt = transport(ui)
    assert prev.x < play.x < nxt.x
    assert play.w > prev.w == nxt.w
    assert all(280 < b.y < 340 for b in (prev, play, nxt))


def test_favorite_button_toggles_current_song(ui, mpd):
    st = now_playing(ui, mpd, LONG)
    assert (st["fav"], st["favn"]) == (0, 0)
    tap(ui, fav_button(ui))
    st = ui.wait_toast(st["toastn"])
    assert st["toast"] == "Added to favorites"
    assert (st["fav"], st["favn"]) == (1, 1)
    assert fav_button(ui).text == "♥"
    tap(ui, fav_button(ui))
    st = ui.wait_toast(st["toastn"])
    assert st["toast"] == "Removed from favorites"
    assert (st["fav"], st["favn"]) == (0, 0)
    assert fav_button(ui).text == "♡"


def test_transport_buttons_drive_mpd(ui, mpd):
    now_playing(ui, mpd, LONG, LONG, LONG, play=False)
    prev, play, nxt = transport(ui)
    tap(ui, play)
    mpd.wait(lambda s: s["state"] == "play" and s["song"] == "0", what="playing song 0")
    tap(ui, nxt)
    mpd.wait(lambda s: s["song"] == "1", what="next song")
    tap(ui, nxt)
    mpd.wait(lambda s: s["song"] == "2", what="next song")
    tap(ui, prev)
    mpd.wait(lambda s: s["song"] == "1", what="previous song")
    tap(ui, play)
    mpd.wait(lambda s: s["state"] == "pause", what="paused")
    assert ui.wait(lambda s: s["state"] == PAUSE)["pos"] == 1
    tap(ui, play)
    mpd.wait(lambda s: s["state"] == "play" and s["song"] == "1", what="resumed")


def test_queue_button_opens_queue(ui, mpd):
    now_playing(ui, mpd, LONG)
    tap(ui, buttons(ui)[0])
    assert ui.state()["nav"] == "home>nowplaying>queue"
    assert [r.text for r in ui.rows().items if not r.header] == ["Long Song"]


def test_menu_items(ui, mpd):
    now_playing(ui, mpd, LONG)
    assert open_menu(ui) == MENU
    ui.back()
    assert ui.state()["modal"] == 0


def test_play_order_pick_sets_mpd_flags(ui, mpd):
    now_playing(ui, mpd, LONG)
    current = "Sequential, no loop"
    assert flags(mpd.status()) == ORDERS[current]
    for label in ["Shuffle", "Repeat one", "Single track", "Sequential", "Sequential, no loop"]:
        st = menu(ui, "Play order")
        assert (st["modalk"], st["modalt"]) == ("pick", "Play order")
        assert ui.rows().texts() == list(ORDERS)
        assert active(ui) == [current]
        ui.tap_row(label)
        mpd.wait(lambda s: flags(s) == ORDERS[label], what=f"order {label}")
        assert ui.state()["modal"] == 0
        current = label


def test_menu_queue_opens_queue(ui, mpd):
    now_playing(ui, mpd, LONG)
    menu(ui, "Queue")
    assert ui.state()["nav"] == "home>nowplaying>queue"


def test_menu_add_to_playlist(ui, mpd):
    now_playing(ui, mpd, LONG)
    st = menu(ui, "Add to playlist…")
    assert (st["modalk"], st["modalt"]) == ("menu", "Add to playlist")
    ui.row(0)
    assert ui.state()["modalk"] == "text"
    ui.type("Faves")
    assert ui.wait_toast(st["toastn"])["toast"] == 'Added 1 to "Faves"'
    assert mpd.playlist("Faves") == [LONG]
    st = menu(ui, "Add to playlist…")
    ui.tap_row("Faves")
    assert ui.wait_toast(st["toastn"])["toast"] == 'Added 1 to "Faves"'
    assert mpd.playlist("Faves") == [LONG, LONG]


def test_menu_go_to_folder(stack, ui, mpd):
    now_playing(ui, mpd, LONG)
    menu(ui, "Go to folder")
    st = ui.state()
    assert (st["nav"], st["view"]) == ("home>folders", f"{stack.music}/Long")
    assert active(ui) == ["Long Song.flac"]


def test_menu_lyrics_opens_synced_lyrics(ui, mpd):
    now_playing(ui, mpd, DAWN)
    ui.wait(lambda s: s["lyrics"] == 3, what="lyrics found")
    st = menu(ui, "Lyrics")
    assert (st["modalk"], st["cvpage"], st["synced"], st["lyrsrc"]) == ("custom", 1, 1, "LRC file")
    assert st["lyrline"] >= 0
    lines = ui.cmd("lyrics").lines
    assert [tuple(l.split("\t")) for l in lines[1:]] == [("0", "First light on the hill"), ("1000", "Second line of dawn"),
                                                         ("2000", "Third line, the end")]
    ui.back()
    st = ui.state()
    assert (st["modal"], st["cvpage"]) == (0, -1)


def test_lyrics_follow_playback(ui, mpd):
    now_playing(ui, mpd, DAWN)
    ui.wait(lambda s: s["lyrics"] == 3, what="lyrics found")
    menu(ui, "Lyrics")
    assert ui.wait(lambda s: s["lyrline"] >= 1, what="next lyric line")["elapsed"] >= 800
    mpd.cmd("pause 1")
    for sec, line in [(2.5, 2), (1.2, 1), (0, 0)]:
        mpd.cmd(f"seek 0 {sec}")
        ui.wait(lambda s: s["lyrline"] == line, what=f"lyric line {line}")


def test_hold_lyric_line_seeks(ui, mpd):
    now_playing(ui, mpd, DAWN)
    ui.wait(lambda s: s["lyrics"] == 3, what="lyrics found")
    mpd.cmd("pause 1")
    ui.wait(lambda s: s["state"] == PAUSE, what="paused")
    menu(ui, "Lyrics")
    ui.hold(*lyric_line(ui, "Third line, the end"))
    st = mpd.wait(lambda s: float(s["elapsed"]) >= 1.9, what="seek to the third line")
    assert st["state"] == "pause"
    assert abs(float(st["elapsed"]) - 2.0) < 0.05
    assert ui.state()["lyrline"] == 2


def test_empty_queue_shows_nothing_playing(ui):
    ui.goto("nowplaying")
    st = ui.state()
    assert (st["title"], st["qlen"]) == ("", 0)
    assert "Nothing playing" in ui.texts()
    menu(ui, "Add to playlist…")
    assert ui.wait_toast(st["toastn"])["toast"] == "Song not in library yet"
    assert ui.state()["modal"] == 0
    n = ui.state()["toastn"]
    tap(ui, fav_button(ui))
    assert ui.wait_toast(n)["toast"] == "Nothing playing"
    assert ui.state()["favn"] == 0


def test_menu_lyrics_without_lyrics_toasts(ui, mpd):
    now_playing(ui, mpd, LONG)
    n = ui.wait(lambda s: s["lyrics"] == -1, what="lyrics lookup done")["toastn"]
    menu(ui, "Lyrics")
    assert ui.wait_toast(n)["toast"] == "No lyrics for this song"
    assert ui.state()["modal"] == 0


def png_rgb_rows(path):
    import struct
    import zlib
    with open(path, "rb") as f:
        data = f.read()
    pos, idat = 8, bytearray()
    while pos < len(data):
        length = struct.unpack(">I", data[pos:pos + 4])[0]
        kind = data[pos + 4:pos + 8]
        if kind == b"IDAT":
            idat += data[pos + 8:pos + 8 + length]
        pos += 12 + length
    raw = zlib.decompress(idat)
    stride = 1 + 360 * 3
    return [raw[y * stride + 1:(y + 1) * stride] for y in range(360)]


def test_swipe_up_opens_lyrics_and_highlights_in_accent(ui, mpd, dsys):
    now_playing(ui, mpd, DAWN)
    ui.wait(lambda s: s["cover"] == 1 and s["lyrics"] == 3, what="cover and lyrics")
    mpd.cmd("pause 1")
    mpd.cmd("seek 0 1.2")
    ui.wait(lambda s: s["state"] == PAUSE and s["elapsed"] >= 1000, what="Dawn paused at line 1")
    # Ensure cover_page starts at 0 so the cover-swipe assertion cannot pass via fallback to cover_click().
    tap(ui, cover(ui))
    assert ui.state()["cvpage"] == 0
    ui.back()
    assert ui.state()["modal"] == 0

    # Swipe up starting on the cover opens lyrics directly (not the cover page).
    ui.swipe(180, 210, 180, 110)
    st = ui.state()
    assert (st["modalk"], st["cvpage"], st["synced"]) == ("custom", 1, 1)
    assert st["lyrline"] >= 0
    shot = ui.shot("lyrics-accent")
    ui.back()
    assert ui.state()["modal"] == 0

    # Swipe up from lower area also opens lyrics directly.
    ui.swipe(180, 270, 180, 130)
    assert ui.state()["cvpage"] == 1
    ui.back()
    assert ui.state()["modal"] == 0

    # Also works when Cover style is None (wait for async setting update to hide cover box).
    dsys.set("ui.cover_mode", "none")
    ui.wait(lambda _: not [t for t in ui.targets() if t.kind == "obj" and abs(t.x - 180) < 10 and t.w > 80],
            what="cover hidden")
    ui.swipe(180, 260, 180, 120)
    assert ui.state()["cvpage"] == 1
    ui.back()
    assert ui.state()["modal"] == 0

    # Verify the active lyric line renders in the teal accent color (0x009688).
    rows = png_rgb_rows(shot)
    accent_px = 0
    for y in range(130, 230):
        row = rows[y]
        for x in range(40, 320):
            r, g, b = row[x * 3], row[x * 3 + 1], row[x * 3 + 2]
            if r < 40 and g > 100 and b > 90:
                accent_px += 1
    assert accent_px > 50, f"expected accent-colored active lyric pixels, got {accent_px}"


def test_swipe_up_without_lyrics_toasts(ui, mpd):
    now_playing(ui, mpd, LONG)
    n = ui.wait(lambda s: s["lyrics"] == -1, what="lyrics lookup done")["toastn"]
    ui.swipe(180, 270, 180, 130)
    assert ui.wait_toast(n)["toast"] == "No lyrics for this song"
    assert ui.state()["modal"] == 0


def test_menu_song_info(ui, mpd):
    now_playing(ui, mpd, DAWN)
    ui.wait(lambda s: s["lyrics"] == 3, what="lyrics found")
    st = menu(ui, "Song info")
    assert (st["modalk"], st["modalt"]) == ("info", "Song info")
    info = next(t for t in ui.texts("top") if t.startswith("Title:"))
    for line in ["Title: Dawn", "Artist: Alpha Band", "Album: First Light", "Date: 2001", "Genre: Rock",
                 "Format: 44.1 kHz / 16 bit, mono", "Lyrics: synced, LRC file, UTF-8, 3 lines", DAWN]:
        assert line in info.split("\n")


def test_menu_cover_style_sets_setting(stack, ui, mpd, dsys):
    now_playing(ui, mpd, LONG)
    st = menu(ui, "Cover style")
    assert (st["modalk"], st["modalt"]) == ("pick", "Cover")
    assert ui.rows().texts() == ["None", "Static", "Rotating", "Vinyl"]
    assert active(ui) == ["Static"]
    mark = stack.watch.mark()
    ui.tap_row("Vinyl")
    stack.watch.wait("set", lambda kv: kv["key"] == "ui.cover_mode", since=mark)
    assert dsys.get("ui.cover_mode") == "vinyl"
    menu(ui, "Cover style")
    assert active(ui) == ["Vinyl"]


def test_menu_sleep_timer(stack, ui, mpd, dsys):
    now_playing(ui, mpd, LONG)
    st = menu(ui, "Sleep timer")
    assert (st["modalk"], st["modalt"]) == ("pick", "Sleep timer")
    assert ui.rows().texts() == ["Off", "15 min", "30 min", "45 min", "1 hour", "1.5 hours", "2 hours"]
    mark = stack.watch.mark()
    ui.tap_row("30 min")
    stack.watch.wait("sleep", lambda kv: kv["left"] == "1800", since=mark)
    assert 1790 <= int(dsys.state()["sleep"]) <= 1800
    menu(ui, "Sleep timer")
    mark = stack.watch.mark()
    ui.tap_row("Off")
    stack.watch.wait("sleep", lambda kv: kv["left"] == "0", since=mark)
    assert dsys.state()["sleep"] == "0"


def test_cover_tap_opens_overlay_and_tap_closes(ui, mpd):
    now_playing(ui, mpd, DAWN)
    ui.wait(lambda s: s["cover"] == 1 and s["lyrics"] == 3, what="cover and lyrics")
    tap(ui, cover(ui))
    st = ui.state()
    assert (st["modalk"], st["cvpage"]) == ("custom", 0)
    ui.tap(180, 180)
    st = ui.state()
    assert (st["modal"], st["cvpage"], st["nav"]) == (0, -1, "home>nowplaying")


def test_overlay_swipe_switches_cover_and_lyrics(ui, mpd):
    now_playing(ui, mpd, DAWN)
    ui.wait(lambda s: s["cover"] == 1 and s["lyrics"] == 3, what="cover and lyrics")
    tap(ui, cover(ui))
    assert ui.state()["cvpage"] == 0
    ui.swipe(300, 180, 60, 180)
    assert ui.state()["cvpage"] == 1
    ui.swipe(60, 180, 300, 180)
    st = ui.state()
    assert (st["modalk"], st["cvpage"]) == ("custom", 0)
    ui.back()
    assert ui.state()["modal"] == 0


def test_cover_tap_without_cover_or_lyrics_does_nothing(ui, mpd):
    now_playing(ui, mpd, LONG)
    st = ui.wait(lambda s: s["lyrics"] == -1, what="lyrics lookup done")
    assert st["cover"] == 0
    tap(ui, cover(ui))
    assert ui.state()["modal"] == 0


def test_rotate_on_cover_seeks(ui, mpd):
    now_playing(ui, mpd, LONG)
    mpd.wait(lambda s: float(s.get("elapsed", 0)) > 0.2, what="playback started")
    ui.rotate(180, 150, 60, -90, 90)
    ahead = float(mpd.wait(lambda s: float(s["elapsed"]) > 20, what="seek forward")["elapsed"])
    assert 25 <= ahead <= 39.5
    assert ui.wait(lambda s: s["elapsed"] >= 25000)["elapsed"] <= 40000
    ui.rotate(180, 150, 60, 90, -90)
    back = float(mpd.wait(lambda s: float(s["elapsed"]) < ahead - 15, what="seek back")["elapsed"])
    assert back <= 12
    assert ui.state()["title"] == "Long Song"


def test_cover_now_playing_layout_navigation_seek_and_persistence(stack, ui, mpd, dsys):
    import math
    import pathlib
    from harness.util import until

    assert dsys.get("ui.np_layout") == "classic"
    now_playing(ui, mpd, DAWN)
    ui.wait(lambda s: s["cover"] == 1 and s["lyrics"] == 3, what="cover and lyrics")
    mpd.cmd("pause 1")
    mpd.cmd("seek 0 1.2")
    ui.wait(lambda s: s["state"] == PAUSE and s["elapsed"] >= 1000, what="Dawn paused with cover and lyrics")
    ui.shot("np-classic-cover")

    # Switch to Cover layout via Settings -> Display -> Now playing layout.
    ui.goto("settings")
    ui.tap_row("Display")
    ui.tap_row("Now playing layout")
    ui.shot("np-layout-picker")
    mark = stack.watch.mark()
    ui.tapt("Cover")
    stack.watch.wait("set", lambda kv: kv["key"] == "ui.np_layout", since=mark)
    assert dsys.get("ui.np_layout") == "cover"
    ui.goto("nowplaying")
    ui.wait(lambda _: len([t for t in ui.targets() if t.kind == "slider"]) == 1, what="Cover layout slider shown")
    ui.shot("np-cover-art")

    # Every circular button stays strictly inside the 360x360 display with zero overlap.
    btns = [t for t in ui.targets() if t.kind == "button"]
    assert len(btns) == 6
    for b in btns:
        assert math.hypot(b.x - 180, b.y - 180) + b.w / 2 <= 180, f"button clips bezel: {b}"
    for i, a in enumerate(btns):
        for b in btns[i + 1:]:
            assert abs(a.x - b.x) >= (a.w + b.w) / 2 or abs(a.y - b.y) >= (a.h + b.h) / 2, \
                f"buttons overlap: {a} & {b}"

    # Standard Queue button still opens Queue in Cover layout.
    queue_btn = min(btns, key=lambda t: (t.y, t.x))
    tap(ui, queue_btn)
    assert ui.state()["nav"] == "home>nowplaying>queue"
    ui.back()
    assert ui.state()["nav"] == "home>nowplaying"

    # Swipe up opens lyrics in Cover layout too, and shade swipe-down still works.
    ui.swipe(180, 175, 180, 70)
    assert ui.state()["cvpage"] == 1
    ui.back()
    assert ui.state()["modal"] == 0
    ui.swipe(180, 6, 180, 200)
    assert ui.state()["shade"] == 1
    ui.back()
    assert ui.state()["shade"] == 0

    # Track without cover art shows accent-tinted concentric disc placeholder and allows slider seek.
    mpd.cmd("clear")
    mpd.cmd(f'add "{LONG}"')
    mpd.cmd("play 0")
    ui.wait(lambda s: s["title"] == "Long Song" and s["cover"] == 0, what="Long Song playing")
    bar = next(t for t in ui.targets() if t.kind == "slider")
    ui.tap(bar.x + bar.w // 4, bar.y)
    mpd.wait(lambda s: float(s["elapsed"]) > 30, what="slider seeked forward")
    ui.wait(lambda s: s["elapsed"] >= 28000, what="UI shows seeked elapsed")
    shot = ui.shot("np-cover-disc-teal")
    rows = png_rgb_rows(shot)
    teal_bg_px = 0
    for y in range(60, 120):
        row = rows[y]
        for x in range(120, 240):
            r, g, b = row[x * 3], row[x * 3 + 1], row[x * 3 + 2]
            if g > r + 15 and b > r + 10:
                teal_bg_px += 1
    assert teal_bg_px > 500, f"expected teal-tinted disc placeholder background, got {teal_bg_px} px"

    # Drag slider back toward the start and to the far right edge (clamped to duration - 1 s).
    ui.swipe(bar.x + bar.w // 4, bar.y, bar.x - bar.w // 3, bar.y, 180)
    mpd.wait(lambda s: float(s["elapsed"]) < 15, what="slider dragged backward")
    ui.swipe(bar.x, bar.y, bar.x + bar.w // 2, bar.y, 180)
    mpd.wait(lambda s: 35 < float(s["elapsed"]) < 39.8, what="slider clamped near end")

    # Tapping the slider while stopped is safely ignored.
    mpd.cmd("stop")
    ui.wait(lambda s: s["state"] == STOP, what="playback stopped")
    ui.tap(bar.x + bar.w // 4, bar.y)
    assert ui.state()["state"] == STOP

    # Persistence across discui restart and live reset back to Classic.
    cfg = pathlib.Path(stack.path("data", "settings"))
    until(lambda: cfg.exists() and "ui.np_layout=cover" in cfg.read_text(), "settings saved to disk")
    stack.restart_discui()
    ui = stack.ui
    ui.goto("nowplaying")
    assert len([t for t in ui.targets() if t.kind == "slider"]) == 1
    stack.ui_barrier()
    dsys.reset("ui.np_layout")
    ui.wait(lambda _: not [t for t in ui.targets() if t.kind == "slider"], what="Classic layout restored")


@pytest.mark.parametrize("accent, font, name", [
    ("purple", "medium", "np-cover-disc-purple"),
    ("orange", "large", "np-cover-disc-orange-large"),
])
def test_cover_disc_placeholder_follows_accent_and_font(make_stack, accent, font, name):
    st = make_stack(settings={"ui.np_layout": "cover", "ui.accent": accent, "ui.font": font})
    now_playing(st.ui, st.mpd, LONG)
    st.ui.wait(lambda s: s["title"] == "Long Song" and s["cover"] == 0, what="Long Song playing")
    shot = st.ui.shot(name)
    rows = png_rgb_rows(shot)
    tinted = 0
    for y in range(60, 120):
        row = rows[y]
        for x in range(120, 240):
            r, g, b = row[x * 3], row[x * 3 + 1], row[x * 3 + 2]
            if accent == "purple" and r > g + 8 and b > g + 12:
                tinted += 1
            elif accent == "orange" and r > b + 20 and g > b + 8:
                tinted += 1
    assert tinted > 500, f"expected {accent}-tinted disc placeholder pixels, got {tinted}"
