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


def test_empty_favorites_and_root_menu(ui, mpd):
    mpd.cmd(f'add "{LONG}"')
    mpd.cmd("play 0")
    mpd.wait(lambda s: s["state"] == "play", what="Long Song playing")
    song_id = mpd.status()["songid"]

    ui.goto("library")
    ui.hold_row("Favorites")
    st = ui.state()
    assert (st["modalt"], ui.rows().texts()) == ("Favorites", VIEW_MENU)
    ui.tap_row("Play")
    assert ui.wait_toast(st["toastn"])["toast"] == "No music here"
    assert mpd.queue_files() == [LONG]
    assert (mpd.status()["state"], mpd.status()["songid"]) == ("play", song_id)

    ui.tap_row("Favorites")
    st = ui.state()
    assert (st["nav"], st["view"], st["list"]) == ("home>library>playlist", "Favorites", 0)
    assert "No favorites yet" in ui.texts()

    # Title menu Play and Sort on an empty Favorites list must NOT clear the queue or stop music
    title_tap(ui)
    n = ui.state()["toastn"]
    ui.tap_row("Play")
    assert ui.wait_toast(n)["toast"] == "No music here"
    assert mpd.queue_files() == [LONG]
    assert (mpd.status()["state"], mpd.status()["songid"]) == ("play", song_id)

    title_tap(ui)
    n = ui.state()["toastn"]
    ui.tap_row("Sort…")
    assert ui.wait_toast(n)["toast"] == "No music here"
    assert mpd.queue_files() == [LONG]
    assert (mpd.status()["state"], mpd.status()["songid"]) == ("play", song_id)

    # An existing 0-byte Favorites.m3u in Playlists also must NOT clear the queue on Play or Shuffle
    mpd.cmd(f'playlistadd "Favorites" "{LEFT}"')
    mpd.cmd('playlistdelete "Favorites" 0')
    ui.goto("playlists")
    for action in ("Play", "Shuffle"):
        ui.hold_row("Favorites")
        n = ui.state()["toastn"]
        ui.tap_row(action)
        assert ui.wait_toast(n)["toast"] == "No music here"
        assert mpd.queue_files() == [LONG]
        assert (mpd.status()["state"], mpd.status()["songid"]) == ("play", song_id)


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


@pytest.mark.stack(copy_music=True)
def test_hash_prefixed_favorite_survives_remove_duplicates_and_move(stack, ui, mpd):
    os.makedirs(f"{stack.music}/#1 Hits", exist_ok=True)
    shutil.copy(f"{stack.music}/{MORNING}", f"{stack.music}/#1 Hits/01 Song.flac")
    mpd.cmd("update")
    until(lambda: mpd.status().get("updating_db") is None, "MPD db update")
    hash_uri = "#1 Hits/01 Song.flac"

    # Favorite #1 Hits/01 Song.flac via heart so it is written with an absolute path
    mpd.cmd(f'add "{hash_uri}"')
    mpd.cmd(f'add "{DAWN}"')
    mpd.cmd("play 0")
    ui.goto("nowplaying")
    st = ui.wait(lambda s: s["title"] == "Morning Road" and s["state"] == PLAY, what="#1 Hits playing")
    b = fav_button(ui)
    ui.tap(b.x, b.y)
    assert ui.wait_toast(st["toastn"])["toast"] == "Added to favorites"

    # Case 1: Favorites has [#1 Hits, Dawn]. Unfavorite Dawn via heart -> #1 Hits must survive.
    mpd.cmd(f'playlistadd "Favorites" "{DAWN}"')
    mpd.cmd("next")
    st = ui.wait(lambda s: s["title"] == "Dawn" and s["fav"] == 1 and s["favn"] == 2, what="Dawn playing and favorited")
    b = fav_button(ui)
    ui.tap(b.x, b.y)
    assert ui.wait_toast(st["toastn"])["toast"] == "Removed from favorites"
    assert mpd.playlist("Favorites") == [hash_uri]

    # Case 2: Favorites has [#1 Hits, Dawn, Long Song, Dawn]. Unfavorite Dawn -> [#1 Hits, Long Song].
    for u in (DAWN, LONG, DAWN):
        mpd.cmd(f'playlistadd "Favorites" "{u}"')
    ui.wait(lambda s: s["fav"] == 1 and s["favn"] == 4, what="four favorites with duplicates")
    n = ui.state()["toastn"]
    b = fav_button(ui)
    ui.tap(b.x, b.y)
    assert ui.wait_toast(n)["toast"] == "Removed from favorites"
    assert mpd.playlist("Favorites") == [hash_uri, LONG]

    # Case 3: Move down, Move up, and Remove on Favorites screen must keep #1 Hits intact
    mpd.cmd(f'playlistadd "Favorites" "{DAWN}"')
    open_favorites(ui)
    until(lambda: tracks(ui) == ["Morning Road", "Long Song", "Dawn"], "three favorites shown")

    ui.hold_row("Morning Road")
    ui.tap_row("Move down")
    until(lambda: tracks(ui) == ["Long Song", "Morning Road", "Dawn"], "moved #-prefixed song down")
    assert mpd.playlist("Favorites") == [LONG, hash_uri, DAWN]

    ui.hold_row("Morning Road")
    ui.tap_row("Move up")
    until(lambda: tracks(ui) == ["Morning Road", "Long Song", "Dawn"], "moved #-prefixed song up")
    assert mpd.playlist("Favorites") == [hash_uri, LONG, DAWN]

    ui.hold_row("Dawn")
    ui.tap_row("Remove")
    until(lambda: tracks(ui) == ["Morning Road", "Long Song"], "removed Dawn on Favorites screen")
    assert mpd.playlist("Favorites") == [hash_uri, LONG]


def test_tap_current_song_in_favorites_continues_after_heart_toggle(ui, mpd):
    for u in (LONG, DAWN):
        mpd.cmd(f'playlistadd "Favorites" "{u}"')

    open_favorites(ui)
    ui.tap_row("Long Song")
    st = ui.wait(lambda s: s["title"] == "Long Song" and s["state"] == PLAY and s["fav"] == 1, what="Long Song playing")
    mpd.cmd("seekcur 5")
    song_id = mpd.status()["songid"]
    queue_before = mpd.queue_files()

    # Tap heart twice (unfavorite then re-favorite): queue origin is cleared, playback continues
    b = fav_button(ui)
    ui.tap(b.x, b.y)
    assert ui.wait_toast(st["toastn"])["toast"] == "Removed from favorites"
    n = ui.state()["toastn"]
    ui.tap(b.x, b.y)
    assert ui.wait_toast(n)["toast"] == "Added to favorites"

    # Open Favorites: Long Song must still be highlighted as current and tapping must NOT restart from 0:00
    open_favorites(ui)
    until(lambda: [r.text for r in ui.rows().items if r.active] == ["Long Song"], "Long Song marked current")
    ui.tap_row("Long Song")
    ui.wait(lambda s: s["nav"].endswith("nowplaying"), what="opened now playing")
    cur = mpd.status()
    assert cur["songid"] == song_id
    assert float(cur["elapsed"]) >= 4.0
    assert mpd.queue_files() == queue_before

    # When paused, tapping the current song in Favorites resumes without restarting
    mpd.cmd("pause 1")
    ui.wait(lambda s: s["state"] == 3, what="paused in UI")
    open_favorites(ui)
    ui.tap_row("Long Song")
    ui.wait(lambda s: s["nav"].endswith("nowplaying") and s["state"] == PLAY, what="resumed from Favorites")
    cur = mpd.status()
    assert cur["songid"] == song_id
    assert float(cur["elapsed"]) >= 4.0


def test_folders_add_to_playlist_deduplicates_favorites(stack, ui, mpd):
    mpd.cmd(f'playlistadd "Favorites" "{DAWN}"')

    ui.folder(f"{stack.music}/Alpha Band")
    ui.holdt("First Light")
    ui.tap_row("Add to playlist…")
    n = ui.state()["toastn"]
    ui.tap_row("Favorites")
    assert ui.wait_toast(n)["toast"] == 'Added 3 to "Favorites"'
    assert len(mpd.playlist("Favorites")) == 4
    assert len(set(mpd.playlist("Favorites"))) == 4


@pytest.mark.stack(copy_music=True)
def test_unscanned_favorite_recognized_after_scan(stack, ui, mpd):
    os.makedirs(f"{stack.music}/Unscanned", exist_ok=True)
    shutil.copy(f"{stack.music}/{LONG}", f"{stack.music}/Unscanned/Fresh.flac")

    ui.folder(f"{stack.music}/Unscanned")
    n = ui.state()["toastn"]
    ui.holdt("Fresh.flac")
    ui.tap_row("Add to favorites")
    assert ui.wait_toast(n)["toast"] == "Added to favorites"

    # Scan into MPD DB, then play the scanned DB URI
    mpd.cmd("update")
    until(lambda: mpd.status().get("updating_db") is None, "MPD db update")
    mpd.cmd('add "Unscanned/Fresh.flac"')
    mpd.cmd("play 0")
    mpd.cmd("seekcur 5")
    song_id = mpd.status()["songid"]

    ui.goto("nowplaying")
    ui.wait(lambda s: s["title"] == "Long Song" and s["fav"] == 1, what="scanned song still recognized as favorite")
    assert fav_button(ui).text == "♥"

    # Favorites screen highlights it as current and tapping continues playback
    open_favorites(ui)
    until(lambda: [r.text for r in ui.rows().items if r.active] == ["Long Song"], "scanned song active in Favorites")
    ui.tap_row("Long Song")
    ui.wait(lambda s: s["nav"].endswith("nowplaying"), what="opened now playing")
    cur = mpd.status()
    assert cur["songid"] == song_id
    assert float(cur["elapsed"]) >= 4.0

    # Copying Favorites via Add to playlist… preserves /run/sdfile/... entries
    mpd.cmd(f'playlistadd "Copy" "{DAWN}"')
    ui.goto("library")
    ui.hold_row("Favorites")
    ui.tap_row("Add to playlist…")
    n = ui.state()["toastn"]
    ui.tap_row("Copy")
    assert ui.wait_toast(n)["toast"] == 'Added 1 to "Copy"'
    assert len(mpd.playlist("Copy")) == 2


def test_queue_edit_and_unfavorite_detach_loaded_favorites(ui, mpd):
    for u in (DAWN, LEFT, LONG):
        mpd.cmd(f'playlistadd "Favorites" "{u}"')

    # Play Favorites, then edit queue WITHOUT tapping heart first:
    # Favorites must NOT be overwritten by the diverged queue on Sort,
    # and removing from Favorites must NOT delete the wrong song from Queue.
    open_favorites(ui)
    ui.tap_row("Dawn")
    ui.wait(lambda s: s["title"] == "Dawn" and s["state"] == PLAY, what="Dawn playing")

    ui.goto("queue")
    assert [t.text for t in ui.targets() if t.y < 70] == ["Favorites"]
    ui.hold_row("Dawn")
    ui.tap_row("Move down")
    until(lambda: mpd.queue_files() == [LEFT, DAWN, LONG], "Dawn moved down in queue")
    until(lambda: [t.text for t in ui.targets() if t.y < 70] == ["Queue"], "Queue header detached after move")

    open_favorites(ui)
    ui.hold_row("Dawn")
    ui.tap_row("Remove")
    until(lambda: mpd.playlist("Favorites") == [LEFT, LONG], "Dawn removed from Favorites")
    assert mpd.queue_files() == [LEFT, DAWN, LONG]

    title_tap(ui)
    ui.tap_row("Sort…")
    ui.tap_row("Title, descending")
    until(lambda: mpd.playlist("Favorites") == [LONG, LEFT], "sorted Favorites without resurrecting Dawn")
    assert mpd.queue_files() == [LEFT, DAWN, LONG]

    # Reload Favorites, open Queue, and unfavorite directly from Queue:
    # Queue header must switch from "Favorites" back to "Queue" immediately.
    open_favorites(ui)
    ui.hold_row("Long Song")
    ui.tap_row("Play from here")
    ui.wait(lambda s: s["title"] == "Long Song" and s["state"] == PLAY, what="Long Song playing")
    ui.goto("queue")
    assert [t.text for t in ui.targets() if t.y < 70] == ["Favorites"]
    n = ui.state()["toastn"]
    ui.hold_row("Long Song")
    ui.tap_row("Remove from favorites")
    assert ui.wait_toast(n)["toast"] == "Removed from favorites"
    until(lambda: [t.text for t in ui.targets() if t.y < 70] == ["Queue"], "Queue header updated after unfavorite")

    # External MPD edit to loaded Favorites detaches origin so Sort does not wipe the external add
    open_favorites(ui)
    ui.hold_row("Left")
    ui.tap_row("Play from here")
    ui.wait(lambda s: s["title"] == "Left" and s["state"] == PLAY, what="Left playing")
    mpd.cmd(f'playlistadd "Favorites" "{DAWN}"')
    open_favorites(ui)
    until(lambda: tracks(ui) == ["Left", "Dawn"], "external add visible")
    title_tap(ui)
    ui.tap_row("Sort…")
    ui.tap_row("Title")
    until(lambda: mpd.playlist("Favorites") == [DAWN, LEFT], "Sort preserved externally added track")


def test_external_m3u_bom_and_comments_remove_exact_track(stack, ui, mpd):
    pl_path = stack.path("data", "mpd", "playlists", "Favorites.m3u")
    os.makedirs(os.path.dirname(pl_path), exist_ok=True)
    with open(pl_path, "wb") as f:
        f.write(f"\ufeff  #EXTM3U\n   \n  #comment\n{DAWN}\n{LEFT}\n{LONG}".encode())

    open_favorites(ui)
    until(lambda: tracks(ui) == ["Dawn", "Left", "Long Song"], "parsed external M3U")
    ui.hold_row("Dawn")
    ui.tap_row("Remove")
    until(lambda: tracks(ui) == ["Left", "Long Song"], "removed exact track despite BOM/comments")
    assert mpd.playlist("Favorites") == [LEFT, LONG]


@pytest.mark.stack(settings={"play.through_folders": "1", "play.order": "seq"})
def test_play_through_folders_survives_queue_edit(stack, ui, mpd):
    ui.folder(f"{stack.music}/Alpha Band/First Light")
    ui.tapt("01 Dawn.flac")
    mpd.wait(lambda s: s["state"] == "play", what="Dawn playing")
    before = len(mpd.queue_files())
    assert before == 4

    # Edit the queue while playing a folder: folder origin must survive so playing the last song still extends.
    ui.goto("queue")
    ui.hold_row("Morning Road")
    ui.tap_row("Remove")
    until(lambda: len(mpd.queue_files()) == 3, "removed Morning Road from queue")
    ui.tap_row("Dusk")
    until(lambda: len(mpd.queue_files()) > 3, "next folder appended after queue edit")


def test_tap_current_song_in_other_playlist_continues_after_queue_edit(ui, mpd):
    for u in (LONG, DAWN):
        mpd.cmd(f'playlistadd "Mix" "{u}"')

    ui.goto("playlists")
    ui.tap_row("Mix")
    ui.tap_row("Long Song")
    ui.wait(lambda s: s["title"] == "Long Song" and s["state"] == PLAY, what="Long Song playing")
    mpd.cmd("seekcur 5")
    song_id = mpd.status()["songid"]

    # Add another song to the queue, then open Mix and tap the currently playing song.
    mpd.cmd(f'add "{LEFT}"')
    queue_before = mpd.queue_files()
    ui.goto("playlists")
    ui.tap_row("Mix")
    until(lambda: [r.text for r in ui.rows().items if r.active] == ["Long Song"], "Long Song marked current in Mix")
    ui.tap_row("Long Song")
    ui.wait(lambda s: s["nav"].endswith("nowplaying"), what="opened now playing")
    cur = mpd.status()
    assert cur["songid"] == song_id
    assert float(cur["elapsed"]) >= 4.0
    assert mpd.queue_files() == queue_before


@pytest.mark.stack(copy_music=True)
def test_heart_on_mpdignored_file_from_folders_plays_in_favorites(stack, ui, mpd):
    ign = f"{stack.music}/Ignored"
    os.makedirs(ign, exist_ok=True)
    with open(f"{ign}/.mpdignore", "w") as f:
        f.write("*\n")
    shutil.copy(f"{stack.music}/{LONG}", f"{ign}/01.flac")
    mpd.cmd("update")
    until(lambda: mpd.status().get("updating_db") is None, "MPD db update")

    # Play the ignored file from Folders, then tap the heart on Now playing.
    ui.folder(ign)
    ui.tapt("01.flac")
    st = ui.wait(lambda s: s["nav"].endswith("nowplaying") and s["state"] == PLAY, what="ignored file playing")
    b = fav_button(ui)
    assert b.text == "♡"
    ui.tap(b.x, b.y)
    assert ui.wait_toast(st["toastn"])["toast"] == "Added to favorites"
    assert ui.wait(lambda s: s["fav"] == 1 and s["favn"] == 1, what="ignored file favorited")["fav"] == 1
    assert fav_button(ui).text == "♥"

    # Clear queue and play from Favorites: MPD must actually play the file (not skip it).
    mpd.cmd("clear")
    open_favorites(ui)
    ui.tap_row("Long Song")
    st = ui.wait(lambda s: s["nav"].endswith("nowplaying") and s["state"] == PLAY, what="ignored favorite plays")
    assert mpd.status()["state"] == "play"
    assert fav_button(ui).text == "♥"


@pytest.mark.stack(copy_music=True)
def test_favorite_leading_space_path(stack, ui, mpd):
    os.makedirs(f"{stack.music}/ Live", exist_ok=True)
    shutil.copy(f"{stack.music}/{LONG}", f"{stack.music}/ Live/01.flac")
    mpd.cmd("update")
    until(lambda: mpd.status().get("updating_db") is None, "MPD db update")

    uri = " Live/01.flac"
    mpd.cmd(f'add "{uri}"')
    mpd.cmd("play 0")
    ui.goto("nowplaying")
    st = ui.wait(lambda s: s["title"] == "Long Song" and s["state"] == PLAY, what="leading-space track playing")
    b = fav_button(ui)
    assert b.text == "♡"
    ui.tap(b.x, b.y)
    assert ui.wait_toast(st["toastn"])["toast"] == "Added to favorites"
    assert ui.wait(lambda s: s["fav"] == 1 and s["favn"] == 1, what="leading-space track favorited")["fav"] == 1
    assert fav_button(ui).text == "♥"

    # Sorting and removing another favorite must preserve the leading-space track.
    mpd.cmd(f'playlistadd "Favorites" "{DAWN}"')
    open_favorites(ui)
    until(lambda: tracks(ui) == ["Long Song", "Dawn"], "both favorites listed")
    title_tap(ui)
    ui.tap_row("Sort…")
    ui.tap_row("Title")
    until(lambda: tracks(ui) == ["Dawn", "Long Song"], "sorted with leading-space track intact")
    ui.hold_row("Dawn")
    ui.tap_row("Remove")
    until(lambda: tracks(ui) == ["Long Song"], "leading-space track survived Remove")
    assert mpd.playlist("Favorites") == [uri]

    # Tapping heart again unfavorites cleanly instead of duplicating.
    ui.goto("nowplaying")
    n = ui.state()["toastn"]
    b = fav_button(ui)
    assert b.text == "♥"
    ui.tap(b.x, b.y)
    assert ui.wait_toast(n)["toast"] == "Removed from favorites"
    assert mpd.playlist("Favorites") == []
    assert ui.wait(lambda s: s["fav"] == 0 and s["favn"] == 0, what="leading-space track removed")["fav"] == 0
