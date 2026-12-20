// SN76477 "complex sound generator" — behavioural model of the ABC80 sound circuit.
//
// Portable (no Pico SDK, integer only) so the same code runs on the target and in host
// tools. The ABC80 drives the chip from a 74LS273 latch on I/O port 6; every other input
// is fixed by resistors/capacitors — those values are baked in as constants here.
// See docs/sound-sn76477.md for the control word and the component table.
//
//   Sn76477 snd; snd.init(22050);
//   snd.setControl(byte);            // whenever the Z80 does OUT 6,byte
//   snd.render(buf, n);              // n signed 16-bit mono samples
//
// For music the exact moment of each OUT 6 matters, also inside a sample: run(p, time) takes
// any length of time (Q16 samples) and writes a sample whenever one is complete.
#pragma once
#include <cstdint>

class Sn76477 {
public:
    void init(uint32_t sampleRate);
    void setControl(uint8_t v) {
        // Bit 0 rising = INHIBIT released: that is what fires the one-shot on the real chip.
        if ((v & 1) && !(ctrl & 1)) oneShotLeft = oneShotLen;
        // Start the VCO from empty when its pitch or the mixer changes (a simplification). Music
        // makes notes from thousands of pulses shorter than one VCO turn; with a free-running
        // VCO each pulse came out different, which sounded like static.
        if ((v ^ ctrl) & 0x3E) { vcoCap = 0; vcoUp = true; }
        ctrl = v;
    }
    void render(int16_t* out, uint32_t n) { run(out, n << 16); }
    void run(int16_t*& out, uint32_t timeQ16);

private:
    void    piece(int32_t dt);                  // dt: Q16 part of a sample, at most 1.0
    int16_t finish();                           // output stage, once per sample

    uint32_t rate = 22050;
    uint8_t  ctrl = 0;

    // Slow oscillator (~3 Hz) and noise clock: 32-bit phase accumulators (one cycle = 2^32).
    uint32_t slfPhase = 0, slfInc = 0;
    uint32_t noisePhase = 0, noiseInc = 0;
    uint32_t lfsr = 1;
    // VCO = a capacitor charging and discharging at a fixed rate between 0 and a top level; the
    // control voltage sets the top, so a low top = a high pitch. Full low-pitch swing = 65536.
    int32_t  vcoCap = 0, vcoStep = 0;
    bool     vcoUp = true;                      // charging = output high
    bool     altFlip = false;

    int32_t noiseLp = 0, noiseK = 0;            // pin 5/6 noise filter, Q16
    int32_t env = 0, attackK = 0, decayK = 0;   // pin 8 attack/decay capacitor, Q24
    int32_t oneShotLeft = 0, oneShotLen = 0;    // pin 23/24 one-shot, Q8 samples

    int32_t sampleTime = 0, sampleSum = 0;      // the sample being built, Q16
    int32_t dcPrevIn = 0, dcPrevOut = 0;        // output coupling (DC block)
    int32_t lp1 = 0, lp2 = 0, lpK = 0;          // loudspeaker softening
};
