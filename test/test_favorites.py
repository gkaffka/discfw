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


def test_unfavorite_does_not_alter_queue_or_stop_playback(ui, mpd):
    for u in (DAWN, LEFT, LONG):
        mpd.cmd(f'playlistadd "Favorites" "{u}"')

    # Play Favorites starting at Dawn, then tap heart: Dawn keeps playing and queue stays intact.
    open_favorites(ui)
    ui.tap_row("Dawn")
    st = ui.wait(lambda s: s["title"] == "Dawn" and s["state"] == PLAY and s["fav"] == 1, what="Dawn playing")
    b = fav_button(ui)
    assert b.text == "♥"
    ui.tap(b.x, b.y)
    assert ui.wait_toast(st["toastn"])["toast"] == "Removed from favorites"
    assert mpd.playlist("Favorites") == [LEFT, LONG]
    assert mpd.queue_files() == [DAWN, LEFT, LONG]
    assert mpd.current()["file"] == DAWN
    assert mpd.status()["state"] == "play"
    assert fav_button(ui).text == "♡"

    # Re-add Dawn, then reorder queue (move Dawn down: Left, Dawn, Long Song) and unfavorite Dawn:
    # queue must remain untouched (Left must NOT be removed).
    n = ui.state()["toastn"]
    ui.tap(b.x, b.y)
    assert ui.wait_toast(n)["toast"] == "Added to favorites"
    assert mpd.playlist("Favorites") == [LEFT, LONG, DAWN]
    assert mpd.queue_files() == [DAWN, LEFT, LONG]

    ui.goto("queue")
    ui.hold_row("Dawn")
    ui.tap_row("Move down")
    until(lambda: mpd.queue_files() == [LEFT, DAWN, LONG], "Dawn moved down in queue")

    n = ui.state()["toastn"]
    ui.hold_row("Dawn")
    ui.tap_row("Remove from favorites")
    assert ui.wait_toast(n)["toast"] == "Removed from favorites"
    assert mpd.playlist("Favorites") == [LEFT, LONG]
    assert mpd.queue_files() == [LEFT, DAWN, LONG]

    # Sorting Favorites after diverging from the loaded queue must NOT resurrect Dawn from the queue
    open_favorites(ui)
    title_tap(ui)
    ui.tap_row("Sort…")
    ui.tap_row("Title, descending")
    until(lambda: tracks(ui) == ["Long Song", "Left"], "sorted Favorites without Dawn")
    assert mpd.playlist("Favorites") == [LONG, LEFT]
    assert mpd.queue_files() == [LEFT, DAWN, LONG]


@pytest.mark.stack(settings={"play.order": "seq"})
def test_favorites_play_order_shuffle_and_sort(ui, mpd):
    for u in (DAWN, MORNING, LEFT, LONG):
        mpd.cmd(f'playlistadd "Favorites" "{u}"')

    # Root hold menu: Add to queue
    ui.goto("library")
    ui.hold_row("Favorites")
    st = ui.state()
    assert (st["modalt"], ui.rows().texts()) == ("Favorites", VIEW_MENU)
    ui.tap_row("Add to queue")
    assert ui.wait_toast(st["toastn"])["toast"] == "Added 4 to queue"
    assert mpd.queue_files() == [DAWN, MORNING, LEFT, LONG]

    # Shuffle sets random=1 and starts at a random song (not always song 0)
    starts = set()
    for _ in range(12):
        ui.goto("library")
        ui.hold_row("Favorites")
        ui.tap_row("Shuffle")
        assert ui.state()["nav"] == "home>library>nowplaying"
        st = mpd.wait(lambda s: s["state"] == "play", what="playing shuffled Favorites")
        assert (st["random"], sorted(mpd.queue_files())) == ("1", sorted([DAWN, MORNING, LEFT, LONG]))
        starts.add(mpd.current()["file"])
        if len(starts) > 1:
            break
    assert len(starts) > 1, f"Shuffle always started on the same song: {starts}"

    # Play restores play.order (seq -> random=0) when pl.mode.Favorites is unset
    ui.back()
    ui.hold_row("Favorites")
    ui.tap_row("Play")
    assert ui.state()["nav"] == "home>library>nowplaying"
    st = mpd.wait(lambda s: s["state"] == "play" and s["random"] == "0", what="Play applied play.order=seq")
    assert (st["random"], st["repeat"]) == ("0", "1")
    assert mpd.queue_files() == [DAWN, MORNING, LEFT, LONG]
    assert mpd.current()["file"] == DAWN

    # Playlist title menu (Play, Sort…, Group by…) works on Favorites
    open_favorites(ui)
    title_tap(ui)
    assert ui.rows().texts() == ["Play", "Sort…", "Group by…"]
    ui.tap_row("Sort…")
    ui.tap_row("Title, descending")
    until(lambda: tracks(ui) == ["Morning Road", "Long Song", "Left", "Dawn"], "sorted Favorites")
    assert mpd.playlist("Favorites") == [MORNING, LONG, LEFT, DAWN]


def test_add_to_playlist_deduplicates_favorites_and_hides_self(ui, mpd):
    mpd.cmd(f'playlistadd "Favorites" "{DAWN}"')
    mpd.cmd(f'playlistadd "Other" "{LEFT}"')

    # Hold Favorites -> Add to playlist… must NOT offer Favorites as destination
    ui.goto("library")
    ui.hold_row("Favorites")
    ui.tap_row("Add to playlist…")
    assert "Favorites" not in ui.rows().texts()
    assert "Other" in ui.rows().texts()
    ui.back()

    # Hold already-favorited single song -> Add to playlist… -> Favorites adds 0 duplicates
    ui.tap_row("Songs")
    ui.hold_row("Dawn")
    ui.tap_row("Add to playlist…")
    n = ui.state()["toastn"]
    ui.tap_row("Favorites")
    assert ui.wait_toast(n)["toast"] == 'Added 0 to "Favorites"'
    assert mpd.playlist("Favorites") == [DAWN]

    # Hold album containing Dawn (already favorited) and 3 other tracks -> adds only the 3 new ones
    ui.back()
    ui.tap_row("Albums")
    ui.hold_row("First Light")
    ui.tap_row("Add to playlist…")
    n = ui.state()["toastn"]
    ui.tap_row("Favorites")
    assert ui.wait_toast(n)["toast"] == 'Added 3 to "Favorites"'
    assert len(mpd.playlist("Favorites")) == 4
    assert len(set(mpd.playlist("Favorites"))) == 4
    assert DAWN in mpd.playlist("Favorites") and MORNING in mpd.playlist("Favorites")


def test_favorites_pinned_first_even_with_saved_playlist_order(stack, ui, mpd):
    mpd.cmd(f'playlistadd "Rock" "{DAWN}"')
    mpd.cmd(f'playlistadd "Jazz" "{LEFT}"')

    # Reorder existing playlists so pl.order is saved without Favorites
    ui.goto("playlists")
    assert ui.rows().texts() == ["Jazz", "Rock"]
    ui.hold_row("Rock")
    ui.tap_row("Move up")
    assert ui.rows().texts() == ["Rock", "Jazz"]

    # Creating Favorites puts it first ahead of saved pl.order
    mpd.cmd(f'playlistadd "Favorites" "{LONG}"')
    until(lambda: ui.rows().texts() == ["Favorites", "Rock", "Jazz"], "Favorites pinned first")

    # Explicitly moving Favorites down persists its chosen position
    ui.hold_row("Favorites")
    ui.tap_row("Move down")
    assert ui.rows().texts() == ["Rock", "Favorites", "Jazz"]
    stack.restart_discui()
    ui = stack.ui
    ui.goto("playlists")
    assert ui.rows().texts() == ["Rock", "Favorites", "Jazz"]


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
def test_favorite_hash_prefixed_path(stack, ui, mpd):
    os.makedirs(f"{stack.music}/#1 Hits", exist_ok=True)
    shutil.copy(f"{stack.music}/{LONG}", f"{stack.music}/#1 Hits/01 Song.flac")
    mpd.cmd("update")
    until(lambda: mpd.status().get("updating_db") is None, "MPD db update")
    uri = "#1 Hits/01 Song.flac"
    mpd.cmd(f'add "{uri}"')
    mpd.cmd("play 0")

    ui.goto("nowplaying")
    st = ui.wait(lambda s: s["title"] == "Long Song" and s["state"] == PLAY, what="#1 Hits playing")
    b = fav_button(ui)
    assert b.text == "♡"
    ui.tap(b.x, b.y)
    assert ui.wait_toast(st["toastn"])["toast"] == "Added to favorites"
    assert ui.wait(lambda s: s["fav"] == 1 and s["favn"] == 1, what="#-prefixed track favorited")["fav"] == 1
    assert fav_button(ui).text == "♥"

    open_favorites(ui)
    assert tracks(ui) == ["Long Song"]

    # Sorting Favorites preserves the #-prefixed track (does not turn it into an M3U comment)
    mpd.cmd(f'playlistadd "Favorites" "{DAWN}"')
    until(lambda: len(tracks(ui)) == 2, "two favorites")
    title_tap(ui)
    ui.tap_row("Sort…")
    ui.tap_row("Title")
    until(lambda: tracks(ui) == ["Dawn", "Long Song"], "sorted Favorites kept #-prefixed track")

    # Copying Favorites via Add to playlist… preserves the #-prefixed track too
    mpd.cmd(f'playlistadd "Other" "{LEFT}"')
    ui.goto("library")
    ui.hold_row("Favorites")
    ui.tap_row("Add to playlist…")
    n = ui.state()["toastn"]
    ui.tap_row("Other")
    assert ui.wait_toast(n)["toast"] == 'Added 2 to "Other"'
    assert len(mpd.playlist("Other")) == 3

    open_favorites(ui)
    ui.tap_row("Long Song")
    st = ui.wait(lambda s: s["nav"].endswith("nowplaying") and s["state"] == PLAY, what="#-prefixed favorite plays")
    assert fav_button(ui).text == "♥"

    n = st["toastn"]
    b = fav_button(ui)
    ui.tap(b.x, b.y)
    assert ui.wait_toast(n)["toast"] == "Removed from favorites"
    assert mpd.playlist("Favorites") == [DAWN]
    assert ui.wait(lambda s: s["fav"] == 0 and s["favn"] == 1, what="#-prefixed track unfavorited")["fav"] == 0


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

    # Tapping heart removes it cleanly without stopping playback
    n = st["toastn"]
    b = fav_button(ui)
    ui.tap(b.x, b.y)
    assert ui.wait_toast(n)["toast"] == "Removed from favorites"
    assert mpd.playlist("Favorites") == []
    assert mpd.status()["state"] == "play"
