# Keyboard

The board carries a full 55-key ABC80 keyboard with the original Swedish layout and the original
key codes. It is a plain matrix scanned by the Pico — no keyboard controller chip.

## Layout and keycaps

Four rows plus the space bar, 13 + 14 + 14 + 13 keys + space, as on the real ABC80:

```
 1  2  3  4  5  6  7  8  9  0  +  é  <
 UC Q  W  E  R  T  Y  U  I  O  P  Å  Ü  RETURN
 CTRL A  S  D  F  G  H  J  K  L  Ö  Ä  '  ←
 SHIFT Z  X  C  V  B  N  M  ,  .  -  SHIFT  →
                 [ space bar 7u ]
```
(UC = UPPER CASE, with a red LED inside the key.)

**Keycaps:** a custom printed set, **Cherry profile, PBT, dye-sublimated**, beige with orange
function keys, made at Yuzu Keycaps. The design is public — open it, copy it into your own editor
or order it as it is:
**https://yuzukeycaps.com/c/9bed0ec5-9027-437c-b986-164bda15c52e**

Sizes: 51 × 1u, 3 × 1.5u (RETURN and both SHIFT keys) and one **7u** space bar. The original
space bar is about 8u; 7u was chosen because 8u caps and stabilisers are hard to find.

**Switches:** any Cherry MX-compatible **PCB-mount (5-pin)** switch (the build used Cherry MX2A
Black, linear). The UPPER CASE switch needs the two LED-leg holes in its base for the 3 mm LED.
**Stabiliser:** one PCB-mount, screw-in, Cherry-style **7u** stabiliser for the space bar (the
build used a Durock V3 with a 7u wire; check that the wire is 7u, many sets ship 6.25u).

Measured on the built keyboard (above the PCB surface): cap bottom edge 10 mm; cap tops about
19.5 mm (number row), 17 (Q row), 16.5 (A row), 17 (Z row), 17.5 (space bar).

## How it is wired

- **Columns:** a 74HC154 (4-to-16 decoder) pulls one of 14 columns low. Its address lines A0–A3
  come from **GP8–GP11**.
- **Rows:** 4 row lines on **GP20, GP21, GP22, GP26**, with the Pico's internal pull-ups. A pressed
  key pulls its row low through **one diode per key**, so any number of keys can be held at once
  (full N-key rollover, no ghosting).
- **UPPER CASE lamp:** **GP27** through a 330 Ω resistor to the LED inside the key.

## How it is scanned (firmware: `src/keyboard_matrix.cpp`)

- Once per video frame (~60 Hz) on Core 1: 14 columns × ~30 µs settle time = ~0.4 ms. Only SIO pin
  access and a cycle-count wait, so it does not disturb the DVI output.
- 2-frame debounce, auto-repeat after 0.5 s at ~15 keys/s.
- Keys go into the same queue the emulated ABC80 keyboard interrupt reads, exactly like the real
  machine's keyboard port.

## Key codes

The codes are the real ABC80 table (Luxor reference book, fig. 6.2b, "Tangenternas koder"): four
codes per key — normal, SHIFT, CTRL, CTRL+SHIFT — in 7-bit Swedish ASCII (SIS 63 61 27), where
`{ | } ~ \`` mean `ä ö å ü é` and `[ \ ] ^ @` mean `Ä Ö Å Ü É`; `$` (0x24) shows as `¤`.

- **SHIFT** gives the upper symbol of each key.
- **UPPER CASE** is a letters-only lock (like the original): it turns letters into capitals and
  leaves digits and symbols alone. Its lamp is off at power-on.
- **CTRL+C** breaks a running BASIC program.
- `←` and `→` move the cursor (codes 0x08 and 0x09).

The full table is in `src/keyboard_matrix.cpp` (`MAP[4][14]`, one line per key).
