import os

import pytest

pytestmark = pytest.mark.ui

MISSING = pytest.mark.stack(files={"run/discfw.missing": "spdif usbdac usbhost\n"},
                            settings={"audio.spdif": "1", "audio.pause_usb_loss": "0"})


@MISSING
def test_state_lists_what_the_kernel_lacks(dsys):
    assert dsys.state()["missing"] == "spdif usbdac usbhost"


@MISSING
def test_missing_settings_read_as_default_and_refuse_changes(dsys):
    vals = {k: v["val"] for k, v in dsys.list("audio.").items()}
    assert (vals["audio.spdif"], vals["audio.pause_usb_loss"]) == ("0", "1")
    assert not dsys.raw("set", "audio.spdif", "1").ok
    assert dsys.get("audio.spdif") == "0"
    dsys.set("audio.filter", "nos")
    assert dsys.get("audio.filter") == "nos"


@MISSING
def test_missing_rows_are_hidden(ui):
    ui.page("audio")
    texts = ui.rows().texts()
    assert "S/PDIF output (3.5 mm)" not in texts and "Pause when USB DAC disconnects" not in texts
    assert "DAC filter" in texts and "Dynamic range enhancement" in texts
    ui.page("system")
    texts = ui.rows().texts()
    assert "USB DAC…" not in texts
    assert "USB storage…" in texts and "Bluetooth receiver…" in texts
    ui.goto("eq")
    texts = ui.rows().texts()
    assert "S/PDIF" not in texts and "USB DAC" not in texts
    assert "Headphones 3.5 mm" in texts and "Headphones 4.4 mm" in texts


@MISSING
def test_missing_mode_is_refused(stack, dsys):
    assert dsys.raw("mode", "usbdac", "once").kv.get("msg") == "not available with this kernel"
    assert stack.procs["discsys"].alive()
    assert not os.path.exists(os.path.join(stack.data, "mode.next"))


def test_nothing_missing_without_the_file(ui, dsys):
    assert dsys.state()["missing"] == ""
    ui.page("system")
    assert "USB DAC…" in ui.rows().texts()
    ui.goto("eq")
    assert "S/PDIF" in ui.rows().texts()
