# Mainline Linux (`make MAINLINE=1`)

One goal of discfw is to replace FiiO's 4.4.94 kernel with mainline Linux. A port to **Linux 7.4** has almost the same features as discfw on the stock kernel. It is a second build of this tree: `make MAINLINE=1` builds the same rootfs as `make`, plus Linux 7.4 in `/usr/lib/discfw/kernel/`. Releases and OTA updates contain only the stock-kernel image. CI builds the 7.4 image as an artifact.

The port reached feature parity in 2026-11 on a separate branch, but boots from NAND were not reliable. The fixes for the known causes are in the tree now. On 2026-12-21, the merged build started Linux 7.4 from NAND at each of 11 boots: 1 from the stock kernel and 10 reboots from Linux 7.4.

## Boot

1. FiiO's boot loader starts the stock kernel from mtd1. The stock kernel mounts the squashfs in mtd2 and runs `/linuxrc`. The port does not write mtd1.
2. If no trial image is armed, `/linuxrc` runs `/usr/lib/discfw/kernel/hop`. `hop` sets the flag `linux-trying` in `/usr/data/discfw/boot` and loads `discjump`. `discjump` is a module for the stock kernel that loads Linux 7.4 and jumps to it.
3. Linux 7.4 mounts the same squashfs from `/dev/mtdblock_bbt_ro2` and runs the same `/linuxrc`. This block device skips the bad blocks as the stock kernel does.
4. On Linux 7.4, `/linuxrc` starts the watchdog daemon and init.
5. 30 s after it starts, or at an orderly shutdown, the start script `S15mainline` removes the flag `linux-trying`.

If the watchdog resets the player while `linux-trying` is set, the next boot stays on the stock kernel. The boot after that tries Linux 7.4 again. Trial boots and OTA updates always run on the stock kernel. To get a one-shot rescue shell on the stock kernel, run `mainline/scripts/disc-boot rescue`.

The image keeps the 7.4 files in `/usr/lib/discfw/kernel/`:

| File | Use |
|---|---|
| `vmlinux.bin`, `entry`, `version` | Linux 7.4 without an initramfs, its entry address and its version |
| `discjump.ko`, `hop` | the module for the stock kernel and the part of `/linuxrc` that start Linux 7.4 |
| `modules/`, `modprobe` | the radio drivers, and the helper that loads a module when the kernel asks for one |
| `inittab.rescue`, `powerkey` | the rescue shell |
| `usbpower` | binds the USB gadget only while USB power is present |
| `bootlog` | while `/usr/data/discfw/boot/bootlog` exists, records the state of the UI, the daemons and the blocked tasks after each boot (open issue 1) |

The image also has `/etc/init.d/S15mainline`. On Linux 7.4 only, it writes the list of missing features, sets ALSA to PCM 0, starts `usbpower` and removes `linux-trying` (step 5).

An image without these files boots only the stock kernel. To go back to the stock kernel, write an image from `make`, for example with `make flash-update`. Releases and OTA updates are stock-kernel images, so an OTA update also removes Linux 7.4.

## How it works

- **Kernel:** kernel.org v7.4 with 66 patches in `mainline/package/disc-linux/`. The platform code comes from [datel-os/k1-linux](https://github.com/datel-os/k1-linux), a kernel for the Creality K1, which also has an X2000. The build stops if the kernel configuration lacks an option that the shared user space needs (`DEVMEM`, `COMPAT_32BIT_TIME`, `SQUASHFS_LZO`, `MIPS_O32_FP64_SUPPORT`, `MTD_BLOCK_BBT_RO`).
- **NAND:** a mainline SFC driver from the HiBy R1 (X1600) work, with support for the XT26G02C. Each partition gave the same bytes as on the stock kernel. The user data (UBIFS on UBI) mounted read-write. `mtdblock_bbt_ro` gives the bad-block-skipping block devices of the stock kernel, so `/fiio` (mtd4), `discflash` and `disc-verify` work on both kernels.
- **Audio:** a new `x2000-as` ASoC driver (AS-DMA → BAIC3) with fractional I2S clocks, and the mainline `cs43130` driver in dual-mono mode. The rates from 32 kHz to 384 kHz played correctly. discd sets the volume and the filter through the ALSA controls of the 2 chips; the codec driver powers them down 5 s after a stream.
- **Display and input:** new drivers for the X2000 DPU, the MIPI DSI glue, the ST77916 panel and the PWM backlight. Touch uses `cst816x`, and the buttons use `gpio-keys` (no hardware gestures: discsys times presses itself).
- **Radios:** `brcmfmac` and `hci_uart` are modules of the image. `S35radio` loads them after it checks FiiO's Wi-Fi calibration and Bluetooth patch in `/fiio`. The Cypress firmware comes from linux-firmware.
- **Power:** the 2 CPU threads, cpufreq from 200 MHz to 1200 MHz, and clocks and power rails off when idle. The battery current was approximately 85 mA when idle with the screen off and Wi-Fi on. The RTC keeps FiiO's marker, so both kernels read the same clock.

## One user space, two kernels

The programs and scripts find out at run time which kernel runs:

- Scripts source `/usr/lib/discfw/kernel.sh` (`KERNEL=stock|mainline`, `DAC_PCM`).
- discd uses FiiO's DAC ioctls when `/dev/cs43131` exists, else the `cs43130` ALSA controls. Without either, it runs the battery, jacks and USB only.
- discd sets the charger through I2C and reads the jacks through `/dev/mem`, the same on both kernels. The 7.4 fuel gauge driver uses the stock name `cw221X-bat`, so discd reads the same files.
- discsys and discui find the keys and the touch panel by the input device name: `x2000_key` and `cst816t` on the stock kernel, `gpio-keys` and `Hynitron…` on Linux 7.4. The player's own buttons send FiiO's gesture codes on the stock kernel and plain key codes on Linux 7.4; discsys reads both.
- The screen sleeps through FiiO's ioctls when `/dev/lcd_st77916` exists, else through a framebuffer blank.
- On Linux 7.4, `S15mainline` writes the features that the kernel lacks to `/run/discfw.missing`. On the stock kernel, there is no such file. Their settings read as their defaults, and the UI hides their rows and modes.

## Missing on Linux 7.4

- S/PDIF output.
- USB host (external USB DAC, keyboard, storage): the kernel has it, but there is no driver for the USB-C chip, so nothing turns on the 5 V output and the host role. Done by hand (`i2cset -y 2 0x1a 0x01 0x26`, then `host` to `/sys/class/usb_role/13500000.otg-role-switch/role`), a FiiO KA5 played at all its rates up to 768 kHz.
- The USB storage and USB DAC modes: the kernel has no mass-storage or UAC2 gadget function.
- The `wideband` DAC filter.

## FiiO files on Linux 7.4

Linux 7.4 loads no FiiO module. It uses only 2 FiiO files, from the recovery rootfs in mtd4 (mounted at `/fiio`). `S35radio` does a check of their SHA-256 before it loads the radio drivers. The goal is to remove the 2 files.

| File in `/fiio/lib/firmware/` | Use | Replacement |
|---|---|---|
| `wifi_bcm/nvram_ap6212a.txt` | The Wi-Fi board settings of the AMPAK AP6212A module: crystal, transmit power limits and power amplifier coefficients. `brcmfmac` loads it as `brcmfmac43430-sdio.fiio,snowsky-disc.txt`. | `brcm/brcmfmac43430-sdio.AP6212.txt` in linux-firmware (GPL-2.0+, Linaro 2018) is for the same module. It is not equal to FiiO's file. |
| `bt_bcm/BCM4343A1_001.002.009.1026.1055.hcd` | The Bluetooth patch for the ROM of the BCM43438A1 (AMPAK build `AP6212A1_CL1`, 26 MHz). `hci_uart` loads it as `BCM43430A1.hcd`. | None found. |

### Wi-Fi settings

The 2 files have the same crystal (26 MHz) and board type (0x0726). These values are different (FiiO's file, then the linux-firmware file):

- Maximum transmit power `maxp2ga0`: 80, then 90. The unit is 0.25 dBm, so 20 dBm, then 22.5 dBm.
- Power amplifier coefficients `pa2ga0`: `-215,5267,-656`, then `-168,7161,-820`.
- Power offsets for each rate: `cckbw202gpo`, `legofdmbw202gpo` and `mcsbw202gpo`.
- OFDM filter type: 18, then 7.
- Only FiiO's file has `glitch_based_crsmin`, `noccpwrlmt`, `ofdmdigfilttypebe` and 4 host interface entries (`hostrdy`, `hostwake`, `usbrdy`, `usbrdydelay`).

The power amplifier coefficients control the transmit power, so the linux-firmware file can give a different transmit power on the Disc. Before you use it, compare the 2 files on the player. Measure the throughput, the signal level at the access point and the battery current while Wi-Fi sends data.

### Bluetooth patch

linux-firmware has no patch for this chip. The patch of the Raspberry Pi 3 (`BCM43430A1.hcd` in the `bluez-firmware` of RPi-Distro) is for a 37.4 MHz crystal, so it is not correct for the Disc.

Without a patch, the chip runs its ROM firmware. But then `bcm_setup` in `hci_bcm` stops before it sets the UART speed, so Bluetooth stays at 115200 baud. This speed is too low for A2DP. To test the ROM firmware, change `bcm_setup` to set the speed (3 Mbaud) also when there is no patch. Then test the pairing, A2DP with each codec, Bluetooth and Wi-Fi at the same time, and the battery current.

### After the 2 files

When Linux 7.4 does not need the 2 files, it does not use mtd4. These parts are then the remaining blobs:

- The FiiO boot loader in mtd0 and the stock kernel in mtd1, which starts first (open issue 4).
- The Cypress Wi-Fi firmware and its CLM file, from linux-firmware (`LICENCE.cypress`).

## Open issues

1. **Black screen after a cold boot on battery power: not seen again.** In 2026-11, after a power-on without USB, the logo showed, and then the screen was black with the backlight on. The system ran, but the main loop of the UI did not run until USB was connected. On 2026-12-21, the UI came up at a cold boot on battery power. The cause of the failure is not known. To record the state of the system at such a boot, create `/usr/data/discfw/boot/bootlog`. Then each boot on Linux 7.4 writes `/usr/data/discfw/bootlog/N.log` for approximately 5 minutes. The 4 newest logs stay.
2. **The microSD card after a reboot: not seen again.** In one test, no card was found after two reboots on 7.4, but the card was out of the slot at that time. On 2026-12-21, a 1 TB SDXC card was found and mounted after each of 10 reboots from Linux 7.4. A possible cause, if a card is missing after a reboot: at each shutdown and reboot, Linux 7.4 sends the card an SD power-off notification (`mmc_sd_ops.shutdown` = `mmc_sd_suspend` → `sd_poweroff_notify`, in Linux since 5.17). The card slot of the Disc has no power switch (no `vmmc-supply`), so such a card stays powered and may not answer until a power cycle. Then, in `_mmc_sd_suspend`, do not send the notification on a restart when the host has no `vmmc` regulator.
3. Some fixes were not checked on the player:
   - The power-hold on battery power (5 s).
   - The microSD card on repeated cold boots.
   - The Power button in the rescue shell.
   - Rescue only after a watchdog reset.
4. The stock kernel still runs first and sets up the charger, the fuel gauge and the USB-C chip. To remove the stock kernel from the chain, 7.4 must have support for the battery profile of the fuel gauge and for the USB-C chip. Also, 7.4 must be written to mtd1. The writer of the flasher app can be the base for that write. Mask-ROM mode is still available to go back.
5. **The screen wakes more slowly than on the stock kernel.** The stock kernel keeps the panel powered in sleep mode, and a wake only sends the command to leave sleep mode. Linux 7.4 removes the power of the panel at each screen off. Thus, at each wake, it must apply power, reset the panel and send the 62 setup packets again. On 2026-12-21, the time from the Power button to the backlight was approximately 0.68 s. It was approximately 2 s before patches 0065 and 0066:
   - The DPU sent pixels while the panel got its setup packets, so the DSI host sent only 1 packet in each frame. Patch 0065 starts the DPU after the panel setup.
   - Patch 0066 removes the sleep command from the stock setup table, the wait of 200 ms after it, and the short waits after each packet. It also changes the wait after the wake command from 120 ms to 5 ms. discsys keeps the backlight off for a minimum of 120 ms after the panel comes on.

   The panel driver still needs 0.52 s. Of this time, 220 ms are fixed waits around the reset of the panel. Then discsys waits 120 ms and for the first frame of the UI before it turns on the backlight. The next step is a wake without a power cycle, as on the stock kernel. One test of that wake was done before the fix of the PWM driver (patch 0063): the backlight pulsed in sleep mode, and a wake took approximately 10 s and 2 presses of the Power button. Do this test again.
6. Not done: long playback tests, skip stress tests, and a suspend policy in user space.
7. In the 7.4 device tree, the hardware random number generator is disabled.

## Build and work on it

```
make MAINLINE=1
make MAINLINE=1 flash-update
```

The build goes to `output-mainline/`, so the 2 flavours do not share packages and both can exist at the same time. `scripts/docker-build` also builds this flavour when you set `MAINLINE=1`. Besides the inputs of the stock build, the build downloads the kernel.org v7.4 snapshot and the Cypress files of linux-firmware 20261124, and does a check of their SHA-256.

Kernel development (in `mainline/scripts/`):

- `disc-ml` builds the kernel from the snapshot and the patches in `output-mainline/disc-ml/`, with an initramfs, and boots it on the player from the stock kernel's rescue shell, without a write to the NAND. The initramfs also carries the build's modules and the Linux 7.4 boot files, so the image on the player can be either flavour. `disc-ml --build-only` only builds. `disc-kexec`, `disc-klog` and `disc-boot` are its parts: start a kernel through `discjump`, read the kernel log that survives a reset, and arm the rescue shell.
- To edit the patches: `kernel-tree DIR` makes a kernel git tree in DIR from the snapshot and the patches. The tag `v<version>` marks the snapshot. Commit your changes there, then `kernel-export DIR` writes each commit after that tag back as a patch.
- To move to a newer kernel: add a commit with the new snapshot on the old tag and tag it. Rebase the patches onto the new tag. Then set `DISC_LINUX_VERSION` and `DISC_LINUX_TAR_SHA256` in `disc-linux.mk` and run `kernel-export DIR`. `DISC_LINUX_TAR_SHA256` is the SHA-256 of the uncompressed tar, because git.kernel.org compresses the snapshots each time.

You must build each kernel for this player for MIPS32r2, with `MIPS_O32_FP64_SUPPORT`. A MIPS32r5 kernel does not work, because the CPU does not have the `eretnc` instruction. For the Power button and mask-ROM mode, refer to [HARDWARE.md](HARDWARE.md#mask-rom-mode-and-the-power-button).

## Credits and related work

- [datel-os/k1-linux](https://github.com/datel-os/k1-linux): a mainline kernel for the X2000 in the Creality K1. The port uses its platform, clock, interrupt, SMP, UART, MMC, I2C, watchdog and RTC code.
- [mgcrea/hiby-r1-linux](https://github.com/mgcrea/hiby-r1-linux): a mainline kernel for the HiBy R1 (X1600E). The HiBy R1 has the same CS43131, CST816 and AP6212 chips. The SFC driver also comes from this kernel.
- [goldelico/letux-kernel](https://github.com/goldelico/letux-kernel): `x2000.dtsi` and the upstream X2000 branches.
- The XT26G02C SPI NAND patch from OpenWrt.
