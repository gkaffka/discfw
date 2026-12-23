import os

import pytest

from harness.util import until


pytestmark = pytest.mark.ui

BTRX = pytest.mark.stack(mode="btrx")
AIRPLAY = pytest.mark.stack(mode="airplay", wifi=True)
RTP = pytest.mark.stack(mode="rtp", wifi=True)
PLAY, PAUSE = "", ""


def wait_texts(ui, *texts, absent=()):
    def ok():
        t = ui.texts()
        return all(x in t for x in texts) and not any(x in t for x in absent) and t
    return until(ok, what=f"texts {texts} without {absent}")


def controls(ui):
    return sorted((t for t in ui.targets() if t.kind == "button" and not t.text), key=lambda t: t.x)


def has_target(ui, text):
    return any(t.text == text for t in ui.targets())


def tap(ui, target):
    ui.tap(target.x, target.y)


def ask_leave(ui, question="Restart as a player?"):
    ui.tapt("Back to player")
    st = ui.state()
    assert (st["modalk"], st["modalt"]) == ("confirm", question)


def restart(stack, ui):
    stack.expect_exit["discsys"] = True
    mark = stack.watch.mark()
    ui.tapt("Restart")
    assert stack.watch.wait("shutdown", since=mark)["reboot"] == "1"
    assert stack.procs["discsys"].p.wait(10) == 0
    ui.wait(lambda s: s["shutdown"] == 1, what="shutdown overlay")


@BTRX
def test_btrx_screen_shows_phone(ui):
    st = ui.state()
    assert (st["nav"], st["modal"]) == ("mode", 0)
    wait_texts(ui, "Fake phone", "AAC · 44.1 kHz", "Fake song 1", "Fake artist", PAUSE, "Back to player")
    assert len(controls(ui)) == 3
    assert any(t.kind == "slider" for t in ui.targets())
    assert not has_target(ui, "Pair a phone")


@pytest.mark.parametrize("mode", ["btrx", "airplay", "rtp", "storage", "usbdac"])
def test_back_and_home_stay_on_mode_screen(make_stack, mode):
    ui = make_stack(mode=mode, wifi=True).ui
    ui.back()
    ui.home()
    st = ui.state()
    assert (st["nav"], st["modal"], st["shade"]) == ("mode", 0, 0)
    ui.swipe(180, 6, 180, 200)
    assert ui.state()["shade"] == 0


@BTRX
@pytest.mark.parametrize("idx, field, before, after", [
    (0, "rxtitle", "Fake song 1", "Fake song 0"),
    (1, "rxstatus", "playing", "paused"),
    (2, "rxtitle", "Fake song 1", "Fake song 2"),
])
def test_btrx_transport_buttons(stack, ui, dsys, idx, field, before, after):
    assert dsys.state()[field] == before
    mark = stack.watch.mark()
    tap(ui, controls(ui)[idx])
    stack.watch.wait("btrx", since=mark)
    assert dsys.state()[field] == after
    if field == "rxtitle":
        wait_texts(ui, after, absent=[before])
    else:
        wait_texts(ui, PLAY, absent=[PAUSE])


@BTRX
def test_btrx_play_pause_toggles_back(stack, ui, dsys):
    play = controls(ui)[1]
    tap(ui, play)
    wait_texts(ui, PLAY)
    tap(ui, play)
    until(lambda: dsys.state()["rxstatus"] == "playing", what="playing again")
    wait_texts(ui, PAUSE, absent=[PLAY])


@BTRX
def test_btrx_pair_a_phone_opens_pairing(stack, ui, dsys):
    assert not has_target(ui, "Pair a phone")
    dsys.cmd("bt", "disconnect", "00:11:22:33:44:55")
    until(lambda: has_target(ui, "Pair a phone"), "Pair a phone after the phone left")
    mark = stack.watch.mark()
    ui.tapt("Pair a phone")
    stack.watch.wait("btrx", lambda kv: kv["visible"] == "1", since=mark)
    assert dsys.state()["rxvisible"] == "1"
    wait_texts(ui, "Pair from the phone: Fake")
    assert not has_target(ui, "Pair a phone")


@pytest.mark.parametrize("mode", ["btrx", "airplay", "rtp", "storage", "usbdac"])
def test_back_to_player_cancel_keeps_mode(make_stack, mode):
    stack = make_stack(mode=mode, wifi=True)
    ui = stack.ui
    ask_leave(ui)
    ui.tapt("Cancel")
    st = ui.state()
    assert (st["nav"], st["modal"], st["shutdown"]) == ("mode", 0, 0)
    assert stack.sys.state()["mode"] == mode


@pytest.mark.parametrize("mode", ["btrx", "airplay", "rtp", "storage", "usbdac"])
def test_back_to_player_restarts(make_stack, mode):
    stack = make_stack(mode=mode, wifi=True, files={"data/mode.next": mode + "\n"})
    ask_leave(stack.ui)
    restart(stack, stack.ui)
    assert not os.path.exists(os.path.join(stack.data, "mode.next"))


@pytest.mark.parametrize("mode, detail", [
    ("usbdac", "Internal DAC\nStarts at every power-on."),
    ("storage", "Starts at every power-on.\nEject on the computer before unplugging."),
])
def test_always_mode_leaves_for_good(make_stack, mode, detail):
    stack = make_stack(mode=mode, files={"data/mode.default": mode + "\n"})
    ui = stack.ui
    assert stack.sys.state()["always"] == "1"
    wait_texts(ui, detail)
    ask_leave(ui, "Leave for good and restart as a player?")
    restart(stack, ui)
    assert not os.path.exists(os.path.join(stack.data, "mode.default"))


@AIRPLAY
def test_airplay_waiting_screen(ui):
    assert ui.state()["nav"] == "mode"
    wait_texts(ui, "Snowsky Disc FAKE", "Waiting for a Mac or iPhone", "Connecting to Wi-Fi…", "Back to player")
    assert controls(ui) == []


@pytest.mark.stack(mode="airplay", wifi=True, files={"run/dhcp.wlan0.ssid": "TestNet\n"})
def test_airplay_shows_wifi_link(ui):
    wait_texts(ui, "Wi-Fi: TestNet · 192.0.2.10", absent=["Connecting to Wi-Fi…"])


@AIRPLAY
def test_airplay_session_shows_client_and_metadata(stack, ui, dsys):
    dsys.cmd("airplay", "fake", "start", "Phone")
    wait_texts(ui, "Playing from Phone", absent=["Waiting for a Mac or iPhone"])
    dsys.cmd("airplay", "fake", "meta", "title=Song A", "artist=Artist B")
    wait_texts(ui, "Song A", "Artist B")
    assert controls(ui) == []
    dsys.cmd("airplay", "fake", "stop")
    wait_texts(ui, "Waiting for a Mac or iPhone", absent=["Song A", "Artist B", "Playing from Phone"])


@AIRPLAY
def test_airplay_remote_controls(stack, ui, dsys):
    dsys.cmd("airplay", "fake", "start", "Phone")
    dsys.cmd("airplay", "fake", "remote", "1")
    wait_texts(ui, PAUSE, absent=["Connecting to Wi-Fi…"])
    buttons = controls(ui)
    assert len(buttons) == 3
    mark = stack.watch.mark()
    tap(ui, buttons[1])
    stack.watch.wait("airplay", lambda kv: kv["apstate"] == "paused", since=mark)
    wait_texts(ui, "Paused · Phone", PLAY, absent=[PAUSE])
    tap(ui, buttons[1])
    wait_texts(ui, "Playing from Phone", PAUSE)
    dsys.cmd("airplay", "fake", "remote", "0")
    until(lambda: controls(ui) == [], what="controls hidden")


@RTP
def test_rtp_waiting_screen(ui):
    assert ui.state()["nav"] == "mode"
    wait_texts(ui, "Snowsky Disc FAKE", "Waiting for a PC", "Connecting to Wi-Fi…", "Back to player")
    assert controls(ui) == []
    assert any(t.kind == "slider" for t in ui.targets())


@pytest.mark.stack(mode="rtp", wifi=True, files={"run/dhcp.wlan0.ssid": "TestNet\n"})
def test_rtp_shows_wifi_link(ui):
    wait_texts(ui, "Wi-Fi: TestNet · 192.0.2.10", absent=["Connecting to Wi-Fi…"])


@pytest.mark.stack(mode="rtp", wifi=True, settings={"audio.spdif": "1"})
def test_rtp_spdif_hides_volume(ui):
    wait_texts(ui, "S/PDIF, fixed level")
    assert not any(t.kind == "slider" for t in ui.targets())


@RTP
def test_rtp_stream_hold_and_resume(stack, ui, dsys):
    dsys.cmd("rtp", "fake", "start", "Laptop", "44100")
    wait_texts(ui, "Playing from Laptop", "44.1 kHz · 24-bit", PAUSE, absent=["Waiting for a PC", "Connecting to Wi-Fi…"])
    buttons = controls(ui)
    assert len(buttons) == 1
    mark = stack.watch.mark()
    tap(ui, buttons[0])
    stack.watch.wait("rtp", lambda kv: kv["rtpstate"] == "held", since=mark)
    wait_texts(ui, "Paused · Laptop", PLAY, absent=[PAUSE])
    tap(ui, buttons[0])
    wait_texts(ui, "Playing from Laptop", PAUSE)
    dsys.cmd("rtp", "fake", "stop")
    wait_texts(ui, "Waiting for a PC", absent=["Playing from Laptop", "44.1 kHz · 24-bit"])
    until(lambda: controls(ui) == [], what="controls hidden")


@RTP
@pytest.mark.parametrize("action", ["next", "prev", "play_pause"])
def test_rtp_keys_without_stream_toast(stack, ui, dsys, action):
    toasts = ui.state()["toastn"]
    dsys.cmd("action", action)
    ui.wait(lambda s: s["toastn"] > toasts and s["toast"] == "Control playback on the PC", what="toast")
    assert dsys.state()["rtpstate"] == "idle"


def test_storage_screen(make_stack):
    ui = make_stack(mode="storage").ui
    wait_texts(ui, "USB storage", "Plug into a computer", "Eject on the computer before unplugging.")
    assert [t.text for t in ui.targets()] == ["Back to player"]


@pytest.mark.stack(mode="usbdac")
def test_usbdac_screen_shows_rate(ui, dsys):
    wait_texts(ui, "USB DAC", "Plug into a computer", "Internal DAC")
    assert any(t.kind == "slider" for t in ui.targets())
    dsys.cmd("uac", "rate=96000")
    wait_texts(ui, "96 kHz", absent=["Plug into a computer"])
    dsys.cmd("uac", "rate=44100")
    wait_texts(ui, "44.1 kHz")
    dsys.cmd("uac", "rate=0")
    wait_texts(ui, "Plug into a computer")


@pytest.mark.stack(mode="usbdac", settings={"audio.spdif": "1"})
def test_usbdac_spdif_hides_volume(ui):
    wait_texts(ui, "S/PDIF, fixed level")
    assert not any(t.kind == "slider" for t in ui.targets())


@pytest.mark.stack(mode="usbdac", settings={"audio.spdif": "1"})
def test_usbdac_spdif_volume_keys_only_toast(ui, dsys):
    wait_texts(ui, "S/PDIF, fixed level")
    vol, toasts = dsys.state()["vol"], ui.state()["toastn"]
    dsys.cmd("key", "volup", "short")
    ui.wait(lambda s: s["toastn"] > toasts and s["toast"] == "S/PDIF has a fixed level in this mode", what="toast")
    assert dsys.state()["vol"] == vol
    assert not any(t.endswith(f" {vol}") for t in ui.texts("top"))


@pytest.mark.stack(mode="usbdac")
def test_usbdac_volume_slider(stack, ui, dsys):
    s = next(t for t in ui.targets() if t.kind == "slider")
    mark = stack.watch.mark()
    ui.tap(s.x + s.w * 3 // 10, s.y)
    stack.watch.wait("vol", since=mark)
    assert 70 <= int(dsys.state()["vol"]) <= 90
