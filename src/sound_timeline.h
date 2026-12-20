// Plays OUT 6 writes back at the right moment. Portable: the same code runs on the Pico
// (audio_out.cpp, Core 1) and in the host harness.
//
// ABC80 music makes its notes by switching port 6 in a BASIC loop, so the moment of each
// OUT 6 matters. MemoryBus stamps every write with the Z80 clock (T-states, 2.9952 MHz) and
// queues it; here each audio block covers the next stretch of Z80 time, a little behind
// "now", and changes the SN76477's control word at the matching sample.
//
// The audio and the Z80 both run off the same crystal, so the two clocks only need a slow,
// inaudible trim (the I2S divider is not exact). After a break (flash write, start) the
// position is simply set again.
#pragma once
#include "memory.h"
#include "sn76477.h"

class SoundTimeline {
public:
    // sampleRate: the rate the samples are really played at.
    void init(uint32_t sampleRate) {
        tPerSample = (uint32_t)(((uint64_t)Z80_HZ << 12) / sampleRate); synced = false;
    }

#if SN76477_RAM
    __attribute__((section(".time_critical.sound_timeline"), noinline))
#endif
    void render(MemoryBus& bus, Sn76477& snd, int16_t* out, uint32_t n) {
        const uint32_t now = bus.soundClock();
        // T-states per block. Must be exact: an error here makes the trim below settle off target
        // (0.16 % once put the blocks 2 ms into the future: late pulses, heard as static).
        const uint32_t nominal = (n * tPerSample) >> 12;                  // n <= 1024
        int32_t err = (int32_t)(now - DELAY_T - (pos + nominal));         // > 0: we lag behind
        bool fresh = false;
        if (!synced || err > MAX_ERR_T || err < -MAX_ERR_T) {
            pos = now - DELAY_T - nominal; err = 0; synced = fresh = true; resyncs++;
        }
        const uint32_t span = nominal + err / 256;                       // at most 0.1 %: not heard
        // T-states -> Q16 samples, as a multiplication (a 64-bit division would run from flash).
        const uint32_t total = n << 16, scale = (total << 5) / span;       // n <= 1024
        uint32_t done = 0, ev; uint8_t v;
        while (bus.soundPeek(ev, v)) {
            int32_t dt = bus.soundAge(ev, pos);                          // T-states after pos
            // A stamp only holds 24 bits (5.6 s). Nothing can be from the future, so a write
            // that seems to be is a very old one (queued before the sound started): apply it now.
            if (bus.soundAge(ev, now) > (int32_t)Z80_HZ / 2) dt = 0;
            if (dt >= (int32_t)span) break;                              // belongs to a later block
            uint32_t at = dt <= 0 ? 0 : (uint32_t)(((uint64_t)(uint32_t)dt * scale) >> 5);
            if (at > total) at = total;
            if (dt < 0 && !fresh) late++;
            if (at > done) { snd.run(out, at - done); done = at; }         // also inside a sample
            snd.setControl(v);
            bus.soundPop();
        }
        if (bus.soundTakeOverflow()) snd.setControl(bus.getSoundControl());
        if (done < total) snd.run(out, total - done);
        pos += span;
    }
    uint32_t resyncs = 0;                                                // debug
    uint32_t late = 0;                        // debug: writes that arrived after their block (should stay 0)

private:
    static constexpr uint32_t Z80_HZ    = 2995200;
    // Blocks are refilled 0-17 ms after they fall due (polled once per video frame), so stay
    // this far behind: every write of the block has then been queued.
    static constexpr int32_t  DELAY_T   = Z80_HZ * 20 / 1000;
    static constexpr int32_t  MAX_ERR_T = Z80_HZ * 60 / 1000;
    uint32_t tPerSample = 0, pos = 0;         // tPerSample: Q12
    bool     synced = false;
};
