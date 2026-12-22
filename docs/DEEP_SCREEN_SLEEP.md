# Deep screen sleep (removed)

This page tells about a function that discfw had for a short time on the stock kernel. It removed the power of the display panel while the screen was off. It decreased the battery current by approximately 7 mA, but the player became unstable. Thus, we removed it. The code is in commit `c08755f`.

**Do not add this function again before you find the cause of the failures.**

## Result

The test was on 2026-12-22 with the V2.73 kernel. The screen, playback, the DAC and Wi-Fi were off.

| State of the panel | Battery current (median) | Time to wake |
|---|---|---|
| Sleep mode, power and data link (DSI) on | 66 mA | 0.3 s |
| Power and data link off | 59 mA | 1 s |

- The test had 5 rounds, and each round measured the 2 states. The difference was 6.5 mA to 7 mA in each round.
- The current during playback was not measured.
- On Linux 7.4, the same change decreased the current from 57 mA to 49 mA in a test. The panel used 6 mA of this, and the data link used 2 mA ([MAINLINE.md](MAINLINE.md)).
- The stock firmware keeps the panel power and the data link on while the screen is off. This information is from the disassembly.

## Failures

These failures occurred in normal use on the same day:

- 2 times, the player shut down after the user tried to wake the screen.
- 1 time, the Bluetooth sound was distorted after a wake.
- 1 time, the clock of the player was also reset. The boot before this did not end with a normal shutdown.

The logs are in RAM, so there is no kernel log of a failure.

The earlier tests did not find this problem. They had approximately 20 wakes, 5 of them on battery power. No test had a wake during playback or with a Bluetooth headset.

## Possible causes

The cause is not known. These are the possible causes:

1. **A short voltage drop (most probable).** At a wake, GPIO PB18 turns on the panel power in one step. The current into the empty capacitors can decrease the supply voltage of other parts. This can explain a shutdown, incorrect data in RAM, distorted Bluetooth sound and a clock reset. We did not measure the supply voltage.
2. **An error in the blank code of the kernel.** `jz_mipi_dsi_blank_mode` turns off the clock of the DSI host, and then writes to the `PWR_UP` register of the DSI host. The result of a write without a clock is not known. The stock firmware does not use this code.
3. **A different problem.** The history of the player shows 5 normal shutdowns on that day, and the cause of some of them is not known. If the player shuts down again without this function, look for a different cause.

These causes are not probable:

- **The display engine writes to RAM.** The unblank code makes the same descriptors as at boot, with the write-back function off.
- **The module damages the kernel.** Its `struct module` has the same size as in the FiiO modules (0x160 bytes). It writes only 1 word, the flag.

A clock reset has 2 known causes: the RTC has no supply voltage, or the user holds Power for approximately 6 s (RTC reset). Thus, a clock reset alone does not show a voltage drop.

## How it worked

A power-down blank (`FBIOBLANK` with `FB_BLANK_POWERDOWN`) stops the display engine and the DSI link, and turns off the panel power. The usual unblank starts only the link again, and the screen stays dark.

The panel driver does the power-up and the panel setup only while a static flag is 0. It sets the flag at boot and never clears it. In V2.73, the flag is at `0x809ed6e4`. In V2.57, it is at `0x809ed6f4`. A small module cleared the flag, and the next unblank then did the full setup. The module got the address from the code of `panel_dev_power_on` and `panel_dev_set_sequence`. It was tested only on V2.73.

To turn off the panel power, discsys did these steps:

1. Load the module.
2. Start the scan-out again (read `test_fb_enable`) and wait 100 ms.
3. Open `/dev/fb0` and keep the file descriptor.
4. Send the power-down blank.

To wake the screen, discsys did these steps:

1. Send the unblank through the same file descriptor (approximately 0.5 s).
2. Wait 100 ms.
3. Do the usual wake: the sleep-out ioctl, the touch reset and the backlight.

**Trap:** while the panel power is off, do not open `/dev/fb0` and do not read `test_fb_enable`. The 2 operations write to the display engine while its clocks are off.

## Before a new try

- Measure the supply voltages with an oscilloscope during a wake on battery power.
- Keep the kernel log and the cause of each power-off in the flash memory.
- Test many wakes on battery power, during playback and with a Bluetooth headset.
- Compare with a test that turns off only the data link. The panel power then stays on. On Linux 7.4, this saved approximately 2 mA.
