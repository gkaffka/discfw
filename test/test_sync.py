import os
import pathlib
import stat
import subprocess

import pytest

from harness.clients import SysError
from harness.stack import TOP
from harness.util import until

pytestmark = pytest.mark.ui

HELPER = os.path.join(TOP, "board", "disc", "rootfs-overlay", "usr", "libexec", "discfw", "musicsync")


def test_sync_preview_confirm_modes_utf8_fsdir_and_ssh_key(make_stack, tmp_path):
    src = tmp_path / "server_music"
    (src / "A$AP Rocky" / "Album...").mkdir(parents=True)
    (src / "A$AP Rocky" / "Album..." / "01 Песня One.txt").write_bytes(b"track-one-data")
    (src / "A$AP Rocky" / "Album..." / "02 Track Two.txt").write_bytes(b"track-two-data")
    (src / "A$AP Rocky" / "Album..." / ".DS_Store").write_bytes(b"junk")
    (src / "A$AP Rocky" / "Album..." / "._01 Песня One.txt").write_bytes(b"appledouble")

    st = make_stack(
        copy_music=True,
        env={"DISC_SYNC_HELPER": HELPER},
        settings={
            "sync.host": "local",
            "sync.path": str(src),
            "sync.dest": "Synced...",
            "sync.mode": "update",
        },
    )
    ui, dsys = st.ui, st.sys

    # Populate Folders (fsdir) cache before syncing so we verify cache invalidation afterwards.
    ui.goto("folders")
    assert "Synced..." not in ui.rows().texts()

    # Navigate via Settings -> Library -> Sync from server
    ui.goto("settings")
    ui.tap_row("Library")
    ui.shot("settings-library-sync")
    ui.tap_row("Sync from server")
    assert ui.state()["page"] == "sync"
    ui.shot("settings-sync")

    # Preview detects the 2 real files (excluding .DS_Store and ._*) and prompts to confirm.
    ui.tap_row("Check for changes")
    ui.wait(lambda s: s["modalk"] == "confirm", what="sync confirm dialog")
    assert "Copy 2 files from local?" in " ".join(" ".join(t.split()) for t in ui.texts("top"))
    ui.shot("settings-sync-confirm")

    # Confirm starts rsync and copies both files (including UTF-8 + $ + ... paths) into $SD/Synced...
    ui.tapt("Sync")
    until(lambda: dsys.state().get("sync") == "done", "sync done")
    dst = pathlib.Path(st.music) / "Synced..." / "A$AP Rocky" / "Album..."
    assert (dst / "01 Песня One.txt").read_bytes() == b"track-one-data"
    assert (dst / "02 Track Two.txt").read_bytes() == b"track-two-data"
    assert not (dst / ".DS_Store").exists()
    assert not (dst / "._01 Песня One.txt").exists()
    ui.wait(lambda _: "Synced 2 files" in ui.rows().texts(), what="Synced 2 files status")
    ui.shot("settings-sync-done")

    # Folders view (fsdir cache) was invalidated and now shows the synced subfolder.
    ui.goto("folders")
    assert "Synced..." in ui.rows().texts()
    ui.goto("settings")
    ui.tap_row("Library")
    ui.tap_row("Sync from server")

    # Checking again reports Already in sync, even when FAT32/exFAT mtimes differ by hours,
    # and does not rewrite the existing file's mtime (no -t).
    t1 = dst / "01 Песня One.txt"
    shifted = t1.stat().st_mtime - 7200
    os.utime(t1, (shifted, shifted))
    ui.tap_row("Check for changes")
    until(lambda: dsys.state().get("sync") == "current", "already in sync")
    ui.wait(lambda _: "Already in sync" in ui.rows().texts(), what="Already in sync status")
    assert abs(t1.stat().st_mtime - shifted) < 2

    # Modify a source file's size: Add-only mode skips it, Update mode copies it.
    (src / "A$AP Rocky" / "Album..." / "01 Песня One.txt").write_bytes(b"track-one-updated-longer")
    dsys.set("sync.mode", "add")
    st.ui_barrier()
    ui.tap_row("Check for changes")
    until(lambda: dsys.state().get("sync") == "current", "add-only skips existing")

    dsys.set("sync.mode", "update")
    st.ui_barrier()
    ui.tap_row("Check for changes")
    ui.wait(lambda s: s["modalk"] == "confirm", what="update confirm dialog")
    ui.tapt("Sync")
    until(lambda: dsys.state().get("sync") == "done", "update sync done")
    assert t1.read_bytes() == b"track-one-updated-longer"

    # Mirror mode with 0 copies + 1 delete shows delete-only confirm, status, and deletes file.
    (src / "A$AP Rocky" / "Album..." / "02 Track Two.txt").unlink()
    dsys.set("sync.mode", "mirror")
    st.ui_barrier()
    ui.tap_row("Check for changes")
    ui.wait(lambda s: s["modalk"] == "confirm", what="mirror delete-only confirm dialog")
    confirm_text = " ".join(" ".join(t.split()) for t in ui.texts("top"))
    assert "Delete 1 removed file?" in confirm_text
    assert "Copy 0" not in confirm_text
    ui.tapt("Sync")
    until(lambda: dsys.state().get("sync") == "done", "mirror sync done")
    assert not (dst / "02 Track Two.txt").exists()
    ui.wait(lambda _: "Deleted 1 file" in ui.rows().texts(), what="Deleted 1 file status")

    # SSH public key viewer reads and displays the ed25519 key via discsys -> musicsync key.
    ssh_dir = pathlib.Path(st.data) / "ssh"
    ssh_dir.mkdir(parents=True, exist_ok=True)
    (ssh_dir / "sync_key").write_text("dummy-private-key\n")
    (ssh_dir / "sync_key.pub").write_text("ssh-ed25519 AAAAC3NzaC1lZDI1NTE5AAAAITestKey root@snowsky-disc\n")
    ui.tap_row("SSH public key")
    assert ui.state()["modalk"] == "info"
    info = " ".join(ui.texts("top"))
    assert "ssh-ed25519 " in info
    assert "sync_key.pub" in info
    ui.shot("settings-sync-key")
    ui.back()
    assert ui.state()["modal"] == 0


def test_sync_validation_and_injection_guards(make_stack, tmp_path):
    src = tmp_path / "music"
    src.mkdir()
    (src / "a.txt").write_bytes(b"hello")
    dst_root = tmp_path / "sd"
    dst_root.mkdir()

    def run_helper(verb="preview", **overrides):
        env = os.environ.copy()
        env.update(
            {
                "DISC_FAKE_HW": "1",
                "SYNC_ROOT": str(dst_root),
                "SYNC_SSH_DIR": str(tmp_path / "ssh"),
                "SYNC_LOCK": str(tmp_path / "musicsync.lock"),
                "SYNC_HOST": "local",
                "SYNC_PORT": "22",
                "SYNC_USER": "",
                "SYNC_PASS": "",
                "SYNC_PATH": str(src),
                "SYNC_DEST": "",
                "SYNC_MODE": "update",
            }
        )
        env.update(overrides)
        return subprocess.run([HELPER, verb], env=env, capture_output=True, text=True, check=False)

    # Invalid ports rejected directly by helper
    for bad_port in ("0", "65536", "abc", "-1", ""):
        res = run_helper(SYNC_PORT=bad_port)
        assert res.returncode != 0
        assert "error kind=config" in res.stdout, f"bad port {bad_port}: {res.stdout}"

    # Path traversal in SYNC_DEST rejected, while folder names containing '...' succeed
    for bad_dest in ("../escape", "sub/../escape", "/etc", ".."):
        res = run_helper(SYNC_DEST=bad_dest)
        assert res.returncode != 0
        assert "error kind=config" in res.stdout, f"bad dest {bad_dest}: {res.stdout}"
    ok_dots = run_helper(SYNC_DEST="Album...")
    assert ok_dots.returncode == 0
    assert "preview copy=1 del=0" in ok_dots.stdout

    # Option / rsync-daemon injection in SYNC_HOST and SYNC_USER rejected before rsync runs
    pwn = tmp_path / "pwned"
    for bad_host in (f"--rsh=touch {pwn}", "host::module", "bad host", "a@b", "bad/host", "bad'host"):
        res = run_helper(SYNC_HOST=bad_host, SYNC_USER="alice")
        assert res.returncode != 0
        assert "error kind=config" in res.stdout, f"bad host {bad_host}: {res.stdout}"
        assert not pwn.exists()

    for bad_user in (f"-e=touch {pwn}", "bad user", "a:b", "a/b", "a@b"):
        res = run_helper(SYNC_HOST="192.0.2.1", SYNC_USER=bad_user)
        assert res.returncode != 0
        assert "error kind=config" in res.stdout, f"bad user {bad_user}: {res.stdout}"
        assert not pwn.exists()

    # Missing user on remote host rejected
    res = run_helper(SYNC_HOST="192.0.2.1", SYNC_USER="")
    assert res.returncode != 0
    assert "error kind=config" in res.stdout

    # Leading-dash local source path does not inject an rsync option thanks to `--`
    dash_src = tmp_path / "-e-not-an-option"
    dash_src.mkdir()
    (dash_src / "song.txt").write_bytes(b"ok")
    res = run_helper(SYNC_PATH=str(dash_src))
    assert res.returncode == 0
    assert "preview copy=1 del=0" in res.stdout

    # discsys preflight also rejects missing config and invalid ports cleanly
    st = make_stack(
        copy_music=True,
        env={"DISC_SYNC_HELPER": HELPER},
        settings={
            "sync.host": "",
            "sync.path": "",
            "sync.port": "22",
        },
    )
    dsys = st.sys
    dsys.cmd("sync", "preview")
    until(lambda: dsys.state().get("sync") == "error", "missing config error")
    assert dsys.state().get("syncerr") == "config"

    dsys.set("sync.host", "local")
    dsys.set("sync.path", str(src))
    dsys.set("sync.port", "70000")
    dsys.cmd("sync", "preview")
    until(lambda: dsys.state().get("sync") == "error", "invalid port error")
    assert dsys.state().get("syncerr") == "config"


def test_sync_cancel_config_reset_and_power_mode_guards(make_stack, tmp_path):
    # A slow fake helper lets us deterministically test cancel, concurrent busy rejection,
    # config change during checking, and poweroff / mode-switch protection while syncing.
    fake_helper = tmp_path / "slow_sync"
    fake_helper.write_text(
        "#!/bin/sh\n"
        "trap 'exit 0' INT TERM\n"
        "case \"$1\" in\n"
        "  preview)\n"
        "    if [ \"${SYNC_DEST:-}\" = \"instant\" ]; then\n"
        "      echo 'preview copy=3 del=0'\n"
        "      exit 0\n"
        "    fi\n"
        "    sleep 30\n"
        "    ;;\n"
        "  run)\n"
        "    echo 'progress done=1 total=3 file=01.flac'\n"
        "    sleep 30\n"
        "    ;;\n"
        "esac\n"
    )
    fake_helper.chmod(fake_helper.stat().st_mode | stat.S_IXUSR | stat.S_IXGRP | stat.S_IXOTH)

    st = make_stack(
        copy_music=True,
        env={"DISC_SYNC_HELPER": str(fake_helper)},
        settings={
            "sync.host": "local",
            "sync.path": str(tmp_path),
            "sync.dest": "instant",
            "sync.mode": "update",
        },
    )
    dsys = st.sys

    # Preview reaches ready; changing config resets state and clears stale counts.
    dsys.cmd("sync", "preview")
    until(lambda: dsys.state().get("sync") == "ready", "ready")
    assert dsys.state().get("synccopy") == "3"
    dsys.set("sync.dest", "slow")
    until(lambda: dsys.state().get("sync") == "idle", "config change resets ready")
    assert dsys.state().get("synccopy") == "0"
    assert dsys.state().get("synctotal") == "0"

    # Config change while checking cancels the in-flight check.
    dsys.cmd("sync", "preview")
    until(lambda: dsys.state().get("sync") == "checking", "checking")
    with pytest.raises(SysError, match="already"):
        dsys.cmd("sync", "preview")
    dsys.set("sync.mode", "add")
    until(lambda: dsys.state().get("sync") == "idle", "config change cancels checking")

    # While syncing: poweroff is refused, mode storage is refused, and sync cancel stops cleanly.
    dsys.cmd("sync", "start")
    until(lambda: dsys.state().get("sync") == "syncing" and dsys.state().get("syncdone") == "1", "sync progress")

    with pytest.raises(SysError, match="Sync"):
        dsys.cmd("mode", "storage", "once")

    # poweroff returns ok from command handler but power_off() refuses and keeps discsys alive.
    dsys.cmd("poweroff")
    assert dsys.state().get("sync") == "syncing"

    dsys.cmd("sync", "cancel")
    until(lambda: dsys.state().get("sync") == "idle", "sync canceled")
    assert dsys.state().get("syncdone") == "0"
    assert dsys.state().get("synctotal") == "0"
