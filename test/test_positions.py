import os
import time

import pytest

from harness.clients import MpdError
from harness.media import tone
from harness.stack import Stack, build_database
from harness.util import until

pytestmark = pytest.mark.sys

# Lowercase "audiobooks" on purpose: detection must be case-insensitive.
BOOK = "audiobooks/Test Book/01 Chapter.flac"
PODCAST = "Podcasts/Some Show/01 Episode.flac"
MUSIC = "Some Band/Some Album/01 Song.flac"


def elapsed(s):
    return float(s.get("elapsed", 0) or 0)


@pytest.fixture(scope="module")
def pos_media(tmp_path_factory):
    root = str(tmp_path_factory.mktemp("pos-media"))
    tone(
        os.path.join(root, BOOK),
        seconds=40,
        tags={"title": "Chapter", "artist": "Author", "album": "Test Book"},
    )
    tone(
        os.path.join(root, PODCAST),
        seconds=40,
        tags={"title": "Episode", "artist": "Host", "album": "Some Show"},
    )
    tone(
        os.path.join(root, MUSIC),
        seconds=40,
        tags={"title": "Song", "artist": "Some Band", "album": "Some Album"},
    )
    cache = str(tmp_path_factory.mktemp("pos-cache"))
    return root, build_database(root, cache)


@pytest.fixture
def pos_stack(pos_media, artifacts):
    music, db = pos_media
    stack = Stack(music, db, artifacts, discui=False).start()
    yield stack
    errors = stack.health()
    errors += [e for e in stack.stop() if e not in errors]
    assert not errors, "\n".join(errors)


def play(mpd, path):
    mpd.cmd("clear")
    mpd.cmd(f'add "{path}"')
    mpd.cmd("play 0")
    return mpd.wait(lambda s: s["state"] == "play", what="playing")


def seek(mpd, sec):
    """MPD refuses seekcur until the decoder has opened the file."""
    for _ in range(50):
        try:
            return mpd.cmd(f"seekcur {sec}")
        except MpdError:
            time.sleep(0.05)
    raise MpdError(f"seekcur {sec}: decoder never became ready")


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


def test_audiobook_position_restored_after_switch(pos_stack):
    mpd = pos_stack.mpd
    play(mpd, BOOK)
    seek(mpd, 12)
    mpd.wait(lambda s: elapsed(s) >= 11, what="book at ~12s")
    mpd.cmd("pause 1")
    mpd.wait(lambda s: s["state"] == "pause", what="paused")
    until(lambda: saved_pos(pos_stack, BOOK) >= 11, "book position saved", timeout=20)

    play(mpd, MUSIC)
    play(mpd, BOOK)
    s = mpd.wait(lambda s: elapsed(s) >= 10, timeout=10, what="book position restored")
    assert elapsed(s) <= 20


def test_music_position_not_restored(pos_stack):
    mpd = pos_stack.mpd
    play(mpd, MUSIC)
    seek(mpd, 8)
    mpd.wait(lambda s: elapsed(s) >= 7, what="music at ~8s")
    mpd.cmd("pause 1")
    mpd.wait(lambda s: s["state"] == "pause", what="paused")

    play(mpd, BOOK)
    play(mpd, MUSIC)
    time.sleep(1.5)
    assert elapsed(mpd.status()) < 5


def test_positions_file_capped(pos_media, artifacts):
    music, db = pos_media
    seed = ["#v1 card=0"] + [
        f"100\t{i}\taudiobooks/Old Book/chapter-{i:03d}.flac" for i in range(600)
    ]
    stack = Stack(
        music,
        db,
        artifacts,
        discui=False,
        files={"data/positions": "\n".join(seed) + "\n"},
    ).start()
    try:
        mpd = stack.mpd
        play(mpd, BOOK)
        seek(mpd, 12)
        mpd.wait(lambda s: elapsed(s) >= 11, what="book at ~12s")
        mpd.cmd("pause 1")
        until(lambda: saved_pos(stack, BOOK) >= 11, "positions flushed", timeout=25)
        text = positions_text(stack)
        lines = [ln for ln in text.splitlines() if ln and not ln.startswith("#")]
        assert len(lines) <= 512
        assert "chapter-599" in text
        assert "chapter-000" not in text
        assert saved_pos(stack, BOOK) >= 11
    finally:
        errors = stack.health()
        errors += [e for e in stack.stop() if e not in errors]
        assert not errors, "\n".join(errors)


def test_stop_without_pause_saves_position(pos_stack):
    mpd = pos_stack.mpd
    play(mpd, BOOK)
    mpd.wait(lambda s: elapsed(s) >= 11, timeout=15, what="book past 11s")
    mpd.cmd("stop")
    until(lambda: saved_pos(pos_stack, BOOK) >= 11, "stop position saved", timeout=20)


def test_track_change_saves_calculated_position(pos_stack):
    mpd = pos_stack.mpd
    play(mpd, BOOK)
    mpd.wait(lambda s: elapsed(s) >= 11, timeout=15, what="book past 11s")
    play(mpd, MUSIC)
    until(lambda: saved_pos(pos_stack, BOOK) >= 11, "track change position saved", timeout=20)
    assert saved_pos(pos_stack, MUSIC) == 0


def test_file_uri_outside_database_saves_position(pos_stack):
    stack = pos_stack
    mpd = stack.mpd
    rel = "audiobooks/Unscanned/01 New.flac"
    tone(os.path.join(stack.music, rel), seconds=40,
         tags={"title": "New", "artist": "A", "album": "B"})
    link = os.path.join(stack.run, "sdfile")
    if not os.path.exists(link):
        os.symlink(stack.music, link)
    mpd.cmd("clear")
    mpd.cmd(f'add "file://{link}/{rel}"')
    mpd.cmd("play 0")
    mpd.wait(lambda s: s["state"] == "play", what="playing")
    seek(mpd, 12)
    mpd.wait(lambda s: elapsed(s) >= 11, what="at ~12s")
    mpd.cmd("pause 1")
    mpd.wait(lambda s: s["state"] == "pause", what="paused")
    until(lambda: saved_pos(stack, rel) >= 11, "file:// position saved", timeout=20)


def test_power_off_saves_calculated_position(pos_media, artifacts):
    music, db = pos_media
    stack = Stack(music, db, artifacts, discui=False).start()
    try:
        stack.expect_exit["discsys"] = True
        mpd = stack.mpd
        play(mpd, BOOK)
        mpd.wait(lambda s: elapsed(s) >= 11, timeout=15, what="book past 11s")
        stack.sys.cmd("poweroff")
        until(lambda: saved_pos(stack, BOOK) >= 11, "position saved on power off", timeout=20)
        p = stack.procs["discsys"].p
        until(lambda: p.poll() is not None, "discsys exited", timeout=10)
    finally:
        errors = stack.health()
        errors += [e for e in stack.stop() if e not in errors]
        assert not errors, "\n".join(errors)


@pytest.mark.parametrize("resume", ["song", "off"])
def test_power_off_keeps_position_when_not_playing(pos_media, artifacts, resume):
    music, db = pos_media
    stack = Stack(music, db, artifacts, discui=False).start()
    try:
        stack.expect_exit["discsys"] = True
        mpd = stack.mpd
        play(mpd, BOOK)
        seek(mpd, 12)
        mpd.wait(lambda s: elapsed(s) >= 11, what="book at ~12s")
        mpd.cmd("pause 1")
        mpd.wait(lambda s: s["state"] == "pause", what="paused")
        until(lambda: saved_pos(stack, BOOK) >= 11, "book position saved", timeout=20)

        # A restart with play.resume song or off (a boot: the flag does not
        # exist yet) leaves the track paused at 0 or stopped: a power-off now
        # must not store the 0 and delete the saved position.
        stack.sys.set("play.resume", resume)
        flag = os.path.join(stack.run, "discsys.resumed")
        if os.path.exists(flag):
            os.unlink(flag)
        stack.restart_discsys()
        if resume == "song":
            mpd.wait(lambda s: s["state"] == "pause" and elapsed(s) < 1, what="track back at 0")
        else:
            mpd.wait(lambda s: s["state"] == "stop", what="stopped")
        stack.expect_exit["discsys"] = True
        stack.sys.cmd("poweroff")
        p = stack.procs["discsys"].p
        until(lambda: p.poll() is not None, "discsys exited", timeout=10)
        assert saved_pos(stack, BOOK) >= 11
    finally:
        errors = stack.health()
        errors += [e for e in stack.stop() if e not in errors]
        assert not errors, "\n".join(errors)
