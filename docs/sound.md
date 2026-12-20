# Sound

The ABC80 had a **Texas Instruments SN76477** "complex sound generator", driven by one 8-bit
output port (`OUT 6,x` from BASIC). The chip is long obsolete, so the firmware models it in
software and plays the result through a small I²S amplifier.

## The control word (port 6)

| Bits | Function | Values |
|---|---|---|
| 0 | On/off | 1 = on, 0 = off |
| 2–1 | VCO | 00 high pitch · 01 low pitch · 1x swept by the slow oscillator ("siren") |
| 5–3 | Mixer | 000 VCO · 001 noise · 010 SLF · 011 VCO+noise · 100 SLF+noise · 101 SLF+VCO · 110 SLF+VCO+noise · 111 silent |
| 7–6 | Envelope | 00 follows the VCO · 01 straight through · 10 one-shot · 11 VCO, alternating |

Try it: `OUT 6,65` = steady tone, `OUT 6,69` = siren, `OUT 6,0` = off.

The fixed resistors and capacitors around the original chip (noise filter, VCO range, slow
oscillator ≈ 3 Hz, one-shot ≈ 25 ms, attack ≈ 22 ms, decay ≈ 0.5 s) are constants in the model:
`src/sn76477.cpp`.

## Hardware path

`OUT 6` → model (22 050 samples/s, integer maths, ~1.5 % of one core) → each sample sent twice as a
standard 44.1 kHz 16-bit stream → two chained DMA channels → a PIO state machine making I²S
(**GP5 BCLK, GP6 LRC, GP7 DIN**) → **MAX98357A** class-D amp on 5 V → 4 Ω speaker.

**Volume:** a 10 kΩ pot, wiper through 1 kΩ to **GP28** (ADC2) with 100 nF to GND, read once per
frame and applied with a square-law curve so the knob feels even; fully left is silent.

## Notes

- There is **no audio interrupt**: Core 1 refills the finished DMA block once per video frame. An
  audio IRQ on Core 1 disturbed the video during floppy writes.
- The I²S starts about 3 s after power-on: started earlier, while the video was still starting up,
  the amp produced a burst of static.
- During a floppy SAVE the sound pauses briefly (the flash write needs a quiet bus).
- **Music:** ABC80 tunes are made by switching port 6 quickly in a BASIC loop, so the loop speed is the
  pitch. Every `OUT 6` is therefore stamped with the Z80's clock and played back at exactly that moment,
  about a tenth of a second later (`src/sound_timeline.h`). It depends on the Z80 running at the
  original 3 MHz.
- **The two pitches** come from the component values and the chip's data sheet: 640 Hz for "low"; "high"
  is a guess (2.8 kHz), as is the softening that imitates the small loudspeaker in the monitor. If you
  have a recording of a real ABC80, the constants to adjust are at the top of `src/sn76477.cpp`.
- Bench test without the model: build with `-DAUDIO_TEST_TONE=ON` for a plain 1 kHz tone.
