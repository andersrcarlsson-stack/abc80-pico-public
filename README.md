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
