import array
import os
import shutil
import subprocess
import tempfile

import pytest

from harness.clients import Mpd, quote
from harness.media import tone
from harness.stack import MPD_CONF, proc_env

SONGS = {
    "Xfade/1-01.flac": ("Xfade", "X Band", "1", "1"),
    "Xfade/1-02.flac": ("Xfade", "X Band", "1", "2"),
    "Xfade/1-03.flac": ("Xfade", "X Band", "1", "3"),
    "Xfade/2-01.flac": ("Xfade", "X Band", "2", "1"),
    "Z/1-02.flac": ("Xfade", "Z Band", "1", "2"),
    "Other/03.flac": ("Other", "X Band", "", "3"),
}
XFADE_S = 2
SEEK_S = 15
STEREO = ["-ac", "2"]
FADE_OUT = ["-af", "afade=t=out:st=24:d=6"]
FADE_IN = ["-af", "afade=t=in:d=2"]
RAMP_SEEK_S = 20
HIRES = ["-sample_fmt", "s32"]
RAMPS = {
    "Ramp/a.flac": dict(freq=440, seconds=30, extra=STEREO + FADE_OUT),
    "Ramp/b.flac": dict(freq=550, extra=STEREO + FADE_IN),
    "Ramp/a96.flac": dict(freq=440, seconds=30, rate=96000, extra=STEREO + HIRES + FADE_OUT),
    "Ramp/b96.flac": dict(freq=550, rate=96000, extra=STEREO + HIRES + FADE_IN),
    "Ramp/a-mono.flac": dict(freq=440, seconds=30, extra=FADE_OUT),
    "Ramp/b-mono.flac": dict(freq=550, extra=FADE_IN),
    "Ramp/a-tagged.flac": dict(freq=440, extra=STEREO, tags={"MIXRAMP_END": "-90.00 0.00;-17.00 2.00;0.00 4.00;"}),
    "Ramp/b-tagged.flac": dict(freq=550, extra=STEREO, tags={"MIXRAMP_START": "-90.00 0.00;-17.00 3.00;0.00 5.00;"}),
    "Gain/a.flac": dict(freq=440, extra=STEREO, tags={"REPLAYGAIN_TRACK_GAIN": "-3.00 dB"}),
    "Gain/b.flac": dict(freq=550, extra=STEREO, tags={"REPLAYGAIN_TRACK_GAIN": "-3.00 dB"}),
}


@pytest.fixture(scope="module")
def music():
    root = tempfile.mkdtemp(prefix="dt.", dir="/tmp")
    for i, (path, (album, albumartist, disc, track)) in enumerate(SONGS.items()):
        tone(os.path.join(root, path), seconds=21, freq=300 + 50 * i,
             tags={"title": path, "album": album, "album_artist": albumartist, "disc": disc, "track": track})
    for path, args in RAMPS.items():
        tone(os.path.join(root, path), **{"seconds": 21, **args})
    yield root
    shutil.rmtree(root, ignore_errors=True)


CAPTURE = """audio_output {{
	type "pipe"
	name "Capture"
	command "cat > {path}"
	format "44100:16:2"
	mixer_type "software"
}}
"""


def start_mpd(music, work, extra=""):
    for d in ("run", "data/mpd/playlists", "logs"):
        os.makedirs(os.path.join(work, d))
    conf = os.path.join(work, "mpd.conf")
    with open(conf, "w") as f:
        f.write(MPD_CONF.format(music=music, data=f"{work}/data", run=f"{work}/run", logs=f"{work}/logs")
                .replace('log_level "notice"', 'log_level "verbose"') + extra)
    p = subprocess.Popen(["mpd", "--no-daemon", conf], env=proc_env(), stdout=subprocess.DEVNULL,
                         stderr=subprocess.DEVNULL)
    m = Mpd(f"{work}/run/mpd.sock")
    m.log = f"{work}/logs/mpd.log"
    m.connect(wait=20)
    m.cmd("update")
    m.wait_updated()
    return p, m


@pytest.fixture
def mpd(music):
    work = tempfile.mkdtemp(prefix="dt.", dir="/tmp")
    p, m = start_mpd(music, work)
    try:
        yield m
    finally:
        m.close()
        p.terminate()
        p.wait(10)
        shutil.rmtree(work, ignore_errors=True)


def log_since(m, offset):
    with open(m.log, errors="replace") as f:
        f.seek(offset)
        return f.read()


def mixramp_lines(log):
    return "\n".join(line for line in log.splitlines() if "MixRamp" in line or "overlap" in line)


def elapsed_at_change(m, a, b, skip, xfade=XFADE_S, setup=(), seek=SEEK_S):
    m.cmd("stop")
    m.cmd("clear")
    m.cmd(f'add "{quote(a)}"')
    m.cmd(f'add "{quote(b)}"')
    m.cmd(f"crossfade {xfade}")
    if skip is not None:
        m.cmd(f"crossfade_skip_album {int(skip)}")
    for line in setup:
        m.cmd(line)
    m.cmd("play 0")
    m.wait(lambda s: s.get("song") == "0" and float(s.get("elapsed", 0)) > 0, what="the first song")
    m.cmd(f"seekcur {seek}")
    s = m.wait(lambda s: s.get("song") == "1" and float(s.get("elapsed", 0)) > 0, timeout=15, what="the second song")
    return float(s["elapsed"])


def mixramp(db, delay=0.1):
    return (f"mixrampdb {db}", f"mixrampdelay {delay}")


patched = pytest.mark.patched_mpd


@pytest.mark.parametrize("a, b, skip, fades", [
    pytest.param("Xfade/1-01.flac", "Xfade/1-02.flac", None, True, id="default-fades-album-tracks"),
    pytest.param("Xfade/1-01.flac", "Xfade/1-02.flac", True, False, id="next-track", marks=patched),
    pytest.param("Xfade/1-03.flac", "Xfade/2-01.flac", True, False, id="next-disc", marks=patched),
    pytest.param("Xfade/1-01.flac", "Xfade/1-03.flac", True, True, id="track-skipped", marks=patched),
    pytest.param("Xfade/1-02.flac", "Other/03.flac", True, True, id="other-album", marks=patched),
    pytest.param("Xfade/1-01.flac", "Z/1-02.flac", True, True, id="other-album-artist", marks=patched),
    pytest.param("Xfade/1-01.flac", "Xfade/1-02.flac", False, True, id="skip-off", marks=patched),
])
def test_crossfade_skips_next_album_track(mpd, a, b, skip, fades):
    elapsed = elapsed_at_change(mpd, a, b, skip)
    if fades:
        assert elapsed > XFADE_S - 0.5, f"{b} started at {elapsed} s: no crossfade"
    else:
        assert elapsed < 1.0, f"{b} started at {elapsed} s: crossfaded"


@patched
@pytest.mark.parametrize("a, b", [
    pytest.param("Ramp/a.flac", "Ramp/b.flac", id="44k-stereo"),
    pytest.param("Ramp/a96.flac", "Ramp/b96.flac", id="96k-24bit"),
    pytest.param("Ramp/a-mono.flac", "Ramp/b-mono.flac", id="mono"),
])
def test_mixramp_analyzes_any_format(mpd, a, b):
    offset = os.path.getsize(mpd.log)
    loud = elapsed_at_change(mpd, a, b, None, xfade=10, setup=mixramp(-10), seek=RAMP_SEEK_S)
    quiet = elapsed_at_change(mpd, a, b, None, xfade=10, setup=mixramp(-30), seek=RAMP_SEEK_S)
    log = mixramp_lines(log_since(mpd, offset))
    assert "Analyzed MixRamp end" in log and "Analyzed MixRamp start" in log, log
    assert 2.0 < loud < 9.0, f"MixRamp -10 dB overlap {loud} s\n{log}"
    assert quiet < loud - 1.5, f"MixRamp -30 dB overlap {quiet} s, -10 dB {loud} s\n{log}"


def test_mixramp_tags_win_over_analysis(mpd):
    offset = os.path.getsize(mpd.log)
    elapsed = elapsed_at_change(mpd, "Ramp/a-tagged.flac", "Ramp/b-tagged.flac", None, xfade=10,
                                setup=mixramp(-17, delay=1))
    assert 3.3 < elapsed < 4.7, f"tagged overlap {elapsed} s, expected 3 + 2 - 1 = 4 s"
    assert "Analyzed MixRamp" not in log_since(mpd, offset)


@patched
def test_mixramp_skips_next_album_track(mpd):
    offset = os.path.getsize(mpd.log)
    elapsed = elapsed_at_change(mpd, "Xfade/1-01.flac", "Xfade/1-02.flac", True, xfade=10, setup=mixramp(-17))
    assert elapsed < 1.0, f"next album track started at {elapsed} s"
    assert "Analyzed MixRamp" not in log_since(mpd, offset)


@patched
def test_crossfade_with_replaygain_and_software_volume_is_clean(music):
    work = tempfile.mkdtemp(prefix="dt.", dir="/tmp")
    capture = os.path.join(work, "capture.raw")
    p, m = start_mpd(music, work, CAPTURE.format(path=capture))
    try:
        m.cmd("replay_gain_mode track")
        m.cmd(f"crossfade {XFADE_S}")
        m.cmd('add "Gain/a.flac"')
        m.cmd('add "Gain/b.flac"')
        m.cmd(f"seek 0 {SEEK_S}")
        m.wait(lambda s: s.get("song") == "1" and float(s.get("elapsed", 0)) > XFADE_S + 1, timeout=15,
               what="the second song")
        m.cmd("stop")
        pcm = array.array("h")
        with open(capture, "rb") as f:
            pcm.frombytes(f.read())
        rough = 0
        for ch in (pcm[0::2], pcm[1::2]):
            rough += sum(abs(ch[i + 1] - 2 * ch[i] + ch[i - 1]) > 40 for i in range(1, len(ch) - 1))
        assert max(map(abs, pcm)) > 500, "no audio captured"
        assert rough < 0.01 * len(pcm), f"{rough} of {len(pcm)} samples are not smooth: noise in the cross-fade"
    finally:
        m.close()
        p.terminate()
        p.wait(10)
        shutil.rmtree(work, ignore_errors=True)


SPDIF = CAPTURE.replace("44100:16:2", "*:24:2").replace('"Capture"', '"S/PDIF"')


@pytest.mark.parametrize("bits", [16, 24])
def test_spdif_volume_is_bit_exact_at_100(bits):
    work = tempfile.mkdtemp(prefix="dt.", dir="/tmp")
    music, capture = os.path.join(work, "music"), os.path.join(work, "capture.raw")
    tone(os.path.join(music, "t.flac"), seconds=3, freq=997, extra=STEREO + (HIRES if bits == 24 else []))
    src = array.array("i")
    src.frombytes(subprocess.run(["ffmpeg", "-v", "error", "-i", f"{music}/t.flac", "-f", "s32le", "-"], check=True,
                                 stdout=subprocess.PIPE).stdout)
    src = [v >> 8 for v in src]
    p, m = start_mpd(music, work, SPDIF.format(path=capture))
    try:
        for volume, gain in [(100, 1.0), (50, 0.1192)]:
            m.cmd(f"setvol {volume}")
            m.cmd("clear")
            m.cmd('add "t.flac"')
            m.cmd("play")
            m.wait(lambda s: s.get("state") == "stop", timeout=15, what="the end of the song")
            out = array.array("i")
            with open(capture, "rb") as f:
                out.frombytes(f.read())
            out = [((v & 0xFFFFFF) ^ 0x800000) - 0x800000 for v in out]
            assert max(map(abs, src)) > 100000
            assert len(out) == len(src)
            if volume == 100:
                assert out == src
            else:
                assert max(abs(o - s * gain) for o, s in zip(out, src)) < 0.001 * max(map(abs, src))
    finally:
        m.close()
        p.terminate()
        p.wait(10)
        shutil.rmtree(work, ignore_errors=True)
