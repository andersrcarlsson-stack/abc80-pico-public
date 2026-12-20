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
#define SN_RAM(n) __attribute__((section(".time_critical.sn76477_" n), noinline))
#else
#define SN_RAM(n)
#endif

namespace {
// --- fixed parts on the ABC80 board -----------------------------------------------
constexpr double SLF_HZ        = 0.64 / (220e3 * 1e-6);    // pin 20/21: 220k, 1 uF  -> ~2.9 Hz
// Data sheet: 0.64/RC is the LOWEST VCO frequency (highest voltage on pin 16 or from the SLF).
constexpr double VCO_LOW_HZ    = 0.64 / (100e3 * 10e-9);   // pin 18/17: 100k, 10 nF -> 640 Hz
constexpr double VCO_HIGH_HZ   = 2800.0;                   // TUNE: bit 1 = 0, ~0.2 V on pin 16 (somewhere in 2.8-7 kHz)
constexpr double VCO_SLF0_HZ   = 4400.0;                   // SLF at the bottom of its triangle
constexpr double NOISE_CLK_HZ  = 10000.0;                  // TUNE: pin 4, 47k
constexpr double NOISE_LP_HZ   = 1.28 / (330e3 * 390e-12); // pin 5/6: 330k, 390 pF -> ~10 kHz
constexpr double ATTACK_S      = 2.2e3 * 10e-6;            // pin 10/8: 2.2k, 10 uF -> 22 ms
constexpr double DECAY_S       = 47e3  * 10e-6;            // pin 7/8:  47k, 10 uF  -> 0.47 s
constexpr double ONE_SHOT_S    = 0.8 * 330e3 * 0.1e-6;     // pin 24/23: 330k, 0.1 uF -> 26 ms
// The chip only switches on and off; the small loudspeaker of the ABC80's monitor rounded that
// off. Two gentle low-pass steps, chosen by ear (2026-12-20: 1200 and 700 Hz both good).
constexpr double SPEAKER_HZ    = 950.0;

constexpr int32_t ONE = 65536;                             // Q16 1.0
constexpr int32_t ENV_ONE = 1 << 24;                       // Q24 1.0
constexpr int32_t OUT_GAIN = 22000;                        // Q16 level -> int16 sample
constexpr int32_t VCO_TOP_LOW  = ONE;
constexpr int32_t VCO_TOP_HIGH = (int32_t)(ONE * VCO_LOW_HZ / VCO_HIGH_HZ);
constexpr int32_t VCO_TOP_SLF0 = (int32_t)(ONE * VCO_LOW_HZ / VCO_SLF0_HZ);

uint32_t phase_inc(double hz, uint32_t rate) { return (uint32_t)(hz * 4294967296.0 / rate); }
int32_t  rc_k24(double tau_s, uint32_t rate) { return (int32_t)(ENV_ONE * (1.0 - std::exp(-1.0 / (tau_s * rate)))); }
int32_t  lp_k(double fc, uint32_t rate)      { return (int32_t)(ONE * (1.0 - std::exp(-6.283185307 * fc / rate))); }
inline int32_t mul16(int32_t a, int32_t b)   { return (int32_t)(((int64_t)a * b) >> 16); }
}

void Sn76477::init(uint32_t sampleRate) {
    *this = Sn76477();
    rate       = sampleRate;
    slfInc     = phase_inc(SLF_HZ, rate);
    vcoStep    = (int32_t)(2.0 * VCO_TOP_LOW * VCO_LOW_HZ / rate);
    noiseInc   = phase_inc(NOISE_CLK_HZ, rate);
    noiseK     = lp_k(NOISE_LP_HZ, rate);
    attackK    = rc_k24(ATTACK_S, rate);
    decayK     = rc_k24(DECAY_S, rate);
    oneShotLen = (int32_t)(ONE_SHOT_S * rate * 256);
    lpK        = lp_k(SPEAKER_HZ, rate);
}

SN_RAM("run") void Sn76477::run(int16_t*& out, uint32_t timeQ16) {
    while (timeQ16) {
        const uint32_t room = (uint32_t)(ONE - sampleTime), dt = timeQ16 < room ? timeQ16 : room;
        piece((int32_t)dt);
        timeQ16 -= dt; sampleTime += (int32_t)dt;
        if (sampleTime == ONE) { *out++ = finish(); sampleTime = 0; sampleSum = 0; }
    }
}

SN_RAM("piece") void Sn76477::piece(int32_t dt) {
    const bool    enabled = ctrl & 0x01;
    const unsigned vcoSel = (ctrl >> 1) & 3;   // 00 high, 01 low, 1x swept by the SLF
    const unsigned mixSel = (ctrl >> 3) & 7;   // book's table, fig. 5.19
    const unsigned envSel = (ctrl >> 6) & 3;   // 00 VCO, 01 straight, 10 one-shot, 11 VCO alt.

    // SLF: square = top bit, triangle = folded phase (Q16, 0..ONE).
    slfPhase += (uint32_t)(((uint64_t)slfInc * (uint32_t)dt) >> 16);
    const bool    slfSq  = slfPhase >> 31;
    const int32_t slfTri = (int32_t)((slfPhase >> 31 ? ~slfPhase : slfPhase) >> 15);

    // VCO: follow the capacitor through this piece; `high` = how much of it the output was high.
    // At the high pitch it turns round more than once per sample, hence the loop.
    int32_t top;
    if (vcoSel & 2) top = VCO_TOP_SLF0 + mul16(VCO_TOP_LOW - VCO_TOP_SLF0, slfTri);
    else            top = (vcoSel & 1) ? VCO_TOP_LOW : VCO_TOP_HIGH;
    const int32_t step = mul16(vcoStep, dt);
    int32_t left = step, high = 0;
    while (left > 0) {
        if (vcoUp) {
            const int32_t room = top > vcoCap ? top - vcoCap : 0, m = left < room ? left : room;
            vcoCap += m; high += m; left -= m;
            if (vcoCap >= top) vcoUp = false;
        } else {
            const int32_t m = left < vcoCap ? left : vcoCap;
            vcoCap -= m; left -= m;
            if (vcoCap <= 0) { vcoUp = true; altFlip = !altFlip; }
        }
    }
    const int32_t vco = step ? (int32_t)(((uint32_t)high << 16) / (uint32_t)step) : (vcoUp ? ONE : 0);

    // Noise: 17-bit LFSR stepped at the noise clock, then the pin 5/6 low-pass.
    const uint32_t np = noisePhase;
    noisePhase += (uint32_t)(((uint64_t)noiseInc * (uint32_t)dt) >> 16);
    if (noisePhase < np) lfsr = (lfsr >> 1) | (((lfsr ^ (lfsr >> 3)) & 1) << 16);
    noiseLp += mul16(mul16(((lfsr & 1) ? ONE : 0) - noiseLp, noiseK), dt);

    // Mixer: combinations are an AND of the sources.
    int32_t mix;
    switch (mixSel) {
        case 0:  mix = vco; break;
        case 1:  mix = noiseLp; break;
        case 2:  mix = slfSq ? ONE : 0; break;
        case 3:  mix = mul16(vco, noiseLp); break;
        case 4:  mix = slfSq ? noiseLp : 0; break;
        case 5:  mix = slfSq ? vco : 0; break;
        case 6:  mix = slfSq ? mul16(vco, noiseLp) : 0; break;
        default: mix = 0; break;          // 111 = silent
    }

    // Envelope gate -> attack/decay capacitor. gate = the part of this piece spent charging.
    int32_t gate;
    switch (envSel) {
        case 0:  gate = vco; break;
        case 1:  gate = ONE; break;
        case 2:  gate = oneShotLeft > 0 ? ONE : 0; break;
        default: gate = altFlip ? vco : 0; break;
    }
    if (!enabled) gate = 0;
    if (oneShotLeft > 0) oneShotLeft -= (dt + 128) >> 8;
    const int32_t charge    = (int32_t)(((int64_t)(ENV_ONE - env) * attackK) >> 24);
    const int32_t discharge = (int32_t)(((int64_t)env * decayK) >> 24);
    env += mul16(mul16(charge, gate) - mul16(discharge, ONE - gate), dt);

    // INHIBIT mutes the output.
    if (enabled) sampleSum += mul16(mul16(mix, env >> 8), dt);
}

SN_RAM("finish") int16_t Sn76477::finish() {
    // The output capacitor removes the DC level; "/" (not ">>") so silence settles at exactly 0.
    const int32_t y = sampleSum - dcPrevIn + (int32_t)(((int64_t)dcPrevOut * 65208) / 65536);  // ~0.995
    dcPrevIn = sampleSum; dcPrevOut = y;
    lp1 += (int32_t)(((int64_t)(y - lp1) * lpK) / 65536);
    lp2 += (int32_t)(((int64_t)(lp1 - lp2) * lpK) / 65536);
    const int32_t smp = (int32_t)(((int64_t)lp2 * OUT_GAIN) / 65536);
    return (int16_t)(smp > 32767 ? 32767 : smp < -32768 ? -32768 : smp);
}
