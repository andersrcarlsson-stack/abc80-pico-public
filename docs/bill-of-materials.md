# Bill of materials

Everything for one complete machine. References match the KiCad project in `hardware/pcb/`.
Part numbers are what the built board used; equivalents are fine where the spec column allows.

## PCB

| Qty | Ref | Part | Notes |
|---|---|---|---|
| 1 | — | **PCB**, 290 × 173.5 mm, 2 layers, 1.6 mm FR-4, 1 oz | Gerbers: `hardware/gerbers/abc80_single_gerbers_v2.zip` |

## Keyboard

| Qty | Ref | Part | Spec / part number |
|---|---|---|---|
| 55 | SW1–SW55 | Key switch, Cherry MX-compatible, **PCB-mount (5-pin)** | e.g. Cherry MX2A Black. The UPPER CASE switch (SW14) needs the LED-leg holes |
| 55 | — | Keycaps: 51 × 1u, 3 × 1.5u, 1 × 7u | Cherry profile; the custom set used is public, see [keyboard.md](keyboard.md) |
| 1 | ST55 | Stabiliser, Cherry-style, **7u**, PCB screw-in | e.g. Durock V3 screw-in with a **7u** wire |
| 55 | D1–D55 | Switching diode 1N4148W, **SOD-123F** | e.g. Diotec 1N4148W. **D14 is turned the other way** on the board: follow the print |
| 1 | U1 | **74HC154** 4-to-16 decoder, **SOIC-24 wide** (7.5 mm) | e.g. TI CD74HC154M96. Must be HC (3.3 V), not 74154 / LS |
| 1 | C1 | 100 nF ceramic, 1206, ≥ 16 V | e.g. Samsung CL31B104KBCNNNC |
| 1 | R1 | 330 Ω, 1206 | UPPER CASE LED |
| 1 | D56 | LED, red, 3 mm, through-hole | e.g. Kingbright WP710A10ID; mounted inside SW14 |

## Computer, video, debug

| Qty | Ref | Part | Spec / part number |
|---|---|---|---|
| 1 | A1 | **Raspberry Pi Pico 2** (RP2350, non-W) | soldered straight onto its pin headers |
| 2 | — | Pin header 1 × 20, 2.54 mm | for the Pico |
| 1 | — | Pin header 1 × 3, 2.54 mm | Pico SWD pads down to the board |
| 1 | J1 | **Pico DVI Sock** (HDMI socket + 270 Ω resistors) | soldered on with 2 × 1×5 + 1 × 1×2 pin headers |
| 1 | J4 | JST **S3B-PH-K-S** (PH 2.0 mm, 3 pins, right-angle) | SWD socket. Fit it **turned round** so it opens out of the rear edge (see build guide) |
| 1 | SW56 | Right-angle tactile switch 6 × 6 mm, THT (PTS645 footprint) | RESET, e.g. TE 1571610-2 |
| 1 | — | **Raspberry Pi Debug Probe** (or any CMSIS-DAP SWD probe) | flashing and debugging, through J4 |
| 1 | — | Cable with a JST PH 3-pin plug (PHR-3) for J4 | see the build guide for the wire order |

## Power

USB-C charger (5 V) → J2 → fuse F1 → power switch SW57 → +5 V rail. No regulator: the Pico makes
its own 3.3 V. The +5 V rail feeds the Pico (via a Schottky diode, so the Pico's own USB can be
plugged in too), the DVI Sock and the sound amp.

| Qty | Ref | Part | Spec / part number |
|---|---|---|---|
| 1 | J2 | **Adafruit 4090** USB-C breakout | screw it down (M2.5): the cable pulls on it |
| 1 | F1 | Resettable fuse, 1812, **1.5 A hold** | e.g. Littelfuse 1812L150/12DR (back side) |
| 1 | SW57 | Toggle switch, right-angle, M6 bushing | e.g. E-Switch 100SP1T2B4M6QE. Lever right (seen from the front) = on |
| 1 | C3 | 220 µF electrolytic, ≥ 10 V, 8 mm, 3.5 mm pitch | + on +5 V |
| 1 | D57 | Schottky diode 1N5819, DO-41 | +5 V → Pico VSYS |
| 1 | — | USB-C charger, 5 V ≥ 1.5 A, and cable | |

## Sound and volume

| Qty | Ref | Part | Spec / part number |
|---|---|---|---|
| 1 | U2 | **Adafruit MAX98357A** I²S amp (product 3006) or a pin-compatible copy | BCLK GP5, LRC GP6, DIN GP7 |
| 1 | — | Speaker 4 Ω, 3 W, 40 mm, ≤ 19 mm deep | e.g. OT480-B33. Sits face down under the space bar in the case |
| 1 | RV1 | Potentiometer 10 kΩ linear, Alps RK09K horizontal | e.g. Alps RK09K1110077. Volume knob, read on GP28 |
| 1 | R2 | 1 kΩ, 1206 | wiper → GP28 |
| 1 | C2 | 100 nF ceramic, 1206 | GP28 → GND |

## V24 (RS-232)

| Qty | Ref | Part | Spec / part number |
|---|---|---|---|
| 1 | U3 | **Adafruit 5988** RS-232 module (MAX3243, 9-pin female D-sub) | VIN on **3.3 V**, never 5 V |
| 1 | R3 | 1 kΩ, 1206 | module RX → GP1 |

The D-sub has the **PC pin order**, not the ABC80's:

| Signal | ABC80 port B | ABC80 plug | This plug | Pico |
|---|---|---|---|---|
| TxD | bit 3, out | 2 | 3 | GP0 |
| RxD | bit 0, in | 3 | 2 | GP1 (via R3) |
| CTS | bit 1, in | 5 | 8 | GP2 |
| RTS | bit 4, out | 4 | 7 | GP3 |
| DCD | bit 2, in | 8 | 1 | GP4 |
| DTR | always on | 1 | 4 | — (module DTR on GND) |
| GND | | 7 | 5 | GND |

The ABC80's ±12 V (plug pins 6 and 9) are not provided. To connect a PC: a USB-to-RS-232 adapter
with real RS-232 levels (not a 3.3 V TTL cable) plus a null-modem adapter. How the port works and
how to test it with a paperclip: [v24.md](v24.md).

## Mounting and case

| Qty | Part | Notes |
|---|---|---|
| 9 | M3 brass standoffs, 8 mm, male–female (e.g. Würth 971080354) | holes H1–H9; female end down, male end up through the PCB with a nut on top |
| 9 + 9 + 9 | M3 countersunk screws (from under the base), M3 nuts, M3 washers 0.5 mm | |
| 2 | M2 screws + 5 mm standoffs | DVI Sock mounting holes |
| 1 | 3D-printed case shell + 12 mm plywood base | see [case-3d-print.md](case-3d-print.md) |
| 4 | Wood screws ~3.5 × 16 mm | case sides into the edge of the base |
| 4 | Rubber feet, 15 mm × 6 mm | under the base; they lift the speaker grille off the table |
