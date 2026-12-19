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
#pragma once
#include <cstdint>

class Sn76477 {
public:
    void init(uint32_t sampleRate);
    void setControl(uint8_t v) {   // inline: called from the RAM-resident audio IRQ
        // Bit 0 rising = INHIBIT released: that is what fires the one-shot on the real chip.
        if ((v & 1) && !(ctrl & 1)) oneShotLeft = oneShotLen;
        ctrl = v;
    }
    void render(int16_t* out, uint32_t n);

private:
    uint32_t rate = 22050;
    uint8_t  ctrl = 0;

    // Oscillators: 32-bit phase accumulators (one full cycle = 2^32).
    uint32_t slfPhase = 0, slfInc = 0;          // slow oscillator, ~3 Hz
    uint32_t vcoPhase = 0, vcoIncHigh = 0, vcoIncLow = 0;
    uint32_t noisePhase = 0, noiseInc = 0;      // noise clock
    uint32_t lfsr = 1;
    bool     vcoPrev = false, altFlip = false;

    // Analogue-ish state, Q16 (65536 = 1.0).
    int32_t noiseLp = 0, noiseK = 0;            // pin 5/6 noise filter
    int32_t env = 0, attackK = 0, decayK = 0;   // pin 8 attack/decay capacitor
    uint32_t oneShotLeft = 0, oneShotLen = 0;   // pin 23/24 one-shot, in samples
    int32_t dcPrevIn = 0, dcPrevOut = 0;        // output coupling (DC block)
};
