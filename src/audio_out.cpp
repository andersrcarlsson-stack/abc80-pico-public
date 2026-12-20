// Sound output (FW3): SN76477 model -> I2S -> MAX98357A amp, the same path on the
// breadboard and on the PCB. GP5 = BCLK, GP6 = LRC, GP7 = DIN. (The old PWM output
// on GP28 is gone: on the PCB GP28 is the volume-knob input with 100 nF to GND.)
//
// Cost to the cores (see docs/sound-sn76477.md):
//  * Core 0 only queues OUT 6 in MemoryBus, stamped with the Z80 clock; sound_timeline.h
//    applies each write at its own sample.
//  * The model runs at 22 050 Hz; each sample is sent twice, so the amp gets a
//    standard 44 100 Hz stream (16-bit, same value left and right; the amp's
//    default is (L+R)/2 mono).
//  * Two DMA channels, chained ping-pong, stream 2048-frame blocks (~46 ms) into
//    the PIO's TX FIFO, paced by the PIO itself (its DREQ). The PIO makes the I2S
//    clocks, so the rate is set by the PIO clock divider.
//  * NO interrupt: once per video frame (just after vsync) Core 1's background loop
//    checks the DMA's raw completion flags and refills a finished block
//    (audio_out_poll). A DMA IRQ on Core 1 made the video storm during a floppy
//    SAVE (HW, 2026-11-15), so this stays poll-only.
//  * Everything on that path is RAM-resident: flash-resident code on Core 1 stalls
//    the video (the 2026-06 underflow lesson).
//  * During a floppy flash write Core 1 parks with IRQs off; the audio DMA is
//    stopped for that time (quiet bus, RP2350-E5-safe abort) and restarted ~5 frames
//    after -- a short gap per SAVE.
//    The PIO just stalls on its empty FIFO meanwhile (the clocks stop; the amp
//    mutes itself until they come back).
#include "audio_out.h"
#include "sn76477.h"
#include "sound_timeline.h"
#include "pico/stdlib.h"
#include "hardware/clocks.h"
#include "hardware/dma.h"
#include "hardware/pio.h"
#include "hardware/adc.h"
#include "audio_i2s.pio.h"

namespace {
constexpr uint     PIN_BCLK    = 5;        // LRC = PIN_BCLK + 1 (side-set pair)
constexpr uint     PIN_DIN     = 7;
constexpr uint32_t MODEL_RATE  = 22050;    // SN76477 model
constexpr uint32_t I2S_RATE    = 44100;    // to the amp: each model sample twice
constexpr uint32_t BLOCK       = 1024;     // model samples per block (~46 ms)
constexpr uint32_t FRAMES      = BLOCK * 2;
constexpr uint32_t START_DELAY_FRAMES = 180; // ~3 s of video frames, see audio_out_poll
// FW2: volume knob = 10 k pot on GP28 (ADC2), wiper via 1 k, 100 nF to GND.
constexpr uint     PIN_VOL     = 28;
constexpr uint     ADC_VOL     = 2;        // GP28 = ADC input 2
constexpr uint32_t VOL_ZERO    = 40;       // below this (of 4095) = fully silent
volatile uint32_t  vol_q16;                // 0..65536, set from the knob each frame
uint32_t           vol_raw;                // smoothed ADC value (debug: read over SWD)

MemoryBus* g_bus;
Sn76477  snd;
SoundTimeline timeline;                   // places each OUT 6 at its own sample
// Each block is 8 KB and 8 KB-aligned, so the DMA read address WRAPS inside its own
// block (ring). A late refill then repeats the old block instead of running past the
// end into other RAM -- that overrun was the 1-2 s of static at boot (HW, 2026-12-01).
constexpr uint RING_BITS = 13;             // 2^13 = 8192 bytes = FRAMES * 4
static_assert(FRAMES * 4 == (1u << RING_BITS), "block must be one ring");
uint32_t buf[2][FRAMES] __attribute__((aligned(1u << 13)));
int16_t  tmp[BLOCK];
int      ch[2] = {-1, -1};
PIO      pio;
uint     sm;
bool     running;
constexpr uint32_t RESTART_FRAMES = 5;      // frames between a flash park and restarting the sound
volatile uint32_t restart_in = 0;
uint32_t fills;                            // blocks refilled (debug: read over SWD)

#ifdef AUDIO_TEST_TONE
// Bench test only (build with -DAUDIO_TEST_TONE=1): a plain 1 kHz sine at -24 dB,
// straight to the amp, bypassing the SN76477 model.
int16_t  sine[256];
uint32_t phase;
constexpr uint32_t STEP = (uint32_t)((1000.0 * 4294967296.0) / I2S_RATE);
void __not_in_flash_func(fill)(int i) {
    for (uint32_t k = 0; k < FRAMES; k++) {
        const uint32_t s = (uint16_t)sine[phase >> 24];
        phase += STEP;
        buf[i][k] = (s << 16) | s;
    }
}
#else
void __not_in_flash_func(fill)(int i) {
    timeline.render(*g_bus, snd, tmp, BLOCK);
    const uint32_t vol = vol_q16 > 65535 ? 65535 : vol_q16;
    uint32_t* out = buf[i];
    for (uint32_t k = 0; k < BLOCK; k++) {
        const uint32_t s = (uint16_t)(int16_t)(((int32_t)tmp[k] * (int32_t)vol) >> 16);
        const uint32_t frame = (s << 16) | s;                 // left | right
        out[2 * k] = frame;
        out[2 * k + 1] = frame;
    }
}
#endif

void config_channel(int i) {
    dma_channel_config c = dma_channel_get_default_config(ch[i]);
    channel_config_set_transfer_data_size(&c, DMA_SIZE_32);
    channel_config_set_read_increment(&c, true);
    channel_config_set_write_increment(&c, false);
    channel_config_set_dreq(&c, pio_get_dreq(pio, sm, true));
    channel_config_set_chain_to(&c, ch[i ^ 1]);
    channel_config_set_ring(&c, false, RING_BITS);              // wrap the READ address
    dma_channel_configure(ch[i], &c, &pio->txf[sm], buf[i], FRAMES, false);
}

void i2s_init() {
    pio = pio0;
    sm = pio_claim_unused_sm(pio, true);
    const uint off = pio_add_program(pio, &audio_i2s_program);

    pio_gpio_init(pio, PIN_DIN);
    pio_gpio_init(pio, PIN_BCLK);
    pio_gpio_init(pio, PIN_BCLK + 1);

    pio_sm_config c = audio_i2s_program_get_default_config(off);
    sm_config_set_out_pins(&c, PIN_DIN, 1);
    sm_config_set_sideset_pins(&c, PIN_BCLK);
    sm_config_set_out_shift(&c, false, true, 32);              // MSB first, autopull 32
    sm_config_set_fifo_join(&c, PIO_FIFO_JOIN_TX);
    sm_config_set_clkdiv(&c, (float)clock_get_hz(clk_sys) / (float)(I2S_RATE * 64));
    pio_sm_init(pio, sm, off, &c);

    pio_sm_set_consecutive_pindirs(pio, sm, PIN_DIN, 1, true);
    pio_sm_set_consecutive_pindirs(pio, sm, PIN_BCLK, 2, true);
    pio_sm_exec(pio, sm, pio_encode_jmp(off + audio_i2s_offset_entry_point));
}
}

// Until the I2S starts (~1 s after reset: the 500 ms wait in main + video start-up)
// the amp's pins would float, and the amp turns the picked-up noise into 1-2 s of
// static at boot (HW, 2026-12-01). Driving them low keeps it silent: no clocks = muted.
void audio_out_quiet_pins() {
    for (uint pin = PIN_BCLK; pin <= PIN_DIN; pin++) {      // GP5, GP6, GP7
        gpio_init(pin);
        gpio_put(pin, 0);
        gpio_set_dir(pin, GPIO_OUT);
    }
}

// Read the knob (Core 1, once per frame from audio_out_poll -- just after vsync,
// like every other peripheral access). Direct register access, RAM-resident.
// One conversion is ~2 us. Square law (x*x) so the knob feels even to the ear.
static void __not_in_flash_func(read_volume)() {
    adc_hw->cs |= ADC_CS_START_ONCE_BITS;
    while (!(adc_hw->cs & ADC_CS_READY_BITS)) {}
    const uint32_t r = adc_hw->result & 0xFFF;
    vol_raw = (vol_raw * 7 + r) / 8;                         // smooth (~8 frames)
    const uint32_t x = vol_raw <= VOL_ZERO ? 0 : ((vol_raw - VOL_ZERO) << 16) / (4095 - VOL_ZERO);
    vol_q16 = (uint32_t)(((uint64_t)x * x) >> 16);
}

static void volume_init() {
    adc_init();
    adc_gpio_init(PIN_VOL);                                  // analogue: no digital input, no pulls
    adc_select_input(ADC_VOL);
    vol_raw = 0;
    vol_q16 = 0;                                             // silent until the knob is read
}

void audio_out_init(MemoryBus* bus) {
    g_bus = bus;
    snd.init(MODEL_RATE);
    timeline.init(MODEL_RATE);
    volume_init();
#ifdef AUDIO_TEST_TONE
    for (int k = 0; k < 256; k++)
        sine[k] = (int16_t)(2047.0f * __builtin_sinf(k * 6.2831853f / 256.0f));
#endif
    i2s_init();

    ch[0] = dma_claim_unused_channel(true);
    ch[1] = dma_claim_unused_channel(true);
    fill(0); fill(1);
    config_channel(0);
    config_channel(1);

    dma_hw->intr = (1u << ch[0]) | (1u << ch[1]);   // raw flags only, no IRQ enabled
    running = true;                                 // started by the first audio_out_poll
}

// Core 1 background loop: refill whichever block has finished playing.
void __not_in_flash_func(audio_out_poll)() {
    if (!running) return;
    read_volume();
    // Start the I2S ~3 s after boot, not at once: started during the first 1-2 s
    // (while the video is still starting up) the amp gave 1-2 s of static; started
    // later it is clean (HW, 2026-12-01). Nothing plays that early anyway.
    static bool     started = false;
    static uint32_t frames  = 0;
    if (!started && ++frames < START_DELAY_FRAMES) return;
    if (!started) {
        started = true;
        dma_channel_start(ch[0]);
        pio_sm_set_enabled(pio, sm, true);
        return;
    }
    if (restart_in) {               // delayed restart after a flash park (see audio_out_resume)
        if (--restart_in == 0) {
            for (int i = 0; i < 2; i++) hw_set_bits(&dma_hw->ch[ch[i]].al1_ctrl, DMA_CH0_CTRL_TRIG_EN_BITS);
            dma_hw->multi_channel_trigger = 1u << ch[0];
        }
        return;
    }
    for (int i = 0; i < 2; i++) {
        const uint32_t bit = 1u << ch[i];
        if (dma_hw->intr & bit) {
            dma_hw->intr = bit;
            fills++;
            fill(i);                    // read address has already wrapped back (ring)
        }
    }
}

// Flash-park hooks (Core 1, IRQs already off). RAM-resident: called around the
// window where XIP is disabled.
void __not_in_flash_func(audio_out_pause)() {
    if (!running) return;
    // RP2350-E5: clear EN on BOTH chained channels before the abort, else the abort
    // can re-trigger the chain and the audio DMA keeps running during the flash write.
    for (int i = 0; i < 2; i++) hw_clear_bits(&dma_hw->ch[ch[i]].al1_ctrl, DMA_CH0_CTRL_TRIG_EN_BITS);
    dma_hw->abort = (1u << ch[0]) | (1u << ch[1]);
    while (dma_hw->abort & ((1u << ch[0]) | (1u << ch[1]))) {}
    dma_hw->intr = (1u << ch[0]) | (1u << ch[1]);
}

void __not_in_flash_func(audio_out_resume)() {
    if (!running) return;
    for (int i = 0; i < 2; i++) {
        dma_hw->ch[ch[i]].read_addr = (uintptr_t)buf[i];
        dma_hw->ch[ch[i]].transfer_count = FRAMES;
    }
    dma_hw->intr = (1u << ch[0]) | (1u << ch[1]);
    // Don't restart here, while the video is re-locking: audio_out_poll restarts it a few
    // frames later (2026-12-02: together with the RP2350-E5 abort fix this ended the
    // video interrupt storms that made a SAVE take 4-10 s with a black screen).
    restart_in = RESTART_FRAMES;
}
