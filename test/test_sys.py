import os
import time

import pytest

from harness.proto import LineClient
from harness.util import until


SYS = {"discui": False}
pytestmark = [pytest.mark.sys, pytest.mark.stack(**SYS)]

ALBUM = "Alpha Band/First Light"


def send_raw(dsys, line):
    return dsys.c.request_line(line)


def barrier(stack):
    tag = f"barrier-{time.monotonic_ns()}"
    mark = stack.watch.mark()
    stack.sys.cmd("toast", tag)
    stack.watch.wait("toast", lambda kv: kv["text"] == tag, since=mark)


def sets_since(stack, mark, key):
    return [kv for _, _, kv in stack.watch.since(mark, "set") if kv["key"] == key]


def settings_file(stack):
    with open(os.path.join(stack.data, "settings")) as f:
        return f.read().splitlines()


def wait_exit(stack, name, timeout=10.0):
    p = stack.procs[name].p
    p.wait(timeout)
    return p.returncode


def play_album(mpd):
    mpd.cmd("clear")
    mpd.cmd(f'add "{ALBUM}"')
    mpd.cmd("play 0")
    return mpd.wait(lambda s: s["state"] == "play", what="playing")


@pytest.mark.parametrize("cmd", ["get", "set", "reset"])
def test_unknown_key_is_rejected(dsys, cmd):
    words = [cmd, "no.such_key"] + (["1"] if cmd == "set" else [])
    assert dsys.raw(*words).kv.get("msg") == "unknown key"


def test_get_returns_seeded_and_default_values(dsys):
    assert dsys.get("power.battery") == "performance"
    assert dsys.get("audio.vol_step") == "2"
    assert dsys.cmd("get", "ui.font").kv == {"key": "ui.font", "val": "medium"}


@pytest.mark.parametrize("key, val", [
    ("audio.vol_step", "0"),
    ("audio.vol_step", "11"),
    ("audio.vol_step", "abc"),
    ("audio.vol_step", "5x"),
    ("audio.vol_step", ""),
    ("audio.balance", "-21"),
    ("play.order", "shuffle"),
    ("play.order", "Sequential"),
    ("lock.enabled", "maybe"),
    ("lock.enabled", "2"),
])
def test_invalid_value_is_rejected_and_value_kept(stack, dsys, key, val):
    before = dsys.get(key)
    mark = stack.watch.mark()
    r = send_raw(dsys, f"set {key} {val}")
    assert r.kv.get("msg") == "invalid value"
    barrier(stack)
    assert dsys.get(key) == before
    assert sets_since(stack, mark, key) == []


@pytest.mark.parametrize("key, val, norm", [
    ("lock.enabled", "on", "1"),
    ("lock.enabled", "TRUE", "1"),
    ("lock.enabled", "yes", "1"),
    ("ui.index", "off", "0"),
    ("ui.index", "No", "0"),
    ("ui.index", "false", "0"),
    ("audio.vol_step", "007", "7"),
    ("audio.vol_step", "+3", "3"),
    ("audio.balance", "-20", "-20"),
    ("play.order", "random", "random"),
    ("net.airplay_name", "Living room", "Living room"),
    pytest.param("net.airplay_name", "", "", marks=pytest.mark.stack(**SYS, settings={"net.airplay_name": "Old"})),
])
def test_valid_value_is_normalized(stack, dsys, key, val, norm):
    assert dsys.get(key) != norm
    r = send_raw(dsys, f"set {key} {val}")
    assert r.ok, r.last
    assert dsys.get(key) == norm


def test_set_emits_event_only_on_change(stack, dsys):
    mark = stack.watch.mark()
    dsys.set("audio.vol_step", "6")
    kv = stack.watch.wait("set", lambda kv: kv["key"] == "audio.vol_step", since=mark)
    assert kv["val"] == "6"
    mark = stack.watch.mark()
    dsys.set("audio.vol_step", "6")
    send_raw(dsys, "set audio.vol_step 06")
    barrier(stack)
    assert sets_since(stack, mark, "audio.vol_step") == []


def test_set_event_carries_normalized_value(stack, dsys):
    mark = stack.watch.mark()
    send_raw(dsys, "set lock.enabled ON")
    kv = stack.watch.wait("set", lambda kv: kv["key"] == "lock.enabled", since=mark)
    assert kv["val"] == "1"


def test_reset_restores_default(stack, dsys):
    dsys.set("audio.vol_step", "7")
    mark = stack.watch.mark()
    dsys.reset("audio.vol_step")
    assert stack.watch.wait("set", lambda kv: kv["key"] == "audio.vol_step", since=mark)["val"] == "2"
    entry = dsys.list("audio.vol_step")["audio.vol_step"]
    assert entry["val"] == entry["def"] == "2"


def test_list_filters_by_prefix_and_reports_defaults(dsys):
    audio = dsys.list("audio.")
    assert audio and all(k.startswith("audio.") for k in audio)
    assert audio["audio.vol_step"] == {"key": "audio.vol_step", "val": "2", "def": "2"}
    dsys.set("audio.vol_step", "4")
    after = dsys.list("audio.")["audio.vol_step"]
    assert (after["val"], after["def"]) == ("4", "2")
    assert dsys.list()["power.battery"]["val"] == "performance"


def test_schema_describes_every_setting(dsys):
    schema = dsys.schema()
    assert [e["key"] for e in schema] == list(dsys.list())
    for e in schema:
        assert e["type"] in ("bool", "int", "enum", "str"), e
        if e["type"] == "bool":
            assert e["def"] in ("0", "1"), e
        elif e["type"] == "int":
            assert e["step"] > 0 and e["min"] <= int(e["def"]) <= e["max"], e
        elif e["type"] == "enum":
            values = [v for v, _ in e["options"]]
            assert len(values) >= 2 and len(set(values)) == len(values) and e["def"] in values, e
        if e["page"]:
            assert e["label"], e


def test_schema_filters_by_prefix(dsys):
    lock = dsys.schema("lock.")
    assert [e["key"] for e in lock] == [k for k in dsys.list() if k.startswith("lock.")]
    assert {e["page"] for e in lock} == {"lock"}


def test_setting_saved_to_file_after_delay(stack, dsys):
    dsys.set("audio.vol_step", "9")
    until(lambda: "audio.vol_step=9" in settings_file(stack), "the settings file to be saved", timeout=8)


def test_settings_survive_restart(stack, dsys):
    values = {"audio.vol_step": "8", "play.order": "single", "ui.index": "0", "net.airplay_name": "Kitchen disc"}
    for k, v in values.items():
        assert send_raw(dsys, f"set {k} {v}").ok
    stack.restart_discsys()
    for k, v in values.items():
        assert stack.sys.get(k) == v
    lines = settings_file(stack)
    for k, v in values.items():
        assert f"{k}={v}" in lines


def test_reset_setting_is_dropped_from_file(stack, dsys):
    dsys.set("audio.vol_step", "8")
    dsys.reset("audio.vol_step")
    stack.restart_discsys()
    assert stack.sys.get("audio.vol_step") == "2"
    assert not [l for l in settings_file(stack) if l.startswith("audio.vol_step=")]


@pytest.mark.stack(**SYS, settings={"audio.vol_step": "99", "play.order": "bogus", "x.custom": "keep me"})
def test_invalid_file_values_ignored_and_unknown_keys_kept(stack, dsys):
    assert dsys.get("audio.vol_step") == "2"
    assert dsys.get("play.order") == "seq"
    dsys.set("audio.vol_step", "3")
    stack.restart_discsys()
    lines = settings_file(stack)
    assert "x.custom=keep me" in lines
    assert "audio.vol_step=3" in lines
    assert not [l for l in lines if l.startswith("play.order=")]


def test_state_reports_fake_hardware(dsys):
    st = dsys.state()
    keys = ("screen", "locked", "mode", "powered", "cap", "profile")
    assert tuple(st[k] for k in keys) == ("on", "0", "player", "0", "77", "performance")
    assert (st["out"], st["btname"], st["sleep"], st["always"]) == ("bt", "Fake headset", "0", "0")
    assert 0 <= int(st["vol"]) <= 100


def test_state_profile_follows_battery_profile_setting(dsys):
    dsys.set("power.battery", "saver")
    assert dsys.state()["profile"] == "saver"


def test_unknown_command_fails(dsys):
    assert dsys.raw("frobnicate").kv.get("msg") == "unknown command"


@pytest.mark.parametrize("order, flags", [
    ("random", ("1", "1", "0")),
    ("single", ("1", "0", "1")),
    ("once", ("0", "0", "1")),
    ("noloop", ("0", "0", "0")),
])
def test_play_order_applies_to_mpd(stack, dsys, mpd, order, flags):
    other = "once" if order == "random" else "random"
    dsys.set("play.order", other)
    mpd.wait(lambda s: (s["repeat"], s["random"], s["single"]) != flags, what=f"MPD flags for {other}")
    dsys.set("play.order", order)
    mpd.wait(lambda s: (s["repeat"], s["random"], s["single"]) == flags, what=f"MPD flags for {order}")


@pytest.mark.patched_mpd
def test_crossfade_applies_to_mpd_and_on_connect(stack, dsys, mpd):
    dsys.set("play.crossfade", "3")
    mpd.wait(lambda s: (s.get("xfade"), s.get("xfade_skip_album")) == ("3", "0"), what="crossfade 3 s")
    dsys.set("play.crossfade_skip_album", "1")
    mpd.wait(lambda s: s.get("xfade_skip_album") == "1", what="skip within albums")
    mpd.cmd("crossfade 0")
    mpd.cmd("crossfade_skip_album 0")
    stack.restart_discsys()
    mpd.wait(lambda s: (s.get("xfade"), s.get("xfade_skip_album")) == ("3", "1"), what="crossfade set again on connect")
    mpd.wait(lambda s: (s.get("mixrampdb"), s.get("mixrampdelay")) == ("-17", None), what="MixRamp off, level -17")
    dsys.set("play.mixramp", "1")
    mpd.wait(lambda s: s.get("mixrampdelay") == "1", what="MixRamp on")
    dsys.set("play.mixramp_db", "-25")
    mpd.wait(lambda s: s.get("mixrampdb") == "-25", what="MixRamp level -25")
    mpd.cmd("mixrampdb 0")
    mpd.cmd("mixrampdelay 0")
    stack.restart_discsys()
    mpd.wait(lambda s: (s.get("mixrampdb"), s.get("mixrampdelay")) == ("-25", "1"), what="MixRamp set again on connect")
    stack.sys.set("play.mixramp", "0")
    mpd.wait(lambda s: "mixrampdelay" not in s, what="MixRamp off")
    stack.sys.set("play.crossfade", "0")
    mpd.wait(lambda s: "xfade" not in s, what="crossfade off")


def test_vol_absolute_relative_and_clamped(stack, dsys, mpd):
    for cmd, want in [("30", 30), ("+5", 35), ("-10", 25), ("150", 100), ("-500", 0), ("+7", 7)]:
        mark = stack.watch.mark()
        dsys.cmd("vol", cmd)
        stack.watch.wait("vol", lambda kv: kv["pct"] == str(want), since=mark)
        assert int(dsys.state()["vol"]) == want, cmd
        mpd.wait(lambda s: s.get("volume") == str(want), what=f"MPD volume {want}")


def test_volume_restored_after_restart(stack, dsys, mpd):
    dsys.cmd("vol", 37)
    mpd.wait(lambda s: s.get("volume") == "37", what="MPD volume 37")
    stack.stop_discsys()
    mpd.cmd("setvol 80")
    mpd.wait(lambda s: s.get("volume") == "80", what="MPD volume 80")
    stack.start_discsys()
    assert int(stack.sys.state()["vol"]) == 37
    mpd.wait(lambda s: s.get("volume") == "37", what="MPD volume back to 37")


def test_key_play_short_toggles_playback(stack, dsys, mpd):
    mpd.cmd(f'add "{ALBUM}"')
    mark = stack.watch.mark()
    dsys.cmd("key", "play", "short")
    kv = stack.watch.wait("key", since=mark)
    assert (kv["key"], kv["press"], kv["action"]) == ("play", "short", "play_pause")
    mpd.wait(lambda s: s["state"] == "play", what="playing")
    dsys.cmd("key", "play")
    mpd.wait(lambda s: s["state"] == "pause", what="paused")
    dsys.cmd("key", "play", "short")
    mpd.wait(lambda s: s["state"] == "play", what="resumed")


def test_key_double_and_long_press_skip_tracks(dsys, mpd):
    play_album(mpd)
    dsys.cmd("key", "play", "double")
    mpd.wait(lambda s: s.get("song") == "1", what="next song")
    dsys.cmd("key", "play", "long")
    mpd.wait(lambda s: s.get("song") == "0", what="previous song")


def test_volume_keys_step_by_vol_step(stack, dsys):
    dsys.set("audio.vol_step", "5")
    dsys.cmd("vol", 50)
    dsys.cmd("key", "volup", "short")
    assert dsys.state()["vol"] == "55"
    dsys.cmd("key", "voldown", "short")
    dsys.cmd("key", "voldown", "long")
    assert dsys.state()["vol"] == "45"


def test_power_key_toggles_screen(stack, dsys):
    mark = stack.watch.mark()
    dsys.cmd("key", "power", "short")
    stack.watch.wait("screen", lambda kv: kv["state"] == "off", since=mark)
    assert dsys.state()["screen"] == "off"
    mark = stack.watch.mark()
    dsys.cmd("key", "power", "short")
    stack.watch.wait("screen", lambda kv: kv["state"] == "on", since=mark)


def test_key_follows_custom_binding(stack, dsys, mpd):
    play_album(mpd)
    dsys.set("keys.play.short.on", "next")
    mark = stack.watch.mark()
    dsys.cmd("key", "play", "short")
    assert stack.watch.wait("key", since=mark)["action"] == "next"
    mpd.wait(lambda s: s.get("song") == "1", what="next song")
    assert mpd.status()["state"] == "play"


def test_screen_off_uses_off_bindings(stack, dsys, mpd):
    play_album(mpd)
    dsys.set("keys.volup.short.off", "next")
    dsys.cmd("vol", 40)
    dsys.cmd("screen", "off")
    dsys.cmd("key", "volup", "short")
    mpd.wait(lambda s: s.get("song") == "1", what="next song")
    assert dsys.state()["vol"] == "40"
    mark = stack.watch.mark()
    dsys.cmd("screen", "on")
    stack.watch.wait("screen", lambda kv: kv["state"] == "on", since=mark)
    dsys.cmd("key", "volup", "short")
    assert dsys.state()["vol"] == "42"
    assert mpd.status()["song"] == "1"


def lock_screen(stack, dsys):
    mark = stack.watch.mark()
    dsys.cmd("action", "lock")
    assert stack.watch.wait("screen", lambda kv: kv["state"] == "off", since=mark)["locked"] == "1"


@pytest.mark.stack(**SYS, settings={"lock.buttons": "1"})
def test_locked_buttons_ignored(stack, dsys, mpd):
    mpd.cmd(f'add "{ALBUM}"')
    dsys.cmd("vol", 40)
    lock_screen(stack, dsys)
    mark = stack.watch.mark()
    for key, press in [("volup", "short"), ("voldown", "long"), ("play", "short"), ("play", "double"), ("play", "long")]:
        dsys.cmd("key", key, press)
    barrier(stack)
    assert stack.watch.since(mark, "key") == []
    assert dsys.state()["vol"] == "40"
    assert mpd.status()["state"] == "stop"
    dsys.cmd("key", "power", "short")
    kv = stack.watch.wait("screen", lambda kv: kv["state"] == "on", since=mark)
    assert kv["locked"] == "1"
    dsys.cmd("key", "volup", "short")
    assert dsys.state()["vol"] == "40"
    dsys.cmd("screen", "unlock")
    dsys.cmd("key", "volup", "short")
    assert dsys.state()["vol"] == "42"


def test_locked_buttons_work_by_default(stack, dsys):
    dsys.cmd("vol", 40)
    lock_screen(stack, dsys)
    mark = stack.watch.mark()
    dsys.cmd("key", "volup", "short")
    assert stack.watch.wait("key", since=mark)["action"] == "vol_up"
    assert dsys.state()["vol"] == "42"


def test_action_runs_and_unknown_action_fails(stack, dsys, mpd):
    mpd.cmd(f'add "{ALBUM}"')
    dsys.cmd("action", "play_pause")
    mpd.wait(lambda s: s["state"] == "play", what="playing")
    mark = stack.watch.mark()
    dsys.cmd("action", "lock")
    assert stack.watch.wait("screen", lambda kv: kv["state"] == "off", since=mark)["locked"] == "1"
    assert dsys.raw("action", "bogus").kv.get("msg") == "unknown action"


def test_action_order_cycles_play_order(stack, dsys):
    for want in ("random", "single", "noloop", "seq"):
        mark = stack.watch.mark()
        dsys.cmd("action", "order")
        assert stack.watch.wait("set", lambda kv: kv["key"] == "play.order", since=mark)["val"] == want
    assert dsys.get("play.order") == "seq"


def test_action_sleep_cycles_timer(stack, dsys):
    for want in (900, 1800, 3600, 5400, 0):
        mark = stack.watch.mark()
        dsys.cmd("action", "sleep")
        stack.watch.wait("sleep", lambda kv: kv["left"] == str(want), since=mark)
        assert int(dsys.state()["sleep"]) == want


@pytest.mark.stack(**SYS, env={"DISC_MINUTE_MS": "300"})
def test_sleep_timer_pauses_playback(stack, dsys, mpd):
    play_album(mpd)
    mark = stack.watch.mark()
    dsys.cmd("sleep", 1)
    stack.watch.wait("sleep", lambda kv: kv["left"] == "60", since=mark)
    stack.watch.wait("sleep", lambda kv: kv["left"] == "0", since=mark, timeout=8)
    mpd.wait(lambda s: s["state"] == "pause", what="paused by the sleep timer")
    assert dsys.state()["sleep"] == "0"


@pytest.mark.stack(**SYS, env={"DISC_MINUTE_MS": "300"})
def test_sleep_timer_cancel_keeps_playing(stack, dsys, mpd):
    play_album(mpd)
    mark = stack.watch.mark()
    dsys.cmd("sleep", 1)
    stack.watch.wait("sleep", lambda kv: kv["left"] == "60", since=mark)
    mark = stack.watch.mark()
    dsys.cmd("sleep", 0)
    stack.watch.wait("sleep", lambda kv: kv["left"] == "0", since=mark)
    st = mpd.wait(lambda s: s["state"] != "play" or float(s.get("elapsed", 0)) >= 2.5, what="2.5 s of playback")
    assert st["state"] == "play"


@pytest.mark.stack(**SYS, env={"DISC_MINUTE_MS": "300"}, settings={"play.sleep_action": "poweroff"})
def test_sleep_timer_power_off_action(stack, dsys):
    stack.expect_exit["discsys"] = True
    mark = stack.watch.mark()
    dsys.cmd("sleep", 1)
    assert stack.watch.wait("shutdown", since=mark, timeout=8)["reboot"] == "0"
    assert wait_exit(stack, "discsys") == 0


@pytest.mark.parametrize("cmd, reboot", [("poweroff", "0"), ("reboot", "1")])
def test_power_commands_shut_down(stack, dsys, cmd, reboot):
    stack.expect_exit["discsys"] = True
    mark = stack.watch.mark()
    dsys.cmd(cmd)
    assert stack.watch.wait("shutdown", since=mark)["reboot"] == reboot
    assert wait_exit(stack, "discsys") == 0


def test_screen_dims_then_turns_off(stack, dsys):
    mark = stack.watch.mark()
    dsys.set("power.performance.off_s", "2")
    dsys.set("power.performance.dim_s", "1")
    stack.watch.wait("screen", lambda kv: kv["state"] == "dim", since=mark, timeout=8)
    kv = stack.watch.wait("screen", lambda kv: kv["state"] == "off", since=mark, timeout=8)
    assert kv["locked"] == "0"
    assert dsys.state()["screen"] == "off"
    dsys.set("power.performance.dim_s", "0")
    dsys.set("power.performance.off_s", "0")
    mark = stack.watch.mark()
    dsys.cmd("screen", "on")
    stack.watch.wait("screen", lambda kv: kv["state"] == "on", since=mark)
    assert dsys.state()["screen"] == "on"


@pytest.mark.stack(**SYS, settings={"lock.enabled": "1"})
def test_screen_off_locks_when_lock_enabled(stack, dsys):
    mark = stack.watch.mark()
    dsys.set("power.performance.off_s", "1")
    kv = stack.watch.wait("screen", lambda kv: kv["state"] == "off", since=mark, timeout=8)
    assert kv["locked"] == "1"
    dsys.set("power.performance.off_s", "0")
    mark = stack.watch.mark()
    dsys.cmd("screen", "unlock")
    kv = stack.watch.wait("screen", lambda kv: kv["state"] == "on", since=mark)
    assert kv["locked"] == "0"
    assert dsys.state()["locked"] == "0"


def test_activity_wakes_dimmed_screen(stack, dsys):
    mark = stack.watch.mark()
    dsys.set("power.performance.dim_s", "1")
    stack.watch.wait("screen", lambda kv: kv["state"] == "dim", since=mark, timeout=8)
    dsys.set("power.performance.dim_s", "0")
    mark = stack.watch.mark()
    dsys.cmd("screen", "activity")
    stack.watch.wait("screen", lambda kv: kv["state"] == "on", since=mark)
    assert dsys.state()["screen"] == "on"


def test_battery_profile_switch_applies_its_timers(stack, dsys):
    dsys.set("power.saver.off_s", "0")
    dsys.set("power.saver.dim_s", "1")
    mark = stack.watch.mark()
    dsys.set("power.battery", "saver")
    stack.watch.wait("screen", lambda kv: kv["state"] == "dim", since=mark, timeout=8)


def test_screen_command_rejects_unknown_verb(dsys):
    assert dsys.raw("screen", "sideways").kv.get("msg", "").startswith("usage: screen")


@pytest.mark.parametrize("name, when, file", [("storage", "once", "mode.next"), ("btrx", "always", "mode.default")])
def test_mode_command_saves_mode_and_restarts(stack, dsys, name, when, file):
    stack.expect_exit["discsys"] = True
    mark = stack.watch.mark()
    dsys.cmd("mode", name, when)
    assert stack.watch.wait("shutdown", since=mark)["reboot"] == "1"
    assert wait_exit(stack, "discsys") == 0
    with open(os.path.join(stack.data, file)) as f:
        assert f.read() == name + "\n"
    other = "mode.default" if file == "mode.next" else "mode.next"
    assert not os.path.exists(os.path.join(stack.data, other))


@pytest.mark.parametrize("words, msg", [
    (("mode", "bogus"), "usage: mode player|storage|usbdac|btrx|airplay|rtp [once|always]"),
    (("mode", "storage", "sometimes"), "usage: mode player|storage|usbdac|btrx|airplay|rtp [once|always]"),
    (("mode", "airplay", "once"), "Set up Wi-Fi first"),
    (("mode", "rtp", "once"), "Set up Wi-Fi first"),
    (("rtp",), "not in RTP mode"),
])
def test_mode_command_refusals(stack, dsys, words, msg):
    assert dsys.raw(*words).kv.get("msg") == msg
    assert stack.procs["discsys"].alive()
    assert not os.path.exists(os.path.join(stack.data, "mode.next"))
    assert not os.path.exists(os.path.join(stack.data, "mode.default"))


def test_time_set_validates_range(stack, dsys):
    assert dsys.raw("time", "set", 4102444800).kv.get("msg") == "After 2037"
    mark = stack.watch.mark()
    dsys.cmd("time", "set", int(time.time()))
    stack.watch.wait("toast", lambda kv: kv["text"] == "Clock set", since=mark)


def test_library_reset_toasts_on_fake_hardware(stack, dsys):
    mark = stack.watch.mark()
    dsys.cmd("library", "reset")
    stack.watch.wait("toast", lambda kv: kv["text"] == "Library reset, scanning…", since=mark)


def test_toast_command_broadcasts_text(stack, dsys):
    mark = stack.watch.mark()
    assert send_raw(dsys, "toast hello there").ok
    stack.watch.wait("toast", lambda kv: kv["text"] == "hello there", since=mark)


def test_charge_full_toggles_skip_flag(stack, dsys):
    mark = stack.watch.mark()
    dsys.cmd("charge", "full")
    stack.watch.wait("power", lambda kv: kv.get("batskip") == "1", since=mark)
    assert dsys.state()["batskip"] == "1"
    dsys.cmd("charge", "limit")
    assert dsys.state()["batskip"] == "0"


CUT = {**SYS, "env": {"DISC_MINUTE_MS": "400"}}


def panel_cut(dsys):
    return dsys.state()["panelcut"] == "1"


@pytest.mark.stack(**CUT, settings={"power.performance.panel_off_min": "1"})
def test_panel_is_cut_a_while_after_the_screen_goes_off(dsys):
    time.sleep(0.6)
    assert not panel_cut(dsys)
    dsys.cmd("screen", "off")
    assert not panel_cut(dsys)
    until(lambda: panel_cut(dsys), "panel cut")
    dsys.cmd("screen", "on")
    assert not panel_cut(dsys)
    time.sleep(0.6)
    assert not panel_cut(dsys)


@pytest.mark.stack(**CUT, settings={"power.performance.panel_off_min": "1"})
def test_a_wake_before_the_cut_cancels_it(dsys):
    dsys.cmd("screen", "off")
    time.sleep(0.2)
    dsys.cmd("screen", "on")
    time.sleep(0.6)
    assert not panel_cut(dsys)


@pytest.mark.stack(**CUT)
def test_profile_change_in_the_dark_applies_from_the_screen_off_time(dsys):
    dsys.cmd("screen", "off")
    time.sleep(0.6)
    assert not panel_cut(dsys)
    dsys.set("power.performance.panel_off_min", 60)
    time.sleep(0.2)
    assert not panel_cut(dsys)
    dsys.set("power.performance.panel_off_min", 1)
    until(lambda: panel_cut(dsys), "panel cut", timeout=0.3)


@pytest.mark.stack(**CUT, settings={"power.performance.panel_off_min": "1"})
def test_panel_gets_its_power_back_when_the_ui_goes(stack, dsys):
    ui = LineClient(os.path.join(stack.run, "discsys.sock"))
    ui.connect(wait=5)
    ui.sock.sendall(b"hello ui\n")
    dsys.cmd("screen", "off")
    until(lambda: panel_cut(dsys), "panel cut")
    ui.close()
    until(lambda: not panel_cut(dsys), "panel power back", timeout=0.3)
    until(lambda: panel_cut(dsys), "panel cut again")
    assert dsys.state()["screen"] == "off"
