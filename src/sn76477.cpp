// SN76477 behavioural model — see sn76477.h and docs/sound-sn76477.md.
//
// Frequencies/times come from the ABC80 component values (fig. 5.18) through the
// datasheet's rough formulas. Values marked TUNE are educated guesses: set them by ear
// against a recording of a real ABC80 when one is available.
#include "sn76477.h"
#include <cmath>

// On the Pico the per-sample loop runs from RAM (flash-resident code on Core 1 stalls
// the video); the host build leaves it alone.
#if SN76477_RAM
#define SN_RAM __attribute__((section(".time_critical.sn76477_render"), noinline))
#else
#define SN_RAM
#endif

namespace {
// --- fixed parts on the ABC80 board -----------------------------------------------
constexpr double SLF_HZ        = 0.64 / (220e3 * 1e-6);    // pin 20/21: 220k, 1 uF  -> ~2.9 Hz
constexpr double VCO_HIGH_HZ   = 0.64 / (100e3 * 10e-9);   // pin 18/17: 100k, 10 nF -> 640 Hz
constexpr double VCO_LOW_HZ    = VCO_HIGH_HZ / 4.0;        // TUNE: pin 16 at ~2 V via divider
constexpr double NOISE_CLK_HZ  = 10000.0;                  // TUNE: pin 4, 47k
constexpr double NOISE_LP_HZ   = 1.28 / (330e3 * 390e-12); // pin 5/6: 330k, 390 pF -> ~10 kHz
constexpr double ATTACK_S      = 2.2e3 * 10e-6;            // pin 10/8: 2.2k, 10 uF -> 22 ms
constexpr double DECAY_S       = 47e3  * 10e-6;            // pin 7/8:  47k, 10 uF  -> 0.47 s
constexpr double ONE_SHOT_S    = 0.8 * 330e3 * 0.1e-6;     // pin 24/23: 330k, 0.1 uF -> 26 ms

constexpr int32_t ONE = 65536;                             // Q16 1.0
constexpr int32_t OUT_GAIN = 24000;                        // Q16 level -> int16 sample

uint32_t phase_inc(double hz, uint32_t rate) { return (uint32_t)(hz * 4294967296.0 / rate); }
int32_t  rc_k(double tau_s, uint32_t rate)   { return (int32_t)(ONE * (1.0 - std::exp(-1.0 / (tau_s * rate)))); }
int32_t  lp_k(double fc, uint32_t rate)      { return (int32_t)(ONE * (1.0 - std::exp(-6.283185307 * fc / rate))); }
}

void Sn76477::init(uint32_t sampleRate) {
    *this = Sn76477();
    rate       = sampleRate;
    slfInc     = phase_inc(SLF_HZ, rate);
    vcoIncHigh = phase_inc(VCO_HIGH_HZ, rate);
    vcoIncLow  = phase_inc(VCO_LOW_HZ, rate);
    noiseInc   = phase_inc(NOISE_CLK_HZ, rate);
    noiseK     = lp_k(NOISE_LP_HZ, rate);
    attackK    = rc_k(ATTACK_S, rate);
    decayK     = rc_k(DECAY_S, rate);
    oneShotLen = (uint32_t)(ONE_SHOT_S * rate);
}

SN_RAM void Sn76477::render(int16_t* out, uint32_t n) {
    const uint8_t c       = ctrl;
    const bool    enabled = c & 0x01;
    const unsigned vcoSel = (c >> 1) & 3;   // 00 high, 01 low, 1x swept by the SLF
    const unsigned mixSel = (c >> 3) & 7;   // book's table, fig. 5.19
    const unsigned envSel = (c >> 6) & 3;   // 00 VCO, 01 straight, 10 one-shot, 11 VCO alt.

    for (uint32_t i = 0; i < n; i++) {
        // SLF: square = top bit, triangle = folded phase (Q16, 0..ONE).
        slfPhase += slfInc;
        const bool    slfSq  = slfPhase >> 31;
        const int32_t slfTri = (int32_t)((slfPhase >> 31 ? ~slfPhase : slfPhase) >> 15);

        // VCO
        uint32_t inc;
        if (vcoSel & 2) inc = vcoIncLow + (uint32_t)(((uint64_t)(vcoIncHigh - vcoIncLow) * slfTri) >> 16);
        else            inc = (vcoSel & 1) ? vcoIncLow : vcoIncHigh;
        vcoPhase += inc;
        const bool vcoSq = vcoPhase >> 31;
        if (vcoSq && !vcoPrev) altFlip = !altFlip;
        vcoPrev = vcoSq;

        // Noise: 17-bit LFSR stepped at the noise clock, then the pin 5/6 low-pass.
        const uint32_t np = noisePhase;
        noisePhase += noiseInc;
        if (noisePhase < np) lfsr = (lfsr >> 1) | (((lfsr ^ (lfsr >> 3)) & 1) << 16);
        noiseLp += (int32_t)(((int64_t)((lfsr & 1) ? ONE : 0) - noiseLp) * noiseK >> 16);

        // Mixer: combinations are an AND of the sources.
        int32_t mix;
        const int32_t v = vcoSq ? ONE : 0, s = slfSq ? ONE : 0, z = noiseLp;
        switch (mixSel) {
            case 0:  mix = v; break;
            case 1:  mix = z; break;
            case 2:  mix = s; break;
            case 3:  mix = v ? z : 0; break;
            case 4:  mix = s ? z : 0; break;
            case 5:  mix = (s && v) ? ONE : 0; break;
            case 6:  mix = (s && v) ? z : 0; break;
            default: mix = 0; break;          // 111 = silent
        }

        // Envelope gate -> attack/decay capacitor.
        bool gate;
        switch (envSel) {
            case 0:  gate = vcoSq; break;
            case 1:  gate = true; break;
            case 2:  gate = oneShotLeft > 0; break;
            default: gate = vcoSq && altFlip; break;
        }
        if (oneShotLeft) oneShotLeft--;
        if (!enabled) gate = false;
        env += (int32_t)(((int64_t)((gate ? ONE : 0) - env)) * (gate ? attackK : decayK) >> 16);

        // INHIBIT mutes the output; the output capacitor removes the DC level.
        const int32_t x = enabled ? (int32_t)(((int64_t)mix * env) >> 16) : 0;
        const int32_t y = x - dcPrevIn + (int32_t)(((int64_t)dcPrevOut * 65208) >> 16);  // ~0.995
        dcPrevIn = x; dcPrevOut = y;

        int32_t smp = (int32_t)(((int64_t)y * OUT_GAIN) >> 16);
        if (smp > 32767) smp = 32767; else if (smp < -32768) smp = -32768;
        out[i] = (int16_t)smp;
    }
}
