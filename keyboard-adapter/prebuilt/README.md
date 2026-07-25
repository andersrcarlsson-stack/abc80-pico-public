# prebuilt/ — uf2 #1: the debug-probe firmware

`debugprobe_on_pico2.uf2` turns the spare Pico 2 W into a **Raspberry Pi debug
probe** (SWD flash/debug of the target + a UART↔USB bridge). This is the *other*
role of the spare (uf2 #1); the keyboard adapter built in this repo is uf2 #2.
Kept here so it is never lost again.

- **Version:** `debugprobe-v2.3.1` (PROBE + UART bridge on uart1 @ 115200).
- **Family:** RP2350 (`rp2350-arm-s`).
- **Source:** the official Raspberry Pi releases —
  https://github.com/raspberrypi/debugprobe/releases (asset `debugprobe_on_pico2.uf2`).
- **License:** the debugprobe firmware is Raspberry Pi's, BSD-3-Clause. This is an
  unmodified upstream binary, redistributed for convenience.

## Flash it (mind the BOOTSEL power gotcha)
BOOTSEL is only sampled at power-on. If an always-on external +5 V keeps the board
powered, plugging USB won't reset it and BOOTSEL is ignored. So:

1. Fully unpower the spare (external +5 V **and** USB).
2. Hold **BOOTSEL**, then plug USB into the laptop → the `RP2350` drive mounts.
   (Or, leave it powered and briefly short **RUN / pin 30 → GND** while holding BOOTSEL.)
3. Drag `debugprobe_on_pico2.uf2` onto the drive. It reboots as the debug probe.

Probe wiring to the target: GP2→SWCLK, GP3→SWDIO, GP4→target RX (GP1),
GP5→target TX (GP0), GND↔GND. Console: `screen /dev/ttyACM0 115200`.
