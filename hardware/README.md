# Hardware: the single ABC80-Pico board

One 2-layer PCB carries everything: the 55-key ABC80 keyboard (4 × 14 matrix, one diode per key,
74HC154 column decoder), a Raspberry Pi Pico 2, the DVI/HDMI output (Pico DVI Sock), SN76477-style
sound (I²S amp + speaker + volume knob), a V24/RS-232 port, USB-C power with a fuse and a power
switch, RESET, and an SWD debug socket.

| File | What |
|---|---|
| `gerbers/abc80_single_gerbers_v2.zip` | **The Gerbers that were ordered and work** (7 layers + PTH/NPTH drill) |
| `pcb/` | KiCad 9 project: schematic (5 sheets), PCB, project symbol + footprint libraries |
| `abc80_single_schematic.pdf` | The schematic as a PDF |
| `abc80_single_pcb_top.png` | Render of the top side |

## Ordering the PCB

Upload the Gerber zip to any PCB maker. Settings used for the boards that were built:
**2 layers, 1.6 mm FR-4, 1 oz copper, 290 × 173.5 mm.** Everything else at the defaults.

The KiCad file in `pcb/` is one small step newer than the Gerbers: the debug socket J4 has a
"turned" footprint (`JST_PH_S3B-PH-K_1x03_P2.00mm_Horizontal_Turned`) so that its drawing matches a
right-angle connector fitted facing out of the rear edge. Holes and copper are the same; only the
drawing differs. Use the zip for ordering.

## Parts and assembly

- Parts list with part numbers: [`../docs/bill-of-materials.md`](../docs/bill-of-materials.md)
- Step-by-step assembly and test (solder a few parts, test, go on): [`../docs/build-guide.md`](../docs/build-guide.md)

## Footprints

- `pcb/abc80_lib/` — this project's own symbols and footprints (Pico 2, Pico DVI Sock, the Adafruit
  modules, the power switch, the turned JST socket). Same licence as the rest of the hardware.
- `pcb/footprints/` — **only the three keyboard footprints this board uses** (Cherry MX PCB-mount
  switch 1u and 1.5u, 7u stabiliser). They come from a third-party keyboard footprint library whose
  origin is not recorded; they are included so the project opens and checks cleanly. If you are
  the author, please get in touch and the credit (or the files) will be fixed.
- Everything else is from KiCad's standard libraries.

## Licence

The hardware design (KiCad files, Gerbers, drawings) is licensed under the
**CERN Open Hardware Licence Version 2 – Permissive (CERN-OHL-P-2.0)**; see `LICENSE` in this
folder. The firmware is MIT (top-level `LICENSE`).
