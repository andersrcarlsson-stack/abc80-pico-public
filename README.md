# abc80-pico

An emulator of the **ABC80** — the Swedish Z80 home computer from 1978 (3 MHz,
40×24 text, Luxor/DIAB) — running bare-metal on a **Raspberry Pi Pico 2**
(RP2350), with **DVI/HDMI video** straight out of the chip's HSTX peripheral.

Plug in a monitor and a keyboard and you have a real, usable ABC80 that boots to
its BASIC prompt.

## Features
- **Z80 core** written from scratch; runs the genuine ABC80 ROM BASIC.
- **DVI/HDMI output** via the RP2350 HSTX peripheral (640×480, 480×480 active),
  4 bpp packed-mono framebuffer. No external video hardware beyond a DVI sock.
- **ABC80 semigraphics**, per-character blink, and a blinking cursor.
- **Authentic ABCDOS virtual floppy** — `SAVE`/`LOAD` the real ABC-bus way, a
  multi-drive controller (`DR0:`–`DR1:`), and **flash persistence** so `DR0:`
  survives power-off. "HARDWARE WRITE PROTECT" on read-only drives.
- **50 Hz real-time-clock** interrupt and the authentic keyboard-interrupt path
  (Ctrl+C break works).
- Keyboard over UART (see below).

## Hardware
- **Raspberry Pi Pico 2** (RP2350, non-W).
- A **DVI breakout / "Pico DVI Sock"** on **GP12–19** (the fixed HSTX pins) + GND.
- A keyboard. USB on the target is disabled (it can't coexist with HSTX), so
  keystrokes come in over **UART0 (GP0 = TX, GP1 = RX, 115200 8N1)** — either from
  a host terminal through a USB-serial adapter, or from a **second Pico running the
  bundled keyboard adapter** (see below) so a real USB keyboard plugs straight in.

## Wiring

### Video — DVI/HDMI (GP12–19, fixed HSTX pins)
Use a **Pico DVI Sock / RP2350 DVI breakout** made for GP12–19 — it wires the
differential pairs and ground for you. The firmware drives the pins as:

| Pico GPIO | TMDS signal | | Pico GPIO | TMDS signal |
|-----------|-------------|-|-----------|-------------|
| GP12 | D0 +  | | GP16 | D2 + |
| GP13 | D0 −  | | GP17 | D2 − |
| GP14 | CLK + | | GP18 | D1 + |
| GP15 | CLK − | | GP19 | D1 − |

- **GND is required** — connect Pico GND to the sock's ground (a sock does this via
  adjacent pads; on a breadboard jumper a GND pin near the GP12–19 cluster).
- **+5 V** to the sock is optional but recommended (powers the monitor's hot-plug
  detect).

### Keyboard — UART0 (GP0/GP1, 115200 8N1)
Two options, same UART:

- **Host terminal (USB-serial adapter):** adapter TX → target **GP1 (RX)**,
  adapter RX → target **GP0 (TX)**, **GND ↔ GND**. Then `screen /dev/ttyUSB0 115200`.
- **Bundled keyboard adapter (second Pico):** adapter **GP4 (UART1 TX) → target GP1
  (UART0 RX)**, **GND ↔ GND**. Plug a USB keyboard into the adapter. Full wiring +
  power in [`keyboard-adapter/README.md`](keyboard-adapter/README.md).

### Power
Power the target Pico by USB, or feed **+5 V to VSYS/VBUS** with common ground. For
the fully laptop-free build (target + keyboard-adapter Pico both powered from one
bench supply), feed +5 V through a **Schottky diode** to each board's VBUS and tie
all grounds — details in the keyboard-adapter README.

## Keyboard adapter (optional second Pico)
[`keyboard-adapter/`](keyboard-adapter/) is a small standalone firmware for a
**second Pico 2 / Pico 2 W**: it acts as a **USB host**, reads a real USB keyboard,
and streams the keystrokes over UART into the target's UART0 RX — no host computer
needed. Swedish (sv_SE) layout with dead keys, AltGr, CapsLock, Ctrl+C break, and
typematic repeat. Build it with `cmake -DPICO_BOARD=pico2_w`; see
[`keyboard-adapter/README.md`](keyboard-adapter/README.md) for wiring and power.

## ROMs (bring your own)
The ABC80 system/BASIC ROM and the ABCDOS ROM are **Luxor copyrighted firmware
and are not included here.** Supply your own dumps and generate the headers:

```sh
python3 tools/make_roms.py  path/to/abc80.bin  path/to/abcdos.bin
#   abc80.bin  = 16384 bytes (0x4000)  ABC80 system + BASIC ROM
#   abcdos.bin =  4096 bytes (0x1000)  ABCDOS ROM
```

This writes `src/embedded_rom.h` and `src/embedded_dos_rom.h` (git-ignored). The
character ROM is already bundled as a small bitmap font.

## Build & flash
Needs the [pico-sdk](https://github.com/raspberrypi/pico-sdk) (`PICO_SDK_PATH` set).

```sh
python3 tools/make_roms.py abc80.bin abcdos.bin   # once (see above)
mkdir build && cd build
cmake -DPICO_BOARD=pico2 .. && make -j
# -> build/abc80-pico.uf2
```

Flash by holding **BOOTSEL** and dropping `abc80-pico.uf2` onto the `RP2350`
drive (or via SWD with a debug probe).

## Status
Hardware-verified on a Pico 2: boots to BASIC, video is stable, floppy
`SAVE`/`LOAD` persist across power cycles, keyboard and Ctrl+C break work.

## Credits & license
- Emulator code: MIT (see [LICENSE](LICENSE)).
- `lib/pico_hdmi/` — HSTX DVI driver, public domain (Unlicense).
- ABC80 ROMs — Luxor, **not distributed** (bring your own).

## Gallery

The whole thing on a breadboard — the ABC80 target Pico, the keyboard-adapter
Pico, and the DVI sock:

![Breadboard wiring](images/wiring-breadboard.jpg)

…and running: a real USB keyboard driving the ABC80, listing a disk directory on
the monitor — no host computer in sight:

![ABC80 running from a USB keyboard](images/abc80-running.jpg)
