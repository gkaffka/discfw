#!/usr/bin/env python3
"""Timing stress runs for the playback event code.

The race fixes from the reviews need more than one run to show up: a play
followed by a skip, a stop or a restore within a few milliseconds. These
scenarios repeat with random short delays and check the invariants after
every run. They depend on timing, so they are not part of the CI pytest
suite (the file name does not match test_*.py).

Usage:
    scripts/host-stress [--container] [--iterations N] [--seed S] [SCENARIO...]
or inside the host image:
    cd test && python3 stress.py [--iterations N] [--seed S] [SCENARIO...]

Scenarios:
    play_skip      Play, then skip within 0-5 ms.
    restore_skip   Resume a saved book position, then skip within 0-5 ms: the
                   async seek must not jump back to the old song.
    restore_stop   Stop, play (arms the async restore seek), then stop within
                   2-5 ms: the seek must not start playback again.
"""

import argparse
import os
import random
import shutil
import sys
import tempfile
import time

from harness.clients import MpdError
from harness.media import tone
from harness.stack import Stack, build_database

BOOK = "audiobooks/Test Book/01 Chapter.flac"
MUSIC = "Some Band/Some Album/01 Song.flac"
SETTLE_S = 0.3


def elapsed(s):
    return float(s.get("elapsed", 0) or 0)


def seek(mpd, sec):
    """MPD refuses seekcur until the decoder has opened the file."""
    for _ in range(50):
        try:
            return mpd.cmd(f"seekcur {sec}")
        except MpdError:
            time.sleep(0.05)
    raise MpdError(f"seekcur {sec}: decoder never became ready")


def save_book_position(mpd):
    """Play the book, seek to 12 s and pause: the position is saved in memory."""
    mpd.cmd("clear")
    mpd.cmd(f'add "{BOOK}"')
    mpd.cmd("play 0")
    mpd.wait(lambda s: s["state"] == "play", what="playing")
    seek(mpd, 12)
    mpd.wait(lambda s: elapsed(s) >= 11, what="book at ~12s")
    mpd.cmd("pause 1")
    mpd.wait(lambda s: s["state"] == "pause", what="paused")


def check_stopped(mpd, what):
    """Playback must stay stopped: an async seek or a restore must not start it."""
    end = time.monotonic() + SETTLE_S
    while time.monotonic() < end:
        st = mpd.status()
        if st["state"] != "stop":
            raise AssertionError(f"{what}: MPD is {st['state']} after stop: {st}")
        time.sleep(0.02)


def scenario_play_skip(stack, rng, iters, progress):
    mpd = stack.mpd
    for i in range(iters):
        mpd.cmd("clear")
        mpd.cmd(f'add "{BOOK}"')
        mpd.cmd(f'add "{MUSIC}"')
        mpd.cmd("play 0")
        time.sleep(rng.uniform(0.0, 0.005))
        mpd.cmd("next")
        mpd.wait(
            lambda s: s["state"] == "play" and s.get("song") == "1",
            timeout=10,
            what=f"run {i}: skipped to the music track",
        )
        progress(i, iters)


def scenario_restore_skip(stack, rng, iters, progress):
    mpd = stack.mpd
    save_book_position(mpd)
    for i in range(iters):
        mpd.cmd("clear")
        mpd.cmd(f'add "{BOOK}"')
        mpd.cmd(f'add "{MUSIC}"')
        mpd.cmd("play 0")
        time.sleep(rng.uniform(0.0, 0.005))
        mpd.cmd("next")
        mpd.wait(
            lambda s: s["state"] == "play" and s.get("song") == "1",
            timeout=10,
            what=f"run {i}: skipped to the music track",
        )
        # The restore seek belongs to the book: it must not jump back to it.
        end = time.monotonic() + SETTLE_S
        while time.monotonic() < end:
            st = mpd.status()
            if st["state"] != "play" or st.get("song") != "1":
                raise AssertionError(
                    f"run {i}: jumped back to the book after the skip: {st}"
                )
            time.sleep(0.02)
        progress(i, iters)


def scenario_restore_stop(stack, rng, iters, progress):
    mpd = stack.mpd
    for i in range(iters):
        save_book_position(mpd)
        mpd.cmd("stop")
        mpd.wait(lambda s: s["state"] == "stop", what="stopped")
        # Stop then play of the same song arms the async restore seek.
        mpd.cmd("play 0")
        time.sleep(rng.uniform(0.002, 0.005))
        mpd.cmd("stop")
        check_stopped(mpd, f"run {i}")
        progress(i, iters)


SCENARIOS = {
    "play_skip": scenario_play_skip,
    "restore_skip": scenario_restore_skip,
    "restore_stop": scenario_restore_stop,
}


def make_media(root):
    music = os.path.join(root, "music")
    tone(
        os.path.join(music, BOOK),
        seconds=40,
        tags={"title": "Chapter", "artist": "Author", "album": "Test Book"},
    )
    tone(
        os.path.join(music, MUSIC),
        seconds=40,
        tags={"title": "Song", "artist": "Some Band", "album": "Some Album"},
    )
    cache = os.path.join(root, "cache")
    os.makedirs(cache)
    return music, build_database(music, cache)


def run(name, fn, music, db, artifacts, iters, rng):
    stack = Stack(music, db, os.path.join(artifacts, name), discui=False).start()
    seen = [0]

    def progress(i, n):
        seen[0] = i + 1
        step = max(1, n // 5)
        if (i + 1) % step == 0 or i + 1 == n:
            print(f"  {name}: {i + 1}/{n}", flush=True)

    ok = True
    t0 = time.monotonic()
    try:
        fn(stack, rng, iters, progress)
    except Exception as e:
        ok = False
        print(f"FAIL {name} after {seen[0]} runs: {e}", file=sys.stderr)
        for label, get in (
            ("mpd status", stack.mpd.status),
            ("discsys state", stack.sys.state),
        ):
            try:
                print(f"  {label}: {get()}", file=sys.stderr)
            except Exception:
                pass
        for log in ("discsys.log", "mpd.log"):
            path = os.path.join(stack.logs, log)
            if os.path.exists(path):
                with open(path, errors="replace") as f:
                    tail = f.read().splitlines()[-15:]
                print(f"  {log}:\n    " + "\n    ".join(tail), file=sys.stderr)
    finally:
        if ok:
            errs = stack.health()
            if errs:
                ok = False
                print(
                    f"FAIL {name}: stack health:\n" + "\n".join(errs), file=sys.stderr
                )
        errors = stack.health()
        errors += [e for e in stack.stop() if e and e not in errors]
        if errors:
            ok = False
            print(
                f"FAIL {name}: stack problems:\n" + "\n".join(errors), file=sys.stderr
            )
    if ok:
        print(f"ok {name}: {iters} runs in {time.monotonic() - t0:.1f}s", flush=True)
    return ok


def main():
    ap = argparse.ArgumentParser(description=(__doc__ or "").splitlines()[0])
    ap.add_argument(
        "scenarios",
        nargs="*",
        metavar="SCENARIO",
        help=f"one or more of: {', '.join(SCENARIOS)}",
    )
    ap.add_argument("--iterations", type=int, default=150)
    ap.add_argument("--seed", type=int, default=1)
    args = ap.parse_args()
    unknown = [s for s in args.scenarios if s not in SCENARIOS]
    if unknown:
        ap.error(f"unknown scenario: {', '.join(unknown)}")
    names = args.scenarios or list(SCENARIOS)

    root = tempfile.mkdtemp(prefix="stress.", dir="/tmp")
    failed = []
    try:
        music, db = make_media(root)
        artifacts = os.path.join(root, "artifacts")
        rng = random.Random(args.seed)
        failed = [
            n
            for n in names
            if not run(n, SCENARIOS[n], music, db, artifacts, args.iterations, rng)
        ]
        if failed:
            print(f"logs kept in {root}")
            return 1
    finally:
        if not failed:
            shutil.rmtree(root, ignore_errors=True)


if __name__ == "__main__":
    sys.exit(main())
