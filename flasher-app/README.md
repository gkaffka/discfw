# discfw-flasher

[![OmniPackage repositories badge x86_64](https://repositories.omnipackage.org/discfw-flasher/stable/badge.svg)](https://repositories.omnipackage.org/discfw-flasher/stable/install.html)
[![OmniPackage repositories badge aarch64](https://repositories.omnipackage.org/discfw-flasher/stable-aarch64/badge.svg)](https://repositories.omnipackage.org/discfw-flasher/stable-aarch64/install.html)

One program for Linux, macOS and Windows. It installs discfw on the FiiO Snowsky Disc, updates discfw, or puts the
stock firmware back. To open a window, start it without arguments. To use it in a terminal, give it a command.

## What it does

| Task | Player | Time |
|---|---|---|
| Install discfw | in mask-ROM mode | 1–2 minutes |
| Update discfw | runs discfw in Player mode | 1–2 minutes |
| Restore stock | in mask-ROM mode | approximately 3 minutes (estimate) |

To put the player into mask-ROM mode:

1. Turn off the player.
2. Hold Volume Down.
3. Connect the USB cable.
4. After 3 seconds, release Volume Down. The screen stays black.

After a full write:

1. Disconnect the USB cable.
2. Hold Power for approximately 6 seconds.

Each task writes only the system partition (`mtd2`). The flasher never writes the boot loader, the kernels or the
recovery system. If a write fails, do the write again in mask-ROM mode.

The macOS and Windows binaries and the discfw image `discfw-VERSION.squashfs` are in the [latest release](https://github.com/olegantonyan/discfw/releases/latest). For Linux, refer to [packages](#linux-packages). For nightly builds, refer to [DEVELOPMENT.md](../docs/DEVELOPMENT.md#nightly-builds).

## Commands

```
discfw-flasher install IMAGE      full write in mask-ROM mode
discfw-flasher update IMAGE       update a player that runs discfw
discfw-flasher restore-stock      full write of FiiO's system that goes with the player's kernel (--zip FILE: use a downloaded FiiO update)
discfw-flasher probe              mask-ROM mode, read only: check the player, write nothing
discfw-flasher check IMAGE        check an image file
discfw-flasher udev --install     Linux: allow USB access without root
discfw-flasher gui IMAGE          open the window with an image already chosen
```

`IMAGE` is a discfw image (`*.squashfs`). It is `discfw-VERSION.squashfs` from a release, `discfw-DATE-COMMIT.squashfs` from the nightly release, or `output/images/rootfs.squashfs` from your own build. If you use `--latest` instead of `IMAGE`, the flasher downloads the newest stable image from GitHub. `--nightly` downloads the newest nightly image. In the window, select **Download the newest image from GitHub**, select **Stable** or **Nightly**, and click **Download**. To skip the question before a write, add `--yes`.

## How a full write works

1. The boot ROM loads a RAM loader from diskOS and our writer (`writer/`).
2. The writer accepts only a NAND chip that FiiO's stock kernel supports. Then it uses SHA-256 to make sure that the
   kernel is FiiO's V2.57 or V2.73 and the recovery system is FiiO's (recovery 18). If they are not, the writer stops
   before it writes anything.
3. The flasher uploads the image. It sends only the used part, approximately 22 MB for discfw. The writer checks the
   SHA-256 of the image. A stock system goes only with the kernel of the same version: restore-stock writes the system
   of the version that the writer found, and downloads FiiO's update for it if necessary. With `--zip`, a FiiO update
   of the other version is refused before anything is written.
4. The writer finds bad blocks with the rule of the stock kernel. Thus, the kernel finds each block where it expects
   it. The writer skips blocks that already contain the same data, and writes the other blocks. It reads back each
   block that it wrote. If the stock kernel refuses the ECC status of a page, the writer writes that page again.
5. At the end, the writer reads back all of the image and checks its SHA-256.

The writer works in short steps. Thus, the program shows the real progress and knows when the write is complete.

## Update

The flasher copies the image to the player. The player starts the
image one time from `/usr/data`. Then `discflash` writes only the blocks that changed. The player must be in Player
mode, because USB DAC mode has no console. On Windows, the player must run a discfw image built on 2026-12-02 or later
(USB class `0xef 02 01`).

## USB access

- Linux: the package installs `udev/70-discfw.rules`. Without the package, the window asks to install the rule. You can also run `discfw-flasher udev --install`.
- macOS: you do not have to install anything.
- Windows: the window asks to install Microsoft's WinUSB driver for mask-ROM mode. For this, you must have administrator rights.

## Linux packages

Packages for Debian, Ubuntu, Fedora, openSUSE, AlmaLinux, Rocky Linux, Mageia, Arch and Manjaro: [x86_64](https://repositories.omnipackage.org/discfw-flasher/stable/install.html), [aarch64](https://repositories.omnipackage.org/discfw-flasher/stable-aarch64/install.html). Each release updates them. Choose your distribution on that page and do the steps. The package adds the udev rule, a menu entry and the icon.

Linux Mint uses the Ubuntu packages, and LMDE uses the Debian packages. Choose the release that your Mint release uses as its base:

| Mint | Packages |
|---|---|
| Mint 23 | Ubuntu 26.04 |
| Mint 22 | Ubuntu 24.04 |
| Mint 21 | Ubuntu 22.04 |
| Mint 20 | Ubuntu 20.04 |
| LMDE 6 | Debian 12 |
| LMDE 7 | Debian 13 |

### Window

The CPU draws the window ([Slint](https://slint.dev)), so the window works with all graphics drivers. The window needs an X11 or a Wayland desktop. At start, the flasher loads libX11, libXcursor, libXi and libxkbcommon-x11 (X11), or libwayland-client and libxkbcommon (Wayland). The command line works without a window (`discfw-flasher --help`).

## Build

You must have Rust 1.95 or newer.

```
cargo build --release                         # target/release/discfw-flasher
cargo build --release --no-default-features   # command line only, no window
cargo test                                    # tests
make -C writer test                           # the writer on a simulated NAND
make -C writer install                        # rebuild the writer (Buildroot cross compiler)
omnipackage build --distros debian_13         # Linux package (.omnipackage/, podman or docker)
scripts/make-icons                            # packaging/icon.svg → icon.png, .ico, .icns (inkscape, Pillow)
```

## License

GPL-3.0-or-later. The window uses Slint under GPL-3.0. For the payloads, refer to `crates/core/payload/README.md`. The flasher uses the same lock file as
diskOS. Thus, only 1 program at a time uses the player.
