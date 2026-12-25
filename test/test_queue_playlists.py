
import threading

import pytest

from harness.ui import PAUSE, PLAY
from harness.util import until

pytestmark = pytest.mark.ui


FIRST_LIGHT = [f"Alpha Band/First Light/0{i}.flac" for i in ("1 Dawn", "2 Morning Road", "3 High Noon", "4 Dusk")]
TWIN_PEAKS = [f"Beta Duo/Twin Peaks/0{i}.ogg" for i in ("1 Left", "2 Right", "3 Center")]
LONG = "Long/Long Song.flac"
QUEUE_MENU = ["Go to current", "Save as playlist…", "Shuffle queue", "Clear queue", "Sort…", "Group by…"]
TRACK_MENU = ["Play", "Play next", "Move up", "Move down", "Remove", "Add to favorites", "Go to folder", "File"]
SORTS = ["Default", "Artist", "Newest first", "Folder", "Title", "Title, descending"]
PLAYLIST_MENU = ["Play", "Shuffle", "Rename", "Play order", "Move up", "Move down", "Delete"]
ROW_MENU = ["Play from here", "Move up", "Move down", "Remove", "Add to favorites", "Go to folder"]
ALPHA = [FIRST_LIGHT[0], TWIN_PEAKS[0], FIRST_LIGHT[1]]


def add(mpd, *uris):
    for u in uris:
        mpd.cmd(f'add "{u}"')


def tracks(ui):
    return [r.text for r in ui.rows().items if not r.header]


def headers(ui):
    return [(r.text, r.sub) for r in ui.rows().items if r.header]


def titles(records):
    return [r.get("Title") or r["file"].rsplit("/", 1)[-1] for r in records]


def title_menu(ui):
    t = next(t for t in ui.targets() if t.kind == "label" and t.y < 70)
    ui.tap(t.x, t.y)
    assert ui.state()["modalk"] == "menu"
    return ui.rows().texts()


def pick(ui, *path):
    for p in path:
        ui.tap_row(p)
    return ui.state()


def button(ui, text):
    t = next(t for t in ui.targets() if t.kind == "button" and t.text == text)
    ui.tap(t.x, t.y)


def queue_screen(ui, mpd, *uris):
    add(mpd, *uris)
    ui.goto("queue")
    return ui.state()


def make_playlist(mpd, name, uris):
    for u in uris:
        mpd.cmd(f'playlistadd "{name}" "{u}"')


def playlists(ui, mpd):
    make_playlist(mpd, "Alpha", ALPHA)
    make_playlist(mpd, "Beta", [LONG])
    ui.goto("playlists")
    assert ui.rows().texts() == ["Alpha", "Beta"]


def queue_synced(ui, mpd):
    until(lambda: tracks(ui) == titles(mpd.queue()), "queue rows follow MPD")


def playlist_synced(ui, mpd, name):
    until(lambda: tracks(ui) == titles(mpd.records(f'listplaylistinfo "{name}"')), "playlist rows follow MPD")


def pause(ui, mpd):
    mpd.cmd("pause 1")
    ui.wait(lambda s: s["state"] == PAUSE, what="paused in UI")


def m3u(stack, name):
    with open(stack.path("data", "mpd", "playlists", f"{name}.m3u")) as f:
        return f.read().splitlines()


def test_queue_rows_match_mpd(ui, mpd):
    st = queue_screen(ui, mpd, *FIRST_LIGHT, *TWIN_PEAKS)
    assert (st["nav"], st["list"]) == ("home>queue", 9)
    assert tracks(ui) == titles(mpd.queue())
    assert headers(ui) == [("First Light", "Alpha Band · 2001"), ("Twin Peaks", "Beta Duo · 2010")]
    assert [t.text for t in ui.targets() if t.y < 70] == ["Queue"]


def test_queue_title_menu_items(ui, mpd):
    queue_screen(ui, mpd, *FIRST_LIGHT)
    assert title_menu(ui) == QUEUE_MENU
    assert ui.state()["modalt"] == "Queue"


def test_go_to_current_scrolls_to_playing_song(ui, mpd):
    add(mpd, "")
    mpd.cmd("single 1")
    ui.goto("queue")
    assert ui.state()["first"] == 0
    mpd.cmd("play 20")
    ui.wait(lambda s: s["pos"] == 20, what="song 20 in UI")
    assert ui.state()["first"] == 0
    title_menu(ui)
    pick(ui, "Go to current")
    st = ui.state()
    rows = ui.rows()
    cur = next(r.i for r in rows.items if r.active)
    assert st["first"] > 0
    assert st["first"] <= cur < st["first"] + 6


def test_save_queue_as_playlist(ui, mpd):
    queue_screen(ui, mpd, *FIRST_LIGHT, *TWIN_PEAKS)
    title_menu(ui)
    st = pick(ui, "Save as playlist…")
    assert (st["modalk"], st["modalt"]) == ("text", "Save as playlist")
    ui.type("Saved Q")
    assert ui.wait_toast(st["toastn"])["toast"] == "Saved"
    assert mpd.playlist("Saved Q") == FIRST_LIGHT + TWIN_PEAKS


def test_shuffle_queue_reorders(ui, mpd):
    queue_screen(ui, mpd, "")
    before = mpd.queue_files()
    title_menu(ui)
    pick(ui, "Shuffle queue")
    after = until(lambda: (q := mpd.queue_files()) != before and q, "shuffled queue")
    assert sorted(after) == sorted(before)
    assert ui.wait(lambda s: tracks(ui) == titles(mpd.queue()), what="rows follow MPD")


def test_clear_queue_asks_first(ui, mpd):
    queue_screen(ui, mpd, *FIRST_LIGHT, *TWIN_PEAKS)
    title_menu(ui)
    st = pick(ui, "Clear queue")
    assert (st["modalk"], st["modalt"]) == ("confirm", "Clear the queue?")
    assert [t.text for t in ui.targets() if t.kind == "button"] == ["Cancel", "Clear"]
    button(ui, "Cancel")
    assert ui.state()["modal"] == 0
    assert mpd.queue_files() == FIRST_LIGHT + TWIN_PEAKS
    title_menu(ui)
    pick(ui, "Clear queue")
    button(ui, "Clear")
    assert mpd.status()["playlistlength"] == "0"
    st = ui.wait(lambda s: s["list"] == 0, what="empty queue")
    assert st["qlen"] == 0
    assert "Queue is empty" in ui.texts()


def test_save_queue_over_existing_playlist_replaces_it(ui, mpd):
    make_playlist(mpd, "Old", [LONG])
    queue_screen(ui, mpd, *TWIN_PEAKS)
    title_menu(ui)
    st = pick(ui, "Save as playlist…")
    ui.type("Old")
    assert ui.wait_toast(st["toastn"])["toast"] == "Saved"
    assert mpd.playlist("Old") == TWIN_PEAKS


def test_sort_queue(ui, mpd):
    queue_screen(ui, mpd, *FIRST_LIGHT, *TWIN_PEAKS)
    title_menu(ui)
    st = pick(ui, "Sort…")
    assert (st["modalk"], st["modalt"], ui.rows().texts()) == ("menu", "Sort by", SORTS)
    n = st["toastn"]
    pick(ui, "Title")
    assert ui.wait_toast(n)["toast"] == "Sorted"
    by_title = sorted(titles(mpd.queue()))
    assert titles(mpd.queue()) == by_title
    ui.wait(lambda s: tracks(ui) == by_title, what="sorted rows")
    title_menu(ui)
    pick(ui, "Sort…", "Title, descending")
    assert titles(mpd.queue()) == by_title[::-1]


def test_group_queue_by(stack, ui, mpd, dsys):
    queue_screen(ui, mpd, *FIRST_LIGHT, *TWIN_PEAKS)
    title_menu(ui)
    st = pick(ui, "Group by…")
    assert (st["modalk"], st["modalt"]) == ("pick", "Group by")
    assert ui.rows().texts() == ["No grouping", "Album", "Folder", "Album and folder"]
    assert [r.text for r in ui.rows().items if r.active] == ["Album"]
    mark = stack.watch.mark()
    pick(ui, "No grouping")
    stack.watch.wait("set", lambda kv: kv["key"] == "pl.group", since=mark)
    assert dsys.get("pl.group") == "none"
    ui.wait(lambda s: s["list"] == 7, what="rows without headers")
    assert headers(ui) == []
    title_menu(ui)
    pick(ui, "Group by…", "Album and folder")
    ui.wait(lambda s: s["list"] == 9, what="rows with headers")
    assert headers(ui) == [("First Light", "First Light"), ("Twin Peaks", "Twin Peaks")]


def test_track_hold_menu_items(ui, mpd):
    queue_screen(ui, mpd, *FIRST_LIGHT, *TWIN_PEAKS)
    ui.hold_row("Left")
    st = ui.state()
    assert (st["modalk"], st["modalt"], ui.rows().texts()) == ("menu", "Left", TRACK_MENU)


def test_track_hold_play_and_play_next(ui, mpd):
    queue_screen(ui, mpd, *FIRST_LIGHT, *TWIN_PEAKS)
    mpd.cmd("single 1")
    ui.hold_row("High Noon")
    pick(ui, "Play")
    mpd.wait(lambda s: s["state"] == "play" and s["song"] == "2", what="song 2")
    assert ui.state()["nav"] == "home>queue"
    ui.wait(lambda s: s["pos"] == 2, what="position in UI")
    pause(ui, mpd)
    ui.hold_row("Right")
    pick(ui, "Play next")
    assert mpd.queue_files()[3] == TWIN_PEAKS[1]
    queue_synced(ui, mpd)
    ui.hold_row("Morning Road")
    pick(ui, "Play next")
    q = mpd.queue_files()
    assert q[:4] == [FIRST_LIGHT[0], FIRST_LIGHT[2], FIRST_LIGHT[1], TWIN_PEAKS[1]]
    assert sorted(q) == sorted(FIRST_LIGHT + TWIN_PEAKS)
    assert mpd.current()["file"] == FIRST_LIGHT[2]


def test_track_hold_move_and_remove(ui, mpd):
    queue_screen(ui, mpd, *FIRST_LIGHT, *TWIN_PEAKS)
    ui.hold_row("Dusk")
    pick(ui, "Move up")
    assert mpd.queue_files()[2:4] == [FIRST_LIGHT[3], FIRST_LIGHT[2]]
    queue_synced(ui, mpd)
    ui.hold_row("Dawn")
    pick(ui, "Move down")
    assert mpd.queue_files()[:2] == [FIRST_LIGHT[1], FIRST_LIGHT[0]]
    queue_synced(ui, mpd)
    ui.hold_row("Center")
    pick(ui, "Remove")
    assert mpd.queue_files() == [FIRST_LIGHT[1], FIRST_LIGHT[0], FIRST_LIGHT[3], FIRST_LIGHT[2], *TWIN_PEAKS[:2]]
    ui.wait(lambda s: tracks(ui) == titles(mpd.queue()), what="rows follow MPD")


def test_hold_menu_survives_song_change_during_hold(ui, mpd):
    queue_screen(ui, mpd, FIRST_LIGHT[0], LONG, LONG)
    row = next(r.i for r in ui.rows().items if r.text == "Long Song")
    ui.row(row, "hold", 2500)
    if ui.state()["modalk"] != "menu":
        pytest.fail("no hold menu even without a song change")
    ui.back()
    mpd.cmd("play 0")
    ui.wait(lambda s: s["pos"] == 0 and s["state"] == PLAY, what="playing song 0")
    mpd.cmd("seek 0 1.5")
    ui.row(row, "hold", 2500)
    if mpd.status()["song"] != "1":
        pytest.fail("the song did not change during the hold")
    assert ui.state()["modalk"] == "menu"


def hold_while(ui, row, change):
    t = threading.Timer(1.2, change)
    t.start()
    try:
        ui.row(row, "hold", 2500)
    finally:
        t.join()


def test_hold_survives_queue_reload_with_same_song_under_finger(ui, mpd):
    queue_screen(ui, mpd, *FIRST_LIGHT)
    row = next(r.i for r in ui.rows().items if r.text == "High Noon")
    hold_while(ui, row, lambda: mpd.cmd(f'add "{LONG}"'))
    assert len(mpd.queue()) == 5
    st = ui.state()
    assert (st["modalk"], st["modalt"]) == ("menu", "High Noon")


def test_hold_cancelled_when_another_song_moves_under_finger(ui, mpd):
    queue_screen(ui, mpd, *FIRST_LIGHT)
    row = next(r.i for r in ui.rows().items if r.text == "High Noon")
    hold_while(ui, row, lambda: mpd.cmd("delete 0"))
    ui.wait(lambda s: ui.rows().items[row].text == "Dusk", what="Dusk moved under the finger")
    assert ui.state()["modalk"] == ""


def test_track_hold_go_to_folder_and_file_info(stack, ui, mpd):
    queue_screen(ui, mpd, *FIRST_LIGHT, *TWIN_PEAKS)
    ui.hold_row("Left")
    pick(ui, "File")
    st = ui.state()
    assert (st["modalk"], st["modalt"]) == ("info", "File")
    assert TWIN_PEAKS[0] in ui.texts("top")
    ui.back()
    ui.hold_row("Left")
    pick(ui, "Go to folder")
    st = ui.state()
    assert (st["nav"], st["view"]) == ("home>folders", f"{stack.music}/Beta Duo/Twin Peaks")


def test_tap_row_plays_it_and_tap_current_opens_now_playing(ui, mpd):
    queue_screen(ui, mpd, *FIRST_LIGHT, LONG)
    mpd.cmd("single 1")
    ui.tap_row("High Noon")
    mpd.wait(lambda s: s["state"] == "play" and s["song"] == "2", what="song 2")
    assert ui.state()["nav"] == "home>queue"
    ui.tap_row("Long Song")
    st = mpd.wait(lambda s: s["state"] == "play" and s["song"] == "4", what="song 4")
    ui.wait(lambda s: s["pos"] == 4 and s["state"] == 2, what="playing in UI")
    assert [r.text for r in ui.rows().items if r.active] == ["Long Song"]
    ui.tap_row("Long Song")
    assert ui.state()["nav"] == "home>queue>nowplaying"
    assert mpd.status()["songid"] == st["songid"]


def test_playlists_list_and_new_empty_playlist(ui, mpd):
    playlists(ui, mpd)
    assert title_menu(ui) == ["New empty playlist…"]
    st = pick(ui, "New empty playlist…")
    assert (st["modalk"], st["modalt"]) == ("text", "New playlist")
    ui.type("Empty One")
    assert ui.wait_toast(st["toastn"])["toast"] == "Created"
    assert sorted(mpd.playlists()) == ["Alpha", "Beta", "Empty One"]
    assert mpd.playlist("Empty One") == []
    until(lambda: ui.rows().texts() == ["Alpha", "Beta", "Empty One"], "new row")
    ui.tap_row("Empty One")
    st = ui.state()
    assert (st["nav"], st["view"], st["list"]) == ("home>playlists>playlist", "Empty One", 0)
    assert "Empty playlist" in ui.texts()


def test_open_playlist_lists_its_songs(ui, mpd):
    playlists(ui, mpd)
    ui.tap_row("Alpha")
    st = ui.state()
    assert (st["nav"], st["view"]) == ("home>playlists>playlist", "Alpha")
    assert tracks(ui) == ["Dawn", "Left", "Morning Road"]
    assert [h for h, _ in headers(ui)] == ["First Light", "Twin Peaks", "First Light"]


def test_playlist_hold_play_loads_it(ui, mpd):
    playlists(ui, mpd)
    ui.hold_row("Alpha")
    st = ui.state()
    assert (st["modalk"], st["modalt"], ui.rows().texts()) == ("menu", "Alpha", PLAYLIST_MENU)
    pick(ui, "Play")
    assert ui.state()["nav"] == "home>playlists>nowplaying"
    st = mpd.status()
    assert (st["state"], st["song"], st["random"]) == ("play", "0", "0")
    assert mpd.queue_files() == ALPHA
    ui.back()
    assert [r.text for r in ui.rows().items if r.active] == ["Alpha"]
    assert title_menu(ui) == ["New empty playlist…", "Open loaded playlist"]
    pick(ui, "Open loaded playlist")
    assert ui.state()["view"] == "Alpha"


def test_loaded_playlist_edits_follow_the_queue(ui, mpd):
    playlists(ui, mpd)
    ui.hold_row("Alpha")
    pick(ui, "Play")
    pause(ui, mpd)
    ui.back()
    ui.hold_row("Alpha")
    pick(ui, "Rename")
    ui.type("Gamma")
    until(lambda: [r.text for r in ui.rows().items if r.active] == ["Gamma"], "renamed playlist still loaded")
    ui.tap_row("Gamma")
    ui.hold_row("Left")
    pick(ui, "Remove")
    assert mpd.playlist("Gamma") == mpd.queue_files() == [FIRST_LIGHT[0], FIRST_LIGHT[1]]
    playlist_synced(ui, mpd, "Gamma")
    ui.hold_row("Morning Road")
    pick(ui, "Move up")
    assert mpd.playlist("Gamma") == mpd.queue_files() == [FIRST_LIGHT[1], FIRST_LIGHT[0]]
    ui.goto("queue")
    assert [t.text for t in ui.targets() if t.y < 70] == ["Gamma"]


def test_queue_sort_rewrites_loaded_playlist(ui, mpd):
    playlists(ui, mpd)
    ui.hold_row("Alpha")
    pick(ui, "Play")
    ui.goto("queue")
    title_menu(ui)
    pick(ui, "Sort…", "Title, descending")
    want = [FIRST_LIGHT[1], TWIN_PEAKS[0], FIRST_LIGHT[0]]
    assert mpd.queue_files() == want
    assert mpd.playlist("Alpha") == want


def test_clear_queue_unloads_playlist(ui, mpd):
    playlists(ui, mpd)
    ui.hold_row("Alpha")
    pick(ui, "Play")
    ui.goto("queue")
    assert [t.text for t in ui.targets() if t.y < 70] == ["Alpha"]
    title_menu(ui)
    pick(ui, "Clear queue")
    button(ui, "Clear")
    assert [t.text for t in ui.targets() if t.y < 70] == ["Queue"]
    ui.goto("playlists")
    assert [r.text for r in ui.rows().items if r.active] == []
    assert title_menu(ui) == ["New empty playlist…"]


def test_playlist_hold_shuffle(ui, mpd):
    playlists(ui, mpd)
    ui.hold_row("Alpha")
    pick(ui, "Shuffle")
    assert ui.state()["nav"] == "home>playlists>nowplaying"
    st = mpd.wait(lambda s: s["state"] == "play", what="playing")
    assert st["random"] == "1"
    assert sorted(mpd.queue_files()) == sorted(ALPHA)


def test_playlist_rename(ui, mpd):
    playlists(ui, mpd)
    ui.hold_row("Alpha")
    st = pick(ui, "Rename")
    assert (st["modalk"], st["modalt"]) == ("text", "Rename")
    ui.type("Gamma")
    assert sorted(mpd.playlists()) == ["Beta", "Gamma"]
    assert mpd.playlist("Gamma") == ALPHA
    until(lambda: ui.rows().texts() == ["Gamma", "Beta"], "renamed row")


def test_playlist_play_order(ui, mpd):
    playlists(ui, mpd)
    ui.hold_row("Alpha")
    st = pick(ui, "Play order")
    assert (st["modalk"], st["modalt"]) == ("pick", "Play order")
    assert ui.rows().texts() == ["Default", "Sequential", "Shuffle", "Sequential, no loop"]
    assert [r.text for r in ui.rows().items if r.active] == ["Default"]
    pick(ui, "Shuffle")
    rows = ui.rows()
    assert rows[0].right and not rows[1].right
    ui.hold_row("Alpha")
    pick(ui, "Play")
    st = mpd.wait(lambda s: s["state"] == "play", what="playing")
    assert (st["random"], st["repeat"]) == ("1", "1")
    ui.back()
    ui.hold_row("Alpha")
    pick(ui, "Play order", "Sequential, no loop")
    st = mpd.wait(lambda s: s["random"] == "0", what="loaded playlist order applied")
    assert (st["repeat"], st["single"]) == ("0", "0")
    assert ui.rows()[0].right == "1×"


def test_playlist_move_up_down_persists(stack, ui, mpd):
    playlists(ui, mpd)
    ui.hold_row("Beta")
    pick(ui, "Move up")
    assert ui.rows().texts() == ["Beta", "Alpha"]
    stack.restart_discui()
    ui = stack.ui
    ui.goto("playlists")
    assert ui.rows().texts() == ["Beta", "Alpha"]
    ui.hold_row("Beta")
    pick(ui, "Move down")
    assert ui.rows().texts() == ["Alpha", "Beta"]
    assert sorted(mpd.playlists()) == ["Alpha", "Beta"]


def test_playlist_delete_asks_first(ui, mpd):
    playlists(ui, mpd)
    ui.hold_row("Beta")
    st = pick(ui, "Delete")
    assert (st["modalk"], st["modalt"]) == ("confirm", "Delete this playlist?")
    button(ui, "Cancel")
    assert sorted(mpd.playlists()) == ["Alpha", "Beta"]
    ui.hold_row("Beta")
    pick(ui, "Delete")
    button(ui, "Delete")
    assert mpd.playlists() == ["Alpha"]
    until(lambda: ui.rows().texts() == ["Alpha"], "row removed")


def test_playlist_screen_title_menu_play(ui, mpd):
    playlists(ui, mpd)
    ui.tap_row("Alpha")
    assert title_menu(ui) == ["Play", "Sort…", "Group by…"]
    assert ui.state()["modalt"] == "Alpha"
    pick(ui, "Play")
    assert ui.state()["nav"] == "home>playlists>playlist>nowplaying"
    assert mpd.queue_files() == ALPHA
    assert mpd.status()["state"] == "play"


def test_playlist_screen_sort(stack, ui, mpd):
    playlists(ui, mpd)
    ui.tap_row("Alpha")
    title_menu(ui)
    st = pick(ui, "Sort…")
    assert (st["modalt"], ui.rows().texts()) == ("Sort by", SORTS)
    pick(ui, "Title, descending")
    assert ui.wait_toast(st["toastn"])["toast"] == "Sorted"
    want = [FIRST_LIGHT[1], TWIN_PEAKS[0], FIRST_LIGHT[0]]
    assert mpd.playlist("Alpha") == want
    assert m3u(stack, "Alpha") == want
    assert tracks(ui) == ["Morning Road", "Left", "Dawn"]


def test_playlist_screen_group_by(stack, ui, mpd, dsys):
    playlists(ui, mpd)
    ui.tap_row("Alpha")
    assert ui.state()["list"] == 6
    title_menu(ui)
    st = pick(ui, "Group by…")
    assert (st["modalk"], st["modalt"]) == ("pick", "Group by")
    mark = stack.watch.mark()
    pick(ui, "No grouping")
    stack.watch.wait("set", lambda kv: kv["key"] == "pl.group", since=mark)
    ui.wait(lambda s: s["list"] == 3, what="rows without headers")
    assert headers(ui) == []


def test_playlist_row_hold_move_and_remove(stack, ui, mpd):
    playlists(ui, mpd)
    ui.tap_row("Alpha")
    ui.hold_row("Left")
    st = ui.state()
    assert (st["modalk"], st["modalt"], ui.rows().texts()) == ("menu", "Left", ROW_MENU)
    pick(ui, "Move up")
    assert mpd.playlist("Alpha") == [TWIN_PEAKS[0], FIRST_LIGHT[0], FIRST_LIGHT[1]]
    until(lambda: tracks(ui) == ["Left", "Dawn", "Morning Road"], "moved row")
    ui.hold_row("Left")
    pick(ui, "Move down")
    assert m3u(stack, "Alpha") == ALPHA
    playlist_synced(ui, mpd, "Alpha")
    ui.hold_row("Dawn")
    pick(ui, "Remove")
    assert mpd.playlist("Alpha") == [TWIN_PEAKS[0], FIRST_LIGHT[1]]
    assert m3u(stack, "Alpha") == [TWIN_PEAKS[0], FIRST_LIGHT[1]]
    until(lambda: tracks(ui) == ["Left", "Morning Road"], "removed row")


def test_playlist_row_play_from_here_and_tap(stack, ui, mpd):
    playlists(ui, mpd)
    mpd.cmd("single 1")
    ui.tap_row("Alpha")
    ui.hold_row("Left")
    pick(ui, "Play from here")
    assert ui.state()["nav"] == "home>playlists>playlist>nowplaying"
    assert mpd.queue_files() == ALPHA
    assert mpd.status()["song"] == "1"
    ui.back()
    ui.tap_row("Morning Road")
    assert ui.state()["nav"] == "home>playlists>playlist>nowplaying"
    assert mpd.wait(lambda s: s["song"] == "2", what="song 2")["playlistlength"] == "3"
    ui.back()
    ui.hold_row("Dawn")
    pick(ui, "Go to folder")
    st = ui.state()
    assert (st["nav"], st["view"]) == ("home>folders", f"{stack.music}/Alpha Band/First Light")
