import os
import time

import pytest

from harness.media import tone
from harness.stack import Stack, build_database
from harness.util import until

pytestmark = pytest.mark.sys

# Standard names at the card root (mixed case on purpose: detection must be
# case-insensitive and keep the on-disk spelling).
BOOK = "Audiobooks/Test Book/01 Chapter.flac"
PODCAST = "Podcasts/Some Show/01 Episode.flac"
MUSIC = "Some Band/Some Album/01 Song.flac"

# A folder with a non-standard name, only visible after the user marks it.
NESTED = "Media/Books/Test Book/01 Chapter.flac"


def elapsed(s):
    return float(s.get("elapsed", 0) or 0)


@pytest.fixture
def stack(request, tmp_path_factory, artifacts):
    root = str(tmp_path_factory.mktemp(f"{request.param}-media"))
    if request.param == "std":
        tracks = [
            (BOOK, {"title": "Chapter", "artist": "Author", "album": "Test Book"}),
            (PODCAST, {"title": "Episode", "artist": "Host", "album": "Some Show"}),
            (MUSIC, {"title": "Song", "artist": "Some Band", "album": "Some Album"}),
        ]
    else:
        tracks = [
            (NESTED, {"title": "Chapter", "artist": "Author", "album": "Test Book"}),
            (MUSIC, {"title": "Song", "artist": "Some Band", "album": "Some Album"}),
        ]
    for path, tags in tracks:
        tone(os.path.join(root, path), seconds=40, tags=tags)
    cache = root + "-cache"
    os.makedirs(cache)
    db = build_database(root, cache)
    s = Stack(root, db, artifacts, discui=False).start()
    yield s
    errors = s.health()
    errors += [e for e in s.stop() if e not in errors]
    assert not errors, "\n".join(errors)


def play(mpd, path):
    mpd.cmd("clear")
    mpd.cmd(f'add "{path}"')
    mpd.cmd("play 0")
    return mpd.wait(lambda s: s["state"] == "play", what="playing")


def positions_text(stack):
    path = os.path.join(stack.data, "positions")
    if not os.path.exists(path):
        return ""
    with open(path) as f:
        return f.read()


def saved_pos(stack, uri):
    for line in positions_text(stack).splitlines():
        parts = line.split("\t")
        if len(parts) == 3 and parts[2] == uri:
            return int(parts[0])
    return 0


@pytest.mark.parametrize("stack", ["std"], indirect=True)
def test_standard_folders_with_default_names(stack):
    # No setting written: the standard names at the card root match.
    assert stack.sys.get("lib.audiobooks_dir") == ""
    assert stack.sys.get("lib.podcasts_dir") == ""

    mpd = stack.mpd
    play(mpd, BOOK)
    mpd.cmd("seekcur 12")
    mpd.wait(lambda s: elapsed(s) >= 11, what="book at ~12s")
    mpd.cmd("pause 1")
    mpd.wait(lambda s: s["state"] == "pause", what="paused")
    until(lambda: saved_pos(stack, BOOK) >= 11, "book position saved", timeout=20)


@pytest.mark.parametrize("stack", ["plain"], indirect=True)
def test_marked_folder_saves_positions(stack):
    assert stack.sys.get("lib.audiobooks_dir") == ""
    stack.sys.set("lib.audiobooks_dir", "Media/Books")

    mpd = stack.mpd
    play(mpd, NESTED)
    mpd.cmd("seekcur 12")
    mpd.wait(lambda s: elapsed(s) >= 11, what="book at ~12s")
    mpd.cmd("pause 1")
    mpd.wait(lambda s: s["state"] == "pause", what="paused")
    until(
        lambda: saved_pos(stack, NESTED) >= 11,
        "marked folder position saved",
        timeout=20,
    )

    play(mpd, MUSIC)
    mpd.cmd("seekcur 8")
    mpd.wait(lambda s: elapsed(s) >= 7, what="music at ~8s")
    mpd.cmd("pause 1")
    mpd.wait(lambda s: s["state"] == "pause", what="paused")
    time.sleep(1.5)
    assert saved_pos(stack, MUSIC) == 0


@pytest.mark.parametrize("stack", ["plain"], indirect=True)
def test_cleared_folder_stops_saving(stack):
    stack.sys.set("lib.audiobooks_dir", "Media/Books")
    stack.sys.set("lib.audiobooks_dir", "none")

    mpd = stack.mpd
    play(mpd, NESTED)
    mpd.cmd("seekcur 12")
    mpd.wait(lambda s: elapsed(s) >= 11, what="book at ~12s")
    mpd.cmd("pause 1")
    mpd.wait(lambda s: s["state"] == "pause", what="paused")
    time.sleep(1.5)
    assert saved_pos(stack, NESTED) == 0


@pytest.mark.parametrize("stack", ["std"], indirect=True)
def test_none_disables_standard_folder(stack):
    # Explicit clear beats the built-in name fallback and auto-detection.
    stack.sys.set("lib.audiobooks_dir", "none")
    assert stack.sys.get("lib.audiobooks_dir") == "none"

    mpd = stack.mpd
    play(mpd, BOOK)
    mpd.cmd("seekcur 12")
    mpd.wait(lambda s: elapsed(s) >= 11, what="book at ~12s")
    mpd.cmd("pause 1")
    mpd.wait(lambda s: s["state"] == "pause", what="paused")
    time.sleep(1.5)
    assert saved_pos(stack, BOOK) == 0


@pytest.mark.parametrize("stack", ["std"], indirect=True)
def test_cleared_folder_does_not_restore(stack):
    mpd = stack.mpd
    play(mpd, BOOK)
    mpd.cmd("seekcur 12")
    mpd.wait(lambda s: elapsed(s) >= 11, what="book at ~12s")
    mpd.cmd("pause 1")
    mpd.wait(lambda s: s["state"] == "pause", what="paused")
    until(lambda: saved_pos(stack, BOOK) >= 11, "book position saved", timeout=20)

    # Once the folder is cleared the track is music: do not restore the old
    # position.
    stack.sys.set("lib.audiobooks_dir", "none")
    play(mpd, BOOK)
    time.sleep(2)
    assert elapsed(mpd.status()) < 6
