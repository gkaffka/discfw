# Hardware

This page gives the facts about the FiiO Snowsky Disc that are important for discfw. Sources: the stock V2.57 device tree and kernel, measurements on a player that runs, and the [diskOS](https://github.com/b0hemia/diskOS) notes. **Open** marks a point that is not confirmed.

## Parts

| Part | Chip | Bus, address | Stock kernel interface |
|---|---|---|---|
| SoC | Ingenic X2000 | | |
| RAM | Winbond W63AH6NKB LPDDR3, 128 MiB | | 117.5 MiB for Linux |
| Flash | SPI NAND, 256 MiB: XTX XT26G02C on the player that we read, HeYangTek HYF2GQ4U on a different player | SFC | `/dev/mtd0`…`7`, `/dev/mtdblock_bbt_ro2` |
| DAC | 2× Cirrus CS43131, 1 for each channel | I2C-3 0x30 and 0x32, 400 kHz | `/dev/cs43131`, `/dev/cs43131c` |
| Charger | SG Micro SGM41513 | I2C-2 0x1a | `/dev/sgm41513` |
| Fuel gauge | CellWise CW2217 | I2C-2 0x64 | `/sys/class/power_supply/cw221X-bat` |
| USB-C controller | Awinic AW35615 (Type-C and PD) | I2C-2 0x22 | `/dev/aw35615`, sysfs |
| Screen | ST77916, 360×360 round, MIPI DSI | DPU + DSI | `/dev/fb0`, `/dev/lcd_st77916` |
| Backlight | PWM1 on PC1 | | `/sys/class/backlight/backlight`, levels 0–40 |
| Touch | Hynitron CST816T | I2C-1 0x15 | `/dev/input/event1`, `/dev/cst816t` |
| Buttons | GPIO | | `/dev/input/event0` (`x2000_key`) |
| Wi-Fi | AP6212 module = Broadcom BCM43438 | SDIO | `wlan0` (`bcmdhd.ko`) |
| Bluetooth | the same chip | UART0 (`ttyS0`), 3 Mbaud | `hci0` |
| microSD | | MSC2, 4-bit | `/dev/mmcblk0p1` |
| USB | USB-C, DWC2 OTG | | gadget (`configfs`), host (`usb_role`) |
| Console | UART3 (`ttyS3`), 115200 baud | | kernel console |

## SoC

- Ingenic X2000, XBurst II, 1.2 GHz. Linux sees 2 CPUs: 2 hardware threads of 1 core.
- The FPU has 64-bit registers (FP64) and IEEE 754-2008 NaN (NaN2008). The CPU has MSA 128-bit SIMD. Caches: L1 32 KiB + 32 KiB, L2 512 KiB (16-way). PRId: `0x00132000`.
- The CPU runs MIPS32r5 user code. The CPU does not have the kernel instruction `eretnc`, so you must build a kernel for MIPS32r2.
- All user programs must use the o32 hard-float FP64 NaN2008 ABI. The build checks each ELF file with `board/disc/check-abi.sh`.
- A 24 MHz crystal is the source of the clocks: APLL 1200 MHz (CPU), MPLL 1500 MHz, EPLL 1080 MHz (audio).
- The SoC has no GPU, no video decoder and no JPEG decoder. The CPU draws all graphics.
- On X2000 boards, the CPU voltage is fixed. The stock kernel has no cpufreq, no cpuidle and no thermal zones. When the CPU is idle, it stays at 1.2 GHz. A lower CPU clock does not decrease the battery current ([STOCK_KERNEL.md](STOCK_KERNEL.md#kernel-facts)).

## Flash

For the partitions (`mtd0`…`mtd7`) and the parts that discfw writes, refer to [DEVELOPMENT.md](DEVELOPMENT.md#flash-partitions).

- NAND: 2 KiB pages, 128 KiB blocks, 2048 blocks, ECC on the chip.
- FiiO's V2.57 and V2.73 kernels have the same chip tables. They support 21 chips of this size from 10 manufacturers. The flasher accepts all of these chips (`flasher-app/writer/chips.h`).
  - For each chip, the flasher uses the same ECC status and cache-read address width as that kernel.
  - On the 6 two-plane chips, it also sets the plane bit as that kernel does: column bit 12 = block bit 0.
  - At the start, the flasher reads the protection register (A0h) and the configuration register (B0h). Before it writes, it clears the protection bits. Before each step, it sets the ECC bit. At the end, it writes back the values that it read at the start.
- The stock kernel reads mtd2 through `mtdblock_bbt_ro`, which skips bad blocks.
  - A block is bad if byte 0 in the spare area of its first page is not FFh. The kernel reads this byte with ECC on.
  - The kernel keeps no bad-block table.
  - The flasher uses the same rule, so the kernel finds each image block at the position that it expects.
  - Bad blocks can be in the image area. On the player that we read, `mtd2` has bad blocks 220, 470, 720 and 970. `mtd4` has 1 bad block, and `mtd7` has 2. Block 220 starts at 27.5 MiB into `mtd2`.
- The flasher app writes only the used blocks. It does not write a block that already holds the same data. `discflash` (the update over USB or over Wi-Fi) writes only the blocks that are different.

## Boot chain

1. **Mask ROM** in the SoC. If you hold Volume Down at power-on and USB is connected, the mask ROM waits for a USB boot (`a108:eaef`). It does not check a signature.
2. **FiiO's boot loader** in mtd0: a U-Boot 2013.07 SPL, with no full U-Boot stage after it. The SPL starts the kernel directly.
   - It reads the update state at the start of mtd5. `ota:kernel2` selects the recovery kernel in mtd3, anything else the kernel in mtd1.
   - It loads a legacy uImage to the address in its header (`0x80F00000` for the stock kernel) and starts it at the header's entry point. It reads the size from the header and skips bad blocks, with the same rule as the stock kernel. It does not check a checksum or a signature, and it does not stop at the end of the partition.
   - It stops the watchdog and has no fallback: if the kernel hangs, the next boot starts the same kernel.
3. **Kernel** with a built-in device tree and this command line: `console=ttyS3,115200n8 quiet mem=128M@0x0 init=/linuxrc flashtype=nand root=/dev/mtdblock_bbt_ro2 rootfstype=squashfs ro reset_value=x`
4. **`/linuxrc`** from mtd2 (the discfw script), then BusyBox init.

FiiO signs its update files (ECDSA P-256). Thus the normal updater does not install a custom image. FiiO encrypts the content of the update files with a fixed key (AES-256-CBC, PBKDF2, password `fo123`). The stock restore of the flasher app uses this key to decrypt the update files.

## Mask-ROM mode and the power button

- **Enter:**
  1. Turn off the player.
  2. Hold Volume Down.
  3. Connect the USB cable.

  The screen stays black. Mask-ROM mode works with any content in the NAND.
- **Leave:** while USB is connected, the Power button has no effect.
  1. Disconnect the USB cable.
  2. Hold Power for approximately 6 seconds. This is the long-press reset of the RTC.
- If you hold Power for approximately 1 s, the player starts (RTC wake).
- A power-off while you hold Power can restart the player immediately. Thus discfw powers off only after you release the button.
- The watchdog counts the RTC clock input. If CPM `OPCR` bit 2 is set, this input is the 32768 Hz crystal. If not, it is 24 MHz divided by 512 = 46875 Hz. The stock kernel does not set this bit.
- After a kernel panic, the stock kernel restarts the player after 10 s.

## Audio

- Path: AS-DMA channel 3 → I2S3 (BAIC3) → the 2 DAC chips. ALSA device `hw:0,3`, `S32_LE`, 2 channels.
- The route `LO3_MUX = LI11` must be set. At boot, no route is set.
- The SoC is the I2S master. BCLK = 64 × sample rate. BCLK runs only during a stream. Each DAC uses its own PLL to make its master clock from a 22.5792 MHz crystal.
- The 2 CS43131 chips are in mono mode: 1 chip for each channel. Each chip drives its A and B outputs as + and −. This gives the 4.4 mm balanced output. The 3.5 mm output is single-ended.
- Plug detect: 3.5 mm = GPIO PB20, high while a plug is in the jack. 4.4 mm = the ADC of the SoC ([STOCK_KERNEL.md](STOCK_KERNEL.md#adc-jack-and-usb-detection)).
- The buttons of an inline remote on the 3.5 mm jack cannot be read. When you push them, no ADC channel or GPIO pin changes, and no interrupt occurs. The stock firmware also does not support them.
- S/PDIF (coaxial) output: the transmitter of the SoC on PC14 shares the 3.5 mm jack. It operates while the DAC amplifiers are off.
- DAC GPIOs: PA12 reset, PB05 analog mute, PB08 DAC power, PB09 and PB12 output amplifier enable. The stock driver controls these pins.
- PCM from 32 kHz to 384 kHz. The DACs also support DSD, but discfw does not use it.

## Screen and touch

- ST77916 panel, 360×360, round. The stock kernel drives it through the MIPI DSI host in video mode, with 1 data lane.
- The display engine (DPU) refreshes the panel at approximately 60 Hz.
- The panel is upside down in the player, so discui turns its output by 180°.
- `/dev/fb0` is 360×360, 32 bits per pixel (XRGB8888).
- Pins: PB18 panel power, PB25 panel reset, PC10 tearing signal (not used), PB19 panel vendor ID. There are 2 panel vendors, with the same init sequence.
- Backlight: PWM1 on PC1, levels 0–40.
- Touch: CST816T, IRQ PC21, reset PC22. The kernel contains touch firmware for the 2 panel vendors. At boot, it updates the firmware of the touch chip if necessary.

## Buttons and other GPIOs

| Pin | Use |
|---|---|
| PE31 | Power button |
| PB13, PB14 | Volume up, volume down |
| PB15 | Play |
| PB06 | microSD card detect |
| PB20 | 3.5 mm plug detect |
| PB00 | charger interrupt |
| PB01 | USB-C controller interrupt |
| PB02 | fuel gauge interrupt |
| PB27 | The charger driver sets it: 1 = USB host power (OTG boost), 0 = charge. **Open:** the device tree also lists PB27 as the tearing input of the panel. |
| PB24 | The stock firmware sets it low at start. **Open:** the purpose is not known. |

## Power

- SGM41513 charger. The stock profile: charge current 1.32 A, end voltage 4.35 V, safety timer 16 h.
- When you connect a power source, the charger sets its input current limit itself. On a PC port, the limit is 500 mA.
- CW2217 fuel gauge: capacity, voltage, current, temperature, cycle count.
- AW35615 USB-C controller. The stock kernel contains the full Type-C and Power Delivery logic.
- Battery capacity in mAh: **open**.
- The suspend function of the stock kernel does not work. Standby in discfw is a clean power-off. At the next start, discfw restores the queue, the position and the screen.
- For the registers, refer to [STOCK_KERNEL.md](STOCK_KERNEL.md#charger-sgm41513).

## Radio

- AP6212 module = Broadcom BCM43438, also known as BCM4343A1.
- Wi-Fi: 2.4 GHz only (802.11 b/g/n), through SDIO. Out-of-band IRQ on PD00, power on PD01.
- Bluetooth: on UART0 (`ttyS0`) at 3 Mbaud. Bluetooth power: PD20. Wake lines: PD21 and PD22.
- Wi-Fi and Bluetooth share 1 radio. If Wi-Fi power save is off, Bluetooth audio drops out ([STOCK_KERNEL.md](STOCK_KERNEL.md#other-workarounds)).

## microSD

- MSC2, 4-bit bus, high speed (approximately 47 MHz), no UHS.
- Measured read speed: approximately 5.8 MiB/s on a 1 TB exFAT microSD card. This is sufficient: 384 kHz 32-bit stereo uses 3 MB/s.
- The stock kernel has FiiO's exFAT driver and vfat. discfw mounts the microSD card read-only.

## USB

- USB-C with a DWC2 OTG controller. discfw uses it as a USB gadget: a serial port for the root shell.
- In USB storage mode, the gadget also gives the microSD card to the PC. In USB DAC mode, the gadget is only a UAC2 sound card.
- In Player mode, the port is also a USB host: for an external USB DAC, a hub, a keyboard, a mouse or USB storage. discfw does not use a mouse or USB storage at this time ([STOCK_KERNEL.md](STOCK_KERNEL.md#usb-host)).
- A USB-C hub with Power Delivery and a charger supplies the player. Thus the player charges while it is the USB host.
- The USB-C controller is dual-role. When a sink is attached, the charger supplies the port from the battery (5 V boost, PB27 = 1).
- We did a test with a FiiO KA5 (UAC2): 44.1–768 kHz; 16-bit, 24-bit and 32-bit ([STOCK_KERNEL.md](STOCK_KERNEL.md#usb-host)).
- In mask-ROM mode, the SoC enumerates as `a108:eaef`.
