# abc80-pico

A new **ABC80** — the Swedish Z80 home computer from 1978 (Luxor, 3 MHz, 40 × 24 text) — on **one
PCB**: a full 55-key ABC80 keyboard, a **Raspberry Pi Pico 2** (RP2350) running an emulator of
the whole machine, **DVI/HDMI video**, **SN76477-style sound**, an **ABCDOS virtual floppy** in
flash, and a V24 port. Plug in a monitor and a USB-C charger and it boots to ABC80 BASIC.

Everything needed to build one is here: firmware, KiCad design and Gerbers, parts list, a
step-by-step build guide, the keycap design, and a 3D-printable case (not tested yet).

![the ABC80-Pico board running, listing a floppy](images/abc80-pcb-running.jpg)

## Why?

Because good old Swedish technology deserves a life extension. The ABC80 came out in 1978, and
the originals are not getting any younger. Neither are the engineers who grew up with them.

Raspberry Pi says the Pico 2 will
[stay in production until at least January 2040](https://www.raspberrypi.com/products/raspberry-pi-pico-2/).
By then the ABC80 will be 62, and through this little project, spare parts will still be in stock.
Few of us can say the same.

It also turns out to be an excellent retirement hobby: there is soldering, there is BASIC, and
nobody asks for a status report.

## What it does

- **Z80 emulator** written from scratch, running the genuine ABC80 ROM BASIC.
- **DVI/HDMI 640 × 480** straight from the RP2350's HSTX peripheral (no video chip), with the ABC80
  character set, semigraphics, per-character blink and the cursor.
- **The real keyboard:** 55 keys in the original layout and with the original key codes, scanned
  as a diode matrix (full N-key rollover), UPPER CASE lamp, Ctrl+C break.
- **Sound:** a software model of the SN76477 chip (`OUT 6`), I²S to a small class-D amp and
  speaker, with a volume knob.
- **Virtual floppy:** the real ABCDOS ROM talks to an emulated disk controller; `SAVE`/`LOAD` on
  three writable drives (plus an optional read-only one), saved in flash, kept across power-off.
- **50 Hz real-time clock**, RESET button, SWD debug socket, USB-C power with a fuse and switch.
- **V24 (RS-232) port**, driven bit by bit from the emulated PIO exactly like the original, so
  period V24 software runs on it (tested with SOFTSIO at 1200 baud).

## Building one

| Step | Where |
|---|---|
| Order the PCB | [`hardware/`](hardware/) — Gerbers (2 layers, 290 × 173.5 mm) and the KiCad project |
| Buy the parts | [`docs/bill-of-materials.md`](docs/bill-of-materials.md) |
| Keycaps | [`docs/keyboard.md`](docs/keyboard.md) — the custom set is public and can be ordered as it is |
| Assemble and test | [`docs/build-guide.md`](docs/build-guide.md) — solder a few parts, test, go on |
| Firmware | below |
| Case | [`docs/case-3d-print.md`](docs/case-3d-print.md) — print-ready STL, about $50 in resin |

More: [floppy user guide](docs/floppy.md) · [sound](docs/sound.md) · [V24](docs/v24.md) ·
[lessons learned on the RP2350](docs/lessons-rp2350.md) ·
[could it have the ABC-bus?](docs/abc-bus.md).

## Firmware

Needs the [pico-sdk](https://github.com/raspberrypi/pico-sdk) (2.x, with `PICO_SDK_PATH` set) and
an ARM GCC toolchain.

### ROMs — bring your own

The emulator runs the original ABC80 ROMs. They are Luxor's copyrighted firmware, so they are
**not included** here. You need five files, 4096 bytes each:

| File | What it is | Address in the ABC80 |
|---|---|---|
| `ABC80-ZA3506-9913.bin` | system + BASIC, ROM 1 of 4 | 0x0000–0x0FFF |
| `ABC80-ZA3507-9913.bin` | system + BASIC, ROM 2 of 4 | 0x1000–0x1FFF |
| `ABC80-ZA3508-9913.bin` | system + BASIC, ROM 3 of 4 | 0x2000–0x2FFF |
| `ABC80-ZA3509-9913.bin` | system + BASIC, ROM 4 of 4 | 0x3000–0x3FFF |
| `ABCDOS80.bin` | ABCDOS, the floppy ROM | 0x6000–0x6FFF |

ZA3506–ZA3509 are the four ROM chips on the ABC80 board. **9913** is the ROM version; there are
others (10042, 11273), but 9913 is the one this project is built and tested with.

1. **Find the files.** Read them out of your own ABC80, or look around on
   [abc80.net](https://www.abc80.net/archive/), the Swedish ABC80 archive, which is a good source of
   information about the ROMs.
2. **Make a folder** called `roms` in the top folder of this project and put the five files in
   it, named exactly as in the table. Git ignores this folder.
3. **Run the tool** from the top folder of this project:
   ```sh
   python3 tools/make_roms.py roms
   ```
4. **Check the answer.** It should say `OK` for all five files:
   ```
   Checking the ROM files:
     ABC80-ZA3506-9913.bin    OK
     ABC80-ZA3507-9913.bin    OK
     ABC80-ZA3508-9913.bin    OK
     ABC80-ZA3509-9913.bin    OK
     ABCDOS80.bin             OK
   wrote src/embedded_rom.h (16384 bytes)
   wrote src/embedded_dos_rom.h (4096 bytes)
   ```
   A `WARNING` means the file is not the tested version. It is used anyway, but may not work.

The build below puts the ROMs into the firmware. You only do this once. The character ROM (the font) is
already included.

### Disk images — bring your own

These are 160 KB ABCDOS images, e.g. from the abc80.net archive:
```sh
python3 tools/img2header.py system.img embedded_disk_image src/embedded_disk_image.h "DR0: system disk"
```
Without one the firmware still runs, but without floppy drives. See [docs/floppy.md](docs/floppy.md).

### Build

```sh
mkdir build && cd build
cmake -DPICO_BOARD=pico2 .. && make -j
# -> build/abc80-pico.uf2  (and .elf)
```
### Flash

Hold the Pico's BOOTSEL, plug in its USB cable and copy `abc80-pico.uf2` to the RP2350
drive — or use an SWD probe on the board's J4 socket (see the build guide).

### Pins

| GPIO | Use |
|---|---|
| GP0–GP4 | V24: TxD, RxD, CTS, RTS, DCD (RS-232 module) |
| GP5, GP6, GP7 | I²S to the amp: BCLK, LRC, DIN |
| GP8–GP11 | keyboard column address A0–A3 (74HC154) |
| GP12–GP19 | DVI/HDMI (HSTX, fixed pins) |
| GP20, GP21, GP22, GP26 | keyboard rows |
| GP27 | UPPER CASE lamp |
| GP28 | volume knob (ADC2) |

### How it fits together

- **Core 0** runs the Z80 at the original 3 MHz (2.9952 MHz, cycle-counted) and raises the ABC80's keyboard
  interrupt (one per key) and the 50 Hz NMI, both paced by the video frame.
- **Core 1** feeds the HSTX video from a 4 bpp framebuffer, renders the screen from video RAM,
  scans the keyboard matrix and refills the sound DMA — all paced by the video frame.
- **Everything that runs all the time is in RAM**, on both cores, so the flash chip is silent unless a
  floppy is used. That matters for a steady picture, see [lessons learned](docs/lessons-rp2350.md).
- Floppy writes park Core 1 in RAM with the video paused (a short blink per SAVE), because the
  RP2350 needs a quiet bus to write its flash.

## Status

Built and running on the PCB: video, keyboard, sound, volume, floppy (saves survive power-off),
RESET, V24, the original 3 MHz speed, and music programs.

## The board

![the finished board from above](images/abc80-pcb-top.jpg)

The Pico 2 and the HDMI socket sit behind the keyboard; along the rear edge, from left to right:
the V24 D-sub, the Pico's own USB, the SWD debug socket, HDMI, RESET, the volume knob, the power
switch and the USB-C power input. The speaker is loose here; in the case it sits face down in the
base under the space bar.

## Licences

- **Firmware:** MIT — see [LICENSE](LICENSE).
- **Hardware design and documentation** (`hardware/`, `case/`, `docs/`): **CERN-OHL-P-2.0** — see
  [hardware/LICENSE](hardware/LICENSE).
- `lib/pico_hdmi/` — HSTX DVI driver, public domain (Unlicense).
- ABC80 and ABCDOS ROMs and disk images — Luxor and others, **not distributed**.

"ABC80" and "Luxor" are used only to say what this is compatible with; this project is not
affiliated with or endorsed by their owners.
