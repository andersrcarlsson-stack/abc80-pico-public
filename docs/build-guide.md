# Build guide

Solder a few parts, test, go on. **Stop at the first step that fails.** Power off before soldering.
Parts and part numbers: [bill-of-materials.md](bill-of-materials.md).

**Order of risk:** U1 (a fine-pitch SOIC) is the hardest part, so it goes on first and is proven on
its own; if it fails, only a chip or a bare board is lost. **The key switches go on last**: they are
hard to desolder, so everything else must work first.

You need: a soldering iron with a fine tip, a multimeter (continuity + diode test + volts), a pair
of tweezers, an HDMI/DVI monitor, a 5 V USB-C charger, and either the Pico's USB cable or an SWD
debug probe for flashing.

## 0. Bare board
- Look for scratches, broken tracks, missing holes.
- Meter: **no connection** between GND and +5V, GND and +3V3, +5V and +3V3.

## 1. U1 alone (no firmware needed)
Solder **U1** (74HC154) and **C1**, then the **two 1 × 20 pin headers for A1, pins up**. No
sockets: the Pico is soldered onto these same pins in step 5, so keep them straight.
- Magnifier: every pin soldered, no bridges, pin 1 at the printed mark.
- Meter, power off: no beep between neighbouring U1 pins. Only pins 18–19 may beep (both GND).
- Feed **3.3 V** from any 3.3 V source to **A1 pin 36** and GND to an A1 GND pin (e.g. 38). U1 stays cool.
- Wire A0–A3 (**A1 pins 11, 12, 14, 15**) straight to GND (0) or 3.3 V (1) as in the table — no
  resistors needed, these are CMOS inputs; never leave one floating. **The chosen column reads 0 V,
  all the others 3.3 V.** Measure at switch hole 1: board front side up, rear edge away from you,
  it is the **left** of the two metal holes of that switch.

| Column | A3 A2 A1 A0 | Measure at | Column | A3 A2 A1 A0 | Measure at |
|---|---|---|---|---|---|
| 0 | 0 0 0 0 | SW1 | 7 | 0 1 1 1 | SW8 |
| 1 | 0 0 0 1 | SW2 | 8 | 1 0 0 0 | SW9 |
| 2 | 0 0 1 0 | SW3 | 9 | 1 0 0 1 | SW10 |
| 3 | 0 0 1 1 | SW4 | 10 | 1 0 1 0 | SW11 |
| 4 | 0 1 0 0 | SW5 | 11 | 1 0 1 1 | SW12 |
| 5 | 0 1 0 1 | SW6 | 12 | 1 1 0 0 | SW13 |
| 6 | 0 1 1 0 | SW7 | 13 | 1 1 0 1 | SW27 |

Hole 2 of each switch is not connected to anything yet: it goes to that key's diode.
**U1 fails?** Reflow the pins; then swap U1; then a new board.

## 2. Other small parts
The 55 diodes D1–D55 and the fuse F1 go on the **back side**; then R1, R2, R3 and C2 on the front.
- **D14 is turned opposite to the other 54.** Follow the printed mark on every diode: the bar on
  the diode is the cathode, which goes to the square pad / the printed bar.
- Diode test on each diode: about 0.5–0.7 V one way, nothing the other way.
- Meter: still no connection GND–+3V3 and GND–+5V.

## 3. The whole matrix, still without switches (optional)
If you have a spare Pico 2, you can prove all 55 keys now: flash it with the firmware and wire it to
the A1 header pins, pin for pin with the same numbers — **11, 12, 14, 15** (A0–A3), **26, 27, 29,
31** (rows), **32** (LED), **36** (+3.3 V) and one GND. Otherwise do this test in step 6 with the
board's own Pico.
- **Touch the two holes of each switch together with tweezers: that key, and only that key,
  appears.** All 55. (A wrong key = a bridge; a missing key = a diode, a U1 pin or a track.)
  SHIFT and CTRL show nothing on their own; UPPER CASE toggles the lamp signal at R1 (3.3 V / 0 V).

## 4. Power only (no Pico yet)
Solder **J2** (screw it down), **SW57**, **C3** (mind + and −) and **D57**.
- Meter, power off, SW57 both ways: no lasting connection +5V–GND (a short beep while C3 charges
  is fine) and VBUS (A1 pin 40)–GND.
- A meter's beep test can charge C3 backwards; a reading like −1.4 V on +5V with the switch off is
  just that. Discharge C3 with a resistor and measure again.
- Charger in, SW57 off: J1 pin 11 reads 0 V.
- SW57 on (**lever right**, seen from the front): about 5 V at J1 pin 11. Nothing gets warm.
- A1 pin 39 (VSYS): a little below 5 V. U2 pin 7: about 5 V. A1 pins 36 and 40: 0 V (no Pico yet).

## 5. The Pico, and flashing
**Check the new Pico 2 first:** plugged into a PC by USB it shows up as an **RP2350** drive.

Solder the **1 × 3 SWD header** and **J4**. J4 is the right-angle **S3B-PH-K-S fitted turned
round**, so its opening faces out of the rear edge — check the direction before soldering. Then,
power off, **lower the Pico over the A1 header pins** (its USB end at the USB end of the outline) and
solder all 40 pins. It cannot come off again without desoldering them, so steps 0–4 must all pass.
- Power on: A1 pin 36 and U1 pin 24 read about 3.3 V. Nothing gets warm.
- **Flash it.** Either:
  - **USB:** hold the Pico's BOOTSEL, plug in its USB cable, copy `abc80-pico.uf2` to the RP2350
    drive (a blank Pico does this by itself); or
  - **SWD** through J4 with a Raspberry Pi Debug Probe (or any CMSIS-DAP probe) and OpenOCD:
    `openocd -f interface/cmsis-dap.cfg -f target/rp2350.cfg -c "adapter speed 5000" -c "program build/abc80-pico.elf verify reset exit"`
- The Pico's LED blinks about once a second: the firmware runs.

**J4 cable**, wired for the turned socket (pins 1 and 3 swap compared with an upright socket):

| J4 plug (PHR-3) pin | Signal |
|---|---|
| 1 | SWDIO |
| 2 | GND |
| 3 | SWCLK |

Probe cables differ in colour: find GND with the meter (it beeps to the probe's USB shell). If
SWCLK and SWDIO are swapped the probe simply does not connect — nothing is harmed; swap and retry.

## 6. Picture
Power off, solder **J1** (the DVI Sock) with its pin headers.
- Monitor connected, power on: the ABC80 start screen and prompt. Steady for 10 minutes.
- Tweezer test on a few keys, now read by the board's own Pico (or all 55, if you skipped step 3).

## 7. RESET
Solder **SW56**.
- RESET restarts the ABC80.
- Hold BOOTSEL, tap RESET, release: the RP2350 drive appears on the PC (the Pico's own USB cable).
  RESET again brings the ABC80 back; showing the drive erases nothing.

## 8. V24
Solder **U3** (the RS-232 module). Check first that its VIN goes to +3V3, not +5V.
- D-sub pin 3 to pin 5: about −5.5 V (the transmit line at rest). Picture and keys still fine.
- **Paperclip test:** join D-sub pins 2 and 3 and run SOFTSIO + TESTSIO: what you type comes back.
  Step by step in [v24.md](v24.md).

## 9. Volume and sound
Test **RV1** before soldering: about 10 kΩ across the outer pins, smoothly 0–10 kΩ from the middle
pin. Solder it.
- A1 pin 34 (GP28) to GND: 0 V → 3.3 V as you turn **clockwise**.

Power off, solder **U2** (the amp) and connect the speaker. **Knob fully left** before power on.
- At the prompt: `OUT 6,65` = a steady tone, `OUT 6,69` = a siren, `OUT 6,0` = off. Turn the knob
  up slowly. The picture stays steady while it plays.

## 10. Key switches — last
- The stabiliser **ST55 goes in before SW55** (the space bar). Screw it in from the back with the
  washers; the wire must move freely.
- **SW14** (UPPER CASE) first, then the LED **D56** through it — check its direction.
- One switch per row, test them; then the rest. Press each switch flat against the board before
  soldering.
- Test every key, the UPPER CASE lamp, SHIFT+1 = `!`, and a fast roll over three letters (all
  three appear, in order).
- Fit the keycaps last.

## 11. Everything together
- Leave it running for an hour: picture, keyboard, sound.
- Type a short program, start a tone (`OUT 6,65`), `SAVE DR2:TEST`: the picture comes back after a
  short blink, the tone keeps going (a short break in it is normal).
- Power off, power on, `LOAD DR2:TEST`, `LIST`: the program is back.
- Standoffs on H1–H9; check that nothing on the back touches the base.

⚠️ **Never reset or power off during a SAVE.** The virtual floppy lives in the Pico's flash, and an
interrupted write can damage a drive.
