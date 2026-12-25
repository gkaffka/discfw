import os
import shutil

import pytest

from harness.ui import PLAY
from harness.util import until

pytestmark = pytest.mark.ui

DAWN = "Alpha Band/First Light/01 Dawn.flac"
MORNING = "Alpha Band/First Light/02 Morning Road.flac"
LEFT = "Beta Duo/Twin Peaks/01 Left.ogg"
LONG = "Long/Long Song.flac"
VIEW_MENU = ["Play", "Shuffle", "Add to queue", "Add to playlist…"]
FAV_ROW_MENU = ["Play from here", "Move up", "Move down", "Remove", "Go to folder"]
ONCE = pytest.mark.stack(settings={"play.order": "once"})


def fav_button(ui):
    return next(t for t in ui.targets() if t.kind == "button" and t.text in ("♡", "♥"))


def open_favorites(ui):
    ui.goto("library")
    ui.tap_row("Favorites")


def tracks(ui):
    return [r.text for r in ui.rows().items if not r.header]


def title_tap(ui):
    t = next(t for t in ui.targets() if t.kind == "label" and t.y < 70)
    ui.tap(t.x, t.y)


def test_empty_favorites_and_root_menu(ui):
    ui.goto("library")
    ui.hold_row("Favorites")
    st = ui.state()
    assert (st["modalt"], ui.rows().texts()) == ("Favorites", VIEW_MENU)
    ui.tap_row("Play")
    assert ui.wait_toast(st["toastn"])["toast"] == "No music here"

    ui.tap_row("Favorites")
    st = ui.state()
    assert (st["nav"], st["view"], st["list"]) == ("home>library>playlist", "Favorites", 0)
    assert "No favorites yet" in ui.texts()


def test_favorite_from_now_playing_backed_by_mpd_playlist(stack, ui, mpd):
    mpd.cmd(f'add "{DAWN}"')
    mpd.cmd(f'add "{LONG}"')
    mpd.cmd("play 0")
    ui.goto("nowplaying")
    st = ui.wait(lambda s: s["title"] == "Dawn" and s["state"] == PLAY, what="Dawn playing")
    b = fav_button(ui)
    assert b.text == "♡"
    ui.tap(b.x, b.y)
    assert ui.wait_toast(st["toastn"])["toast"] == "Added to favorites"
    assert fav_button(ui).text == "♥"
    assert mpd.playlist("Favorites") == [DAWN]

    mpd.cmd("next")
    ui.wait(lambda s: s["title"] == "Long Song", what="Long Song playing")
    assert fav_button(ui).text == "♡"
    assert ui.state()["fav"] == 0

    # External MPD client adding to Favorites updates the UI heart automatically
    mpd.cmd(f'playlistadd "Favorites" "{LONG}"')
    ui.wait(lambda s: s["fav"] == 1 and s["favn"] == 2, what="external MPD edit reflected")
    assert fav_button(ui).text == "♥"

    # Favorites is pinned first in Playlists
    mpd.cmd(f'playlistadd "Alpha" "{LEFT}"')
    ui.goto("playlists")
    assert ui.rows().texts() == ["Favorites", "Alpha"]

    stack.restart_discui()
    ui = stack.ui
    open_favorites(ui)
    assert tracks(ui) == ["Dawn", "Long Song"]


def test_favorite_from_all_lists_deduplicates_and_removes(stack, ui, mpd):
    # Library (Songs)
    ui.goto("library")
    ui.tap_row("Songs")
    n = ui.state()["toastn"]
    ui.hold_row("Dawn")
    ui.tap_row("Add to favorites")
    assert ui.wait_toast(n)["toast"] == "Added to favorites"

    # Queue
    mpd.cmd(f'add "{DAWN}"')
    mpd.cmd(f'add "{LEFT}"')
    ui.goto("queue")
    ui.hold_row("Dawn")
    assert "Remove from favorites" in ui.rows().texts()
    ui.back()
    n = ui.state()["toastn"]
    ui.hold_row("Left")
    ui.tap_row("Add to favorites")
    assert ui.wait_toast(n)["toast"] == "Added to favorites"

    # Folders
    ui.folder(f"{stack.music}/Alpha Band/First Light")
    n = ui.state()["toastn"]
    ui.holdt("02 Morning Road.flac")
    ui.tap_row("Add to favorites")
    assert ui.wait_toast(n)["toast"] == "Added to favorites"

    # Playlists
    mpd.cmd(f'playlistadd "Mix" "{LONG}"')
    ui.goto("playlists")
    ui.tap_row("Mix")
    n = ui.state()["toastn"]
    ui.hold_row("Long Song")
    ui.tap_row("Add to favorites")
    assert ui.wait_toast(n)["toast"] == "Added to favorites"

    assert mpd.playlist("Favorites") == [DAWN, LEFT, MORNING, LONG]

    open_favorites(ui)
    assert tracks(ui) == ["Dawn", "Left", "Morning Road", "Long Song"]

    # Inside Favorites playlist, hold menu uses standard Remove (no duplicate Remove from favorites)
    ui.hold_row("Left")
    assert ui.rows().texts() == FAV_ROW_MENU
    ui.tap_row("Remove")
    until(lambda: tracks(ui) == ["Dawn", "Morning Road", "Long Song"], "removed from Favorites")
    assert mpd.playlist("Favorites") == [DAWN, MORNING, LONG]


@ONCE
def test_favorites_playback_sort_and_root_menu(stack, ui, mpd):
    for u in (DAWN, LEFT, LONG):
        mpd.cmd(f'playlistadd "Favorites" "{u}"')

    # Root hold menu: Add to queue, Play, Shuffle
    ui.goto("library")
    ui.hold_row("Favorites")
    st = ui.state()
    assert (st["modalt"], ui.rows().texts()) == ("Favorites", VIEW_MENU)
    ui.tap_row("Add to queue")
    assert ui.wait_toast(st["toastn"])["toast"] == "Added 3 to queue"
    assert mpd.queue_files() == [DAWN, LEFT, LONG]

    ui.hold_row("Favorites")
    ui.tap_row("Shuffle")
    assert ui.state()["nav"] == "home>library>nowplaying"
    st = mpd.wait(lambda s: s["state"] == "play", what="playing shuffled Favorites")
    assert (st["random"], sorted(mpd.queue_files())) == ("1", sorted([DAWN, LEFT, LONG]))

    ui.back()
    ui.hold_row("Favorites")
    ui.tap_row("Play")
    assert ui.state()["nav"] == "home>library>nowplaying"
    assert mpd.queue_files() == [DAWN, LEFT, LONG]

    # Adding a new favorite while Favorites is loaded appends to the queue too
    ui.goto("library")
    ui.tap_row("Songs")
    n = ui.state()["toastn"]
    ui.hold_row("Morning Road")
    ui.tap_row("Add to favorites")
    assert ui.wait_toast(n)["toast"] == "Added to favorites"
    assert mpd.playlist("Favorites") == [DAWN, LEFT, LONG, MORNING]
    assert mpd.queue_files() == [DAWN, LEFT, LONG, MORNING]

    # Tap a track in Favorites plays Favorites starting at it
    ui.back()
    ui.tap_row("Favorites")
    ui.tap_row("Left")
    assert ui.state()["nav"] == "home>library>playlist>nowplaying"
    assert mpd.current()["file"] == LEFT

    # Unfavoriting current track from loaded Favorites removes it from both Favorites and queue, advancing to Long Song
    st = ui.wait(lambda s: s["title"] == "Left" and s["fav"] == 1, what="Left favorited")
    b = fav_button(ui)
    assert b.text == "♥"
    ui.tap(b.x, b.y)
    assert ui.wait_toast(st["toastn"])["toast"] == "Removed from favorites"
    assert mpd.playlist("Favorites") == [DAWN, LONG, MORNING]
    assert mpd.queue_files() == [DAWN, LONG, MORNING]
    ui.wait(lambda s: s["title"] == "Long Song" and s["fav"] == 1, what="advanced to next favorite")
    assert fav_button(ui).text == "♥"

    ui.back()
    assert ui.state()["view"] == "Favorites"
    assert tracks(ui) == ["Dawn", "Long Song", "Morning Road"]

    # Playlist title menu (Play, Sort…, Group by…) works on Favorites
    title_tap(ui)
    assert ui.rows().texts() == ["Play", "Sort…", "Group by…"]
    ui.tap_row("Sort…")
    ui.tap_row("Title, descending")
    until(lambda: tracks(ui) == ["Morning Road", "Long Song", "Dawn"], "sorted Favorites")
    assert mpd.playlist("Favorites") == [MORNING, LONG, DAWN]


def test_unfavorite_removes_external_duplicates(ui, mpd):
    for u in (DAWN, LONG, DAWN):
        mpd.cmd(f'playlistadd "Favorites" "{u}"')
    mpd.cmd(f'add "{DAWN}"')
    mpd.cmd("play 0")
    ui.goto("nowplaying")
    st = ui.wait(lambda s: s["title"] == "Dawn" and s["fav"] == 1 and s["favn"] == 3, what="duplicated Dawn")
    b = fav_button(ui)
    ui.tap(b.x, b.y)
    assert ui.wait_toast(st["toastn"])["toast"] == "Removed from favorites"
    assert mpd.playlist("Favorites") == [LONG]
    assert ui.wait(lambda s: s["fav"] == 0 and s["favn"] == 1, what="all duplicates removed")
    assert fav_button(ui).text == "♡"


@pytest.mark.stack(copy_music=True)
def test_favorite_unscanned_file_from_folders_and_now_playing(stack, ui, mpd):
    os.makedirs(f"{stack.music}/Unscanned", exist_ok=True)
    shutil.copy(f"{stack.music}/{LONG}", f"{stack.music}/Unscanned/Fresh.flac")

    # Favorite directly from Folders BEFORE scanning into MPD DB
    ui.folder(f"{stack.music}/Unscanned")
    n = ui.state()["toastn"]
    ui.holdt("Fresh.flac")
    ui.tap_row("Add to favorites")
    assert ui.wait_toast(n)["toast"] == "Added to favorites"
    assert len(mpd.playlist("Favorites")) == 1
    assert mpd.playlist("Favorites")[0].endswith("Unscanned/Fresh.flac")

    # Verify it plays from Favorites even before library scan
    open_favorites(ui)
    ui.tap_row("Long Song")
    st = ui.wait(lambda s: s["nav"].endswith("nowplaying") and s["state"] == PLAY, what="unscanned favorite playing")
    assert fav_button(ui).text == "♥"

    # Tapping heart removes it cleanly
    n = st["toastn"]
    b = fav_button(ui)
    ui.tap(b.x, b.y)
    assert ui.wait_toast(n)["toast"] == "Removed from favorites"
    assert mpd.playlist("Favorites") == []
