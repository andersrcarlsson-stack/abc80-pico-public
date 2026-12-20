#include "pico_hdmi/video_output.h"

#include "pico_hdmi/hstx_data_island_queue.h"
#include "pico_hdmi/hstx_packet.h"
#include "pico_hdmi/hstx_pins.h"

#include "pico/stdlib.h"

#include "hardware/clocks.h"
#include "hardware/dma.h"
#include "hardware/gpio.h"
#include "hardware/irq.h"
#include "hardware/structs/bus_ctrl.h"
#include "hardware/structs/clocks.h"
#include "hardware/structs/hstx_ctrl.h"
#include "hardware/structs/hstx_fifo.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

// ============================================================================
// DVI/HSTX Constants
// ============================================================================

#define TMDS_CTRL_00 0x354u // vsync=0 hsync=0
#define TMDS_CTRL_01 0x0abu // vsync=0 hsync=1
#define TMDS_CTRL_10 0x154u // vsync=1 hsync=0
#define TMDS_CTRL_11 0x2abu // vsync=1 hsync=1

// Map semantic "V asserted / V inactive" and "H asserted / H inactive" to TMDS bits.
// Negative polarity (default, VIC 1 etc.): asserted = 0 on wire.
// Positive polarity (720p60 VIC 4, etc.): asserted = 1 on wire.
#ifdef MODE_SYNC_POSITIVE
#define _TMDS_VON_HON TMDS_CTRL_11
#define _TMDS_VON_HOFF TMDS_CTRL_10
#define _TMDS_VOFF_HON TMDS_CTRL_01
#define _TMDS_VOFF_HOFF TMDS_CTRL_00
#else
#define _TMDS_VON_HON TMDS_CTRL_00
#define _TMDS_VON_HOFF TMDS_CTRL_01
#define _TMDS_VOFF_HON TMDS_CTRL_10
#define _TMDS_VOFF_HOFF TMDS_CTRL_11
#endif

// Sync symbols: Lane 0 carries sync, Lanes 1&2 are always CTRL_00
// Naming: V0 = vsync asserted, V1 = vsync inactive; H0 = hsync asserted, H1 = hsync inactive
#define SYNC_V0_H0 (_TMDS_VON_HON | (TMDS_CTRL_00 << 10) | (TMDS_CTRL_00 << 20))
#define SYNC_V0_H1 (_TMDS_VON_HOFF | (TMDS_CTRL_00 << 10) | (TMDS_CTRL_00 << 20))
#define SYNC_V1_H0 (_TMDS_VOFF_HON | (TMDS_CTRL_00 << 10) | (TMDS_CTRL_00 << 20))
#define SYNC_V1_H1 (_TMDS_VOFF_HOFF | (TMDS_CTRL_00 << 10) | (TMDS_CTRL_00 << 20))

// Data Island preamble: Lane 0 = sync, Lanes 1&2 = CTRL_01 pattern
// Per HDMI 1.3a Table 5-2: CTL0=1, CTL1=0, CTL2=1, CTL3=0
#define PREAMBLE_V0_H0 (_TMDS_VON_HON | (TMDS_CTRL_01 << 10) | (TMDS_CTRL_01 << 20))
#define PREAMBLE_V1_H0 (_TMDS_VOFF_HON | (TMDS_CTRL_01 << 10) | (TMDS_CTRL_01 << 20))
#define PREAMBLE_V0_H1 (_TMDS_VON_HOFF | (TMDS_CTRL_01 << 10) | (TMDS_CTRL_01 << 20))
#define PREAMBLE_V1_H1 (_TMDS_VOFF_HOFF | (TMDS_CTRL_01 << 10) | (TMDS_CTRL_01 << 20))

// Video preamble: Lane 0 = sync, Lane 1 = CTRL_01, Lane 2 = CTRL_00
// Per HDMI 1.3a Table 5-2: CTL0=1, CTL1=0, CTL2=0, CTL3=0
#define VIDEO_PREAMBLE_V0_H1 (_TMDS_VON_HOFF | (TMDS_CTRL_01 << 10) | (TMDS_CTRL_00 << 20))
#define VIDEO_PREAMBLE_V1_H1 (_TMDS_VOFF_HOFF | (TMDS_CTRL_01 << 10) | (TMDS_CTRL_00 << 20))

// Video guard band: Per HDMI 1.3a Table 5-5
// CH0 = 0b1011001100 (0x2CC), CH1 = 0b0100110011 (0x133), CH2 = 0b1011001100 (0x2CC)
#define VIDEO_GUARD_BAND (0x2CCu | (0x133u << 10) | (0x2CCu << 20))

#define HSTX_CMD_RAW (0x0u << 12)
#define HSTX_CMD_RAW_REPEAT (0x1u << 12)
#define HSTX_CMD_TMDS (0x2u << 12)
#define HSTX_CMD_TMDS_REPEAT (0x3u << 12)
#define HSTX_CMD_NOP (0xfu << 12)

// Data Island placement:
//   - If hsync is wide enough (e.g. 640x480 hsync=96), place DI inside the hsync pulse.
//     This is the original layout — DI is encoded with hsync_active=true.
//   - Otherwise (e.g. 720p60 hsync=40), place DI in the back porch after hsync.
//     DI is encoded with hsync_active=false.
#if MODE_H_SYNC_WIDTH >= (W_PREAMBLE + W_DATA_ISLAND)
#define DI_IN_HSYNC 1
#define SYNC_AFTER_DI (MODE_H_SYNC_WIDTH - W_PREAMBLE - W_DATA_ISLAND)
#else
#define DI_IN_HSYNC 0
#endif

// Video preamble and guard band widths (HDMI 1.3a Section 5.2.2)
#define W_VIDEO_PREAMBLE 8
#define W_VIDEO_GUARD_BAND 2

// ============================================================================
// Audio/Video State
// ============================================================================

uint16_t frame_width = 0;
uint16_t frame_height = 0;
volatile uint32_t video_frame_count = 0;
// Every scanline (31.5 kHz). A cheap real-time base for Core 0 (abc80-pico: the PIO
// port A strobe for V24 software is paced from it).
volatile uint32_t video_line_count = 0;

// DVI mode: when true, disables all HDMI Data Islands (pure DVI output, no audio)
// Some monitors have trouble syncing with HDMI Data Islands
static bool dvi_mode = false; // Default to HDMI mode (full features with audio)

// 4 bpp packed-mono DVI mode (ABC80 video-displaylist branch).  When set BEFORE
// multicore_launch_core1(), the HSTX expander is configured so each pixel is a
// 4-bit field read identically by all three TMDS lanes ("on"=0xF -> 0xF0 ~white,
// "off"=0 -> black), 8 px per 32-bit word.  An active line is then 640 px = 80
// words instead of RGB565's 320, and the per-line callback (or, later, the DMA
// read_addr) supplies packed 4 bpp pixels.  Default false = stock RGB565 path.
static bool fourbpp_mode = false;

static uint16_t line_buffer[MODE_H_ACTIVE_PIXELS] __attribute__((aligned(4)));
static uint32_t v_scanline = 2;
static bool vactive_cmdlist_posted = false;
static bool dma_pong = false;
static uint32_t hstx_csr_config = 0; // exact boot csr value, for a full re-init resync

static video_output_task_fn background_task = NULL;
static video_output_scanline_cb_t scanline_callback = NULL;
static video_output_vsync_cb_t vsync_callback = NULL;

#define DMACH_PING 0
#define DMACH_PONG 1

// ============================================================================
// Command Lists
// ============================================================================

// Pure DVI command lists (no Data Islands)
static uint32_t vblank_line_vsync_off[] = {HSTX_CMD_RAW_REPEAT | MODE_H_FRONT_PORCH,
                                           SYNC_V1_H1,
                                           HSTX_CMD_NOP,
                                           HSTX_CMD_RAW_REPEAT | MODE_H_SYNC_WIDTH,
                                           SYNC_V1_H0,
                                           HSTX_CMD_NOP,
                                           HSTX_CMD_RAW_REPEAT | (MODE_H_BACK_PORCH + MODE_H_ACTIVE_PIXELS),
                                           SYNC_V1_H1,
                                           HSTX_CMD_NOP};

static uint32_t vblank_line_vsync_on[] = {HSTX_CMD_RAW_REPEAT | MODE_H_FRONT_PORCH,
                                          SYNC_V0_H1,
                                          HSTX_CMD_NOP,
                                          HSTX_CMD_RAW_REPEAT | MODE_H_SYNC_WIDTH,
                                          SYNC_V0_H0,
                                          HSTX_CMD_NOP,
                                          HSTX_CMD_RAW_REPEAT | (MODE_H_BACK_PORCH + MODE_H_ACTIVE_PIXELS),
                                          SYNC_V0_H1,
                                          HSTX_CMD_NOP};

// Active video line for DVI mode (no Data Island, just sync + pixels)
static uint32_t vactive_line_dvi[] = {
    HSTX_CMD_RAW_REPEAT | MODE_H_FRONT_PORCH, SYNC_V1_H1, HSTX_CMD_NOP,
    HSTX_CMD_RAW_REPEAT | MODE_H_SYNC_WIDTH,  SYNC_V1_H0, HSTX_CMD_NOP,
    HSTX_CMD_RAW_REPEAT | MODE_H_BACK_PORCH,  SYNC_V1_H1, HSTX_CMD_TMDS | MODE_H_ACTIVE_PIXELS};

// DVI active-line double buffer.  Each active line is emitted as ONE contiguous
// DMA transfer of [vactive_line_dvi header (ends in HSTX_CMD_TMDS|ACTIVE)] +
// [pixel words], instead of the original two-transfer (header, then pixels)
// split.  A single full-line transfer per active line gives the DMA IRQ the
// whole previous line (~31 us) to reprogram the next one, rather than just the
// back-porch window (a few us); and because every buffer always carries valid
// sync timing, a late pixel fill degrades to a one-line glitch instead of a
// FIFO underflow that drops the monitor's lock.  The header (words 0..8) is
// constant and filled once in video_output_init(); only the pixel region
// (words 9..) is rewritten per line by the scanline callback.
#define VACTIVE_HDR_WORDS 9                          // == count_of(vactive_line_dvi)
#define VACTIVE_PIX_WORDS (MODE_H_ACTIVE_PIXELS / 2) // two RGB565 pixels per 32-bit word
#define VACTIVE_PIX_WORDS_4BPP (MODE_H_ACTIVE_PIXELS / 8) // eight 4-bit pixels per 32-bit word
#define VACTIVE_BUF_WORDS (VACTIVE_HDR_WORDS + VACTIVE_PIX_WORDS)
static uint32_t vactive_dvi_buf[2][VACTIVE_BUF_WORDS] __attribute__((aligned(4)));
_Static_assert(VACTIVE_HDR_WORDS == count_of(vactive_line_dvi), "DVI active header size mismatch");

static uint32_t vactive_di_ping[128], vactive_di_pong[128], vactive_di_null[128];
static uint32_t vactive_di_len, vactive_di_null_len;

static uint32_t vblank_di_ping[128], vblank_di_pong[128], vblank_di_null[128];
static uint32_t vblank_di_len, vblank_di_null_len;

static uint32_t vblank_acr_vsync_on[64], vblank_acr_vsync_on_len;
static uint32_t vblank_acr_vsync_off[64], vblank_acr_vsync_off_len;
static uint32_t vblank_infoframe_vsync_on[64], vblank_infoframe_vsync_on_len;
static uint32_t vblank_infoframe_vsync_off[64], vblank_infoframe_vsync_off_len;
static uint32_t vblank_avi_infoframe[64], vblank_avi_infoframe_len;

#if defined(PICO_HDMI_DUMP_COMMAND_LISTS) && PICO_HDMI_DUMP_COMMAND_LISTS
static void dump_command_list(const char *name, const uint32_t *words, uint32_t len)
{
    printf("pico_hdmi %s len=%lu", name, (unsigned long)len);
    for (uint32_t i = 0; i < len; ++i) {
        printf(" %08lx", (unsigned long)words[i]);
    }
    printf("\n");
}

static void dump_static_command_lists(void)
{
    printf("pico_hdmi mode h=%u,%u,%u,%u v=%u,%u,%u,%u hstx_clk_div=%u csr_clkdiv=%u di_in_hsync=%u\n",
           MODE_H_FRONT_PORCH, MODE_H_SYNC_WIDTH, MODE_H_BACK_PORCH, MODE_H_ACTIVE_PIXELS, MODE_V_FRONT_PORCH,
           MODE_V_SYNC_WIDTH, MODE_V_BACK_PORCH, MODE_V_ACTIVE_LINES, MODE_HSTX_CLK_DIV, MODE_HSTX_CSR_CLKDIV,
           DI_IN_HSYNC);
    dump_command_list("vblank_line_vsync_off", vblank_line_vsync_off, count_of(vblank_line_vsync_off));
    dump_command_list("vblank_line_vsync_on", vblank_line_vsync_on, count_of(vblank_line_vsync_on));
    dump_command_list("vactive_line_dvi", vactive_line_dvi, count_of(vactive_line_dvi));
}
#endif

// ============================================================================
// HSTX Resync - Reset output to sync with input VSYNC
// ============================================================================

static void __scratch_x("") hstx_resync(void)
{
    // 1. Abort DMA chains
    // RP2350-E5: clear EN on both chained channels first, else the abort can re-trigger the chain
    hw_clear_bits(&dma_hw->ch[DMACH_PING].al1_ctrl, DMA_CH0_CTRL_TRIG_EN_BITS);
    hw_clear_bits(&dma_hw->ch[DMACH_PONG].al1_ctrl, DMA_CH0_CTRL_TRIG_EN_BITS);
    dma_channel_abort(DMACH_PING);
    dma_channel_abort(DMACH_PONG);

    // 2. Disable HSTX (resets shift register, clock generator, and flushes FIFO)
    hstx_ctrl_hw->csr &= ~HSTX_CTRL_CSR_EN_BITS;

    // Small delay to ensure HSTX fully stops
    __asm volatile("nop\nnop\nnop\nnop");

    // 3. Reset state to start of frame
    v_scanline = 0;
    vactive_cmdlist_posted = false;
    dma_pong = false;

    // 4. Clear any pending DMA interrupts
    dma_hw->ints0 = (1U << DMACH_PING) | (1U << DMACH_PONG);

    // 5. Configure DMA PING to start from beginning of frame (Line 0)
    dma_channel_hw_t *ch_ping = &dma_hw->ch[DMACH_PING];
    ch_ping->read_addr = (uintptr_t)vblank_line_vsync_off;
    ch_ping->transfer_count = count_of(vblank_line_vsync_off);

    // 6. Configure DMA PONG for the NEXT line (Line 1)
    // This ensures that when PING finishes and chains to PONG, PONG is ready.
    dma_channel_hw_t *ch_pong = &dma_hw->ch[DMACH_PONG];
    ch_pong->read_addr = (uintptr_t)vblank_line_vsync_off; // Line 1 is also blank
    ch_pong->transfer_count = count_of(vblank_line_vsync_off);

    // 7. Re-enable HSTX then start DMA
    hstx_ctrl_hw->csr |= HSTX_CTRL_CSR_EN_BITS;
    hw_set_bits(&dma_hw->ch[DMACH_PING].al1_ctrl, DMA_CH0_CTRL_TRIG_EN_BITS);
    hw_set_bits(&dma_hw->ch[DMACH_PONG].al1_ctrl, DMA_CH0_CTRL_TRIG_EN_BITS);
    dma_channel_start(DMACH_PING);
}

// Public: restart the DVI pipeline after a floppy flash "park" (Core 1's per-line DMA
// IRQ was suspended for the flash write).  Unlike the in-IRQ self-healing hstx_resync()
// -- which only TOGGLES the HSTX EN bit and re-locks unreliably (one park measured
// ~500 resyncs as the storm detector thrashed an unpaced restart) -- this does a FULL
// boot-style re-init: csr=0 then the exact boot csr (clock generator + serializer fully
// reset), like the clean power-on lock.  Runs from the background loop (not the IRQ), so
// the heavier sequence is fine.  Expander config (expand_tmds) and pin map (bit[]) are
// untouched by csr, so they persist.
void video_output_resync(void)
{
    // RP2350-E5: clear EN on both chained channels first, else the abort can re-trigger the chain
    hw_clear_bits(&dma_hw->ch[DMACH_PING].al1_ctrl, DMA_CH0_CTRL_TRIG_EN_BITS);
    hw_clear_bits(&dma_hw->ch[DMACH_PONG].al1_ctrl, DMA_CH0_CTRL_TRIG_EN_BITS);
    dma_channel_abort(DMACH_PING);
    dma_channel_abort(DMACH_PONG);

    hstx_ctrl_hw->csr = 0;                          // FULL reset (vs hstx_resync's &= ~EN)
    __asm volatile("nop\nnop\nnop\nnop");

    v_scanline = 0;
    vactive_cmdlist_posted = false;
    dma_pong = false;
    dma_hw->ints0 = (1U << DMACH_PING) | (1U << DMACH_PONG);

    dma_channel_hw_t *ch_ping = &dma_hw->ch[DMACH_PING];
    ch_ping->read_addr = (uintptr_t)vblank_line_vsync_off;
    ch_ping->transfer_count = count_of(vblank_line_vsync_off);
    dma_channel_hw_t *ch_pong = &dma_hw->ch[DMACH_PONG];
    ch_pong->read_addr = (uintptr_t)vblank_line_vsync_off;
    ch_pong->transfer_count = count_of(vblank_line_vsync_off);

    hstx_ctrl_hw->csr = hstx_csr_config;            // FULL reconfigure + EN (exact boot value)
    hw_set_bits(&dma_hw->ch[DMACH_PING].al1_ctrl, DMA_CH0_CTRL_TRIG_EN_BITS);
    hw_set_bits(&dma_hw->ch[DMACH_PONG].al1_ctrl, DMA_CH0_CTRL_TRIG_EN_BITS);
    dma_channel_start(DMACH_PING);
}

// Pause video output: abort the DMA chains and disable HSTX so the bus goes quiet.
// The ABC80 floppy calls this right before a flash erase/program so the write runs
// with NO DMA traffic (the boot-time write works precisely because nothing else is
// on the bus); concurrent DMA during a flash op corrupts the write / faults on RP2350.
// Pair with video_output_resync() to restart from the start of frame after the write.
void video_output_pause(void)
{
    // RP2350-E5: clear EN on both chained channels first, else the abort can re-trigger the chain
    hw_clear_bits(&dma_hw->ch[DMACH_PING].al1_ctrl, DMA_CH0_CTRL_TRIG_EN_BITS);
    hw_clear_bits(&dma_hw->ch[DMACH_PONG].al1_ctrl, DMA_CH0_CTRL_TRIG_EN_BITS);
    dma_channel_abort(DMACH_PING);
    dma_channel_abort(DMACH_PONG);
    hstx_ctrl_hw->csr &= ~HSTX_CTRL_CSR_EN_BITS;
}

// ============================================================================
// Internal Helpers
// ============================================================================

static uint32_t build_line_with_di(uint32_t *buf, const uint32_t *di_words, bool vsync, bool active)
{
    uint32_t *p = buf;
    uint32_t sync_h0 = vsync ? SYNC_V0_H0 : SYNC_V1_H0;
    uint32_t sync_h1 = vsync ? SYNC_V0_H1 : SYNC_V1_H1;

#if DI_IN_HSYNC
    // DI inside the hsync pulse (original layout, wide-hsync modes)
    uint32_t preamble = vsync ? PREAMBLE_V0_H0 : PREAMBLE_V1_H0;

    *p++ = HSTX_CMD_RAW_REPEAT | MODE_H_FRONT_PORCH;
    *p++ = sync_h1;
    *p++ = HSTX_CMD_NOP;

    *p++ = HSTX_CMD_RAW_REPEAT | W_PREAMBLE;
    *p++ = preamble;
    *p++ = HSTX_CMD_NOP;

    *p++ = HSTX_CMD_RAW | W_DATA_ISLAND;
    for (int i = 0; i < W_DATA_ISLAND; i++)
        *p++ = di_words[i];
    *p++ = HSTX_CMD_NOP;

    *p++ = HSTX_CMD_RAW_REPEAT | SYNC_AFTER_DI;
    *p++ = sync_h0;
    *p++ = HSTX_CMD_NOP;

    if (active) {
        uint32_t video_preamble = vsync ? VIDEO_PREAMBLE_V0_H1 : VIDEO_PREAMBLE_V1_H1;

        *p++ = HSTX_CMD_RAW_REPEAT | (MODE_H_BACK_PORCH - W_VIDEO_PREAMBLE - W_VIDEO_GUARD_BAND);
        *p++ = sync_h1;
        *p++ = HSTX_CMD_NOP;

        *p++ = HSTX_CMD_RAW_REPEAT | W_VIDEO_PREAMBLE;
        *p++ = video_preamble;
        *p++ = HSTX_CMD_NOP;

        *p++ = HSTX_CMD_RAW_REPEAT | W_VIDEO_GUARD_BAND;
        *p++ = VIDEO_GUARD_BAND;

        *p++ = HSTX_CMD_TMDS | MODE_H_ACTIVE_PIXELS;
    } else {
        *p++ = HSTX_CMD_RAW_REPEAT | (MODE_H_BACK_PORCH + MODE_H_ACTIVE_PIXELS);
        *p++ = sync_h1;
        *p++ = HSTX_CMD_NOP;
    }
#else
    // DI in back porch, after hsync pulse (narrow-hsync modes like 720p60)
    uint32_t preamble = vsync ? PREAMBLE_V0_H1 : PREAMBLE_V1_H1;

    // Front porch
    *p++ = HSTX_CMD_RAW_REPEAT | MODE_H_FRONT_PORCH;
    *p++ = sync_h1;
    *p++ = HSTX_CMD_NOP;

    // HSync pulse (clean, no embedded DI)
    *p++ = HSTX_CMD_RAW_REPEAT | MODE_H_SYNC_WIDTH;
    *p++ = sync_h0;
    *p++ = HSTX_CMD_NOP;

    // DI preamble (H inactive, lanes 1&2 = CTRL_01)
    *p++ = HSTX_CMD_RAW_REPEAT | W_PREAMBLE;
    *p++ = preamble;
    *p++ = HSTX_CMD_NOP;

    // DI packet
    *p++ = HSTX_CMD_RAW | W_DATA_ISLAND;
    for (int i = 0; i < W_DATA_ISLAND; i++)
        *p++ = di_words[i];
    *p++ = HSTX_CMD_NOP;

    if (active) {
        uint32_t video_preamble = vsync ? VIDEO_PREAMBLE_V0_H1 : VIDEO_PREAMBLE_V1_H1;

        // Remainder of back porch before video preamble
        *p++ = HSTX_CMD_RAW_REPEAT |
               (MODE_H_BACK_PORCH - W_PREAMBLE - W_DATA_ISLAND - W_VIDEO_PREAMBLE - W_VIDEO_GUARD_BAND);
        *p++ = sync_h1;
        *p++ = HSTX_CMD_NOP;

        *p++ = HSTX_CMD_RAW_REPEAT | W_VIDEO_PREAMBLE;
        *p++ = video_preamble;
        *p++ = HSTX_CMD_NOP;

        *p++ = HSTX_CMD_RAW_REPEAT | W_VIDEO_GUARD_BAND;
        *p++ = VIDEO_GUARD_BAND;

        *p++ = HSTX_CMD_TMDS | MODE_H_ACTIVE_PIXELS;
    } else {
        // Remainder of back porch + full active area as control period
        *p++ = HSTX_CMD_RAW_REPEAT | (MODE_H_BACK_PORCH - W_PREAMBLE - W_DATA_ISLAND + MODE_H_ACTIVE_PIXELS);
        *p++ = sync_h1;
        *p++ = HSTX_CMD_NOP;
    }
#endif
    return (uint32_t)(p - buf);
}

typedef struct {
    bool vsync_active;
    bool front_porch;
    bool back_porch;
    bool active_video;
    bool send_acr;
    uint32_t active_line;
} scanline_state_t;

static inline void __scratch_x("") get_scanline_state(uint32_t v_scanline, scanline_state_t *state)
{
    state->vsync_active = (v_scanline >= MODE_V_FRONT_PORCH && v_scanline < (MODE_V_FRONT_PORCH + MODE_V_SYNC_WIDTH));
    state->front_porch = (v_scanline < MODE_V_FRONT_PORCH);
    state->back_porch = (v_scanline >= MODE_V_FRONT_PORCH + MODE_V_SYNC_WIDTH &&
                         v_scanline < MODE_V_FRONT_PORCH + MODE_V_SYNC_WIDTH + MODE_V_BACK_PORCH);
    state->active_video = (!state->vsync_active && !state->front_porch && !state->back_porch);

    state->send_acr = (v_scanline >= (MODE_V_FRONT_PORCH + MODE_V_SYNC_WIDTH) &&
                       v_scanline < (MODE_V_TOTAL_LINES - MODE_V_ACTIVE_LINES) && (v_scanline % 4 == 0));

    if (state->active_video) {
        state->active_line = v_scanline - (MODE_V_TOTAL_LINES - MODE_V_ACTIVE_LINES);
    } else {
        state->active_line = 0;
    }
}

static inline void __scratch_x("") video_output_handle_vsync(dma_channel_hw_t *ch, uint32_t v_scanline)
{
    if (dvi_mode) {
        // Pure DVI: simple vsync line without Data Islands
        ch->read_addr = (uintptr_t)vblank_line_vsync_on;
        ch->transfer_count = count_of(vblank_line_vsync_on);
        if (v_scanline == MODE_V_FRONT_PORCH) {
            video_frame_count++;
            if (vsync_callback)
                vsync_callback();
        }
    } else {
        if (v_scanline == MODE_V_FRONT_PORCH) {
            ch->read_addr = (uintptr_t)vblank_acr_vsync_on;
            ch->transfer_count = vblank_acr_vsync_on_len;
            video_frame_count++;
            if (vsync_callback)
                vsync_callback();
        } else {
            ch->read_addr = (uintptr_t)vblank_infoframe_vsync_on;
            ch->transfer_count = vblank_infoframe_vsync_on_len;
        }
    }
}

static inline void __scratch_x("")
    video_output_handle_active_start(dma_channel_hw_t *ch, uint32_t v_scanline, uint32_t active_line, bool dma_pong)
{
    uint32_t *dst32 = (uint32_t *)line_buffer;

    if (scanline_callback) {
        scanline_callback(v_scanline, active_line, dst32);
    } else {
        // If no callback, just output black pixels
        for (uint32_t i = 0; i < MODE_H_ACTIVE_PIXELS / 2; i++) {
            dst32[i] = 0;
        }
    }

    if (dvi_mode) {
        // Pure DVI: simple active line without Data Islands
        ch->read_addr = (uintptr_t)vactive_line_dvi;
        ch->transfer_count = count_of(vactive_line_dvi);
    } else {
        uint32_t *buf = dma_pong ? vactive_di_ping : vactive_di_pong;
        const uint32_t *di_words = hstx_di_queue_get_audio_packet();
        if (di_words) {
            vactive_di_len = build_line_with_di(buf, di_words, false, true);
            ch->read_addr = (uintptr_t)buf;
            ch->transfer_count = vactive_di_len;
        } else {
            ch->read_addr = (uintptr_t)vactive_di_null;
            ch->transfer_count = vactive_di_null_len;
        }
    }
}

static inline void __scratch_x("")
    video_output_handle_blanking(dma_channel_hw_t *ch, uint32_t v_scanline, bool send_acr, bool dma_pong)
{
    if (dvi_mode) {
        // Pure DVI: simple blanking line without Data Islands
        (void)send_acr;
        (void)dma_pong;
        (void)v_scanline;
        ch->read_addr = (uintptr_t)vblank_line_vsync_off;
        ch->transfer_count = count_of(vblank_line_vsync_off);
    } else {
        if (send_acr) {
            ch->read_addr = (uintptr_t)vblank_acr_vsync_off;
            ch->transfer_count = vblank_acr_vsync_off_len;
        } else if (v_scanline == 0) {
            ch->read_addr = (uintptr_t)vblank_avi_infoframe;
            ch->transfer_count = vblank_avi_infoframe_len;
        } else {
            const uint32_t *di_words = hstx_di_queue_get_audio_packet();
            if (di_words) {
                uint32_t *buf = dma_pong ? vblank_di_ping : vblank_di_pong;
                vblank_di_len = build_line_with_di(buf, di_words, false, false);
                ch->read_addr = (uintptr_t)buf;
                ch->transfer_count = vblank_di_len;
            } else {
                ch->read_addr = (uintptr_t)vblank_di_null;
                ch->transfer_count = vblank_di_null_len;
            }
        }
    }
}

static inline void __scratch_x("") video_output_handle_active_data(dma_channel_hw_t *ch)
{
    ch->read_addr = (uintptr_t)line_buffer;
    ch->transfer_count = (MODE_H_ACTIVE_PIXELS * sizeof(uint16_t)) / sizeof(uint32_t);
}

// DVI active line as a single transfer: fill the pixel region of one of the two
// combined buffers (the one NOT currently being played, selected by buf_sel),
// then point the just-completed channel at the whole buffer (header + pixels).
static inline void __scratch_x("")
    video_output_handle_active_dvi(dma_channel_hw_t *ch, uint32_t v_scanline, uint32_t active_line, bool buf_sel)
{
    uint32_t *buf = vactive_dvi_buf[buf_sel ? 1 : 0];
    uint32_t  pix = fourbpp_mode ? VACTIVE_PIX_WORDS_4BPP : VACTIVE_PIX_WORDS;

    if (scanline_callback) {
        scanline_callback(v_scanline, active_line, buf + VACTIVE_HDR_WORDS);
    } else {
        for (uint32_t i = 0; i < pix; i++)
            buf[VACTIVE_HDR_WORDS + i] = 0;
    }

    ch->read_addr = (uintptr_t)buf;
    ch->transfer_count = VACTIVE_HDR_WORDS + pix;
}

// ============================================================================
// DMA IRQ Handler
// ============================================================================

static void __scratch_x("") dma_irq_handler()
{
    uint32_t ch_num = dma_pong ? DMACH_PONG : DMACH_PING;
    dma_channel_hw_t *ch = &dma_hw->ch[ch_num];
    dma_hw->intr = 1U << ch_num;
    dma_pong = !dma_pong;

    // Self-healing storm detector.  A FIFO underflow can make the HSTX stop
    // pacing the DMA (DREQ stuck high) -> the chain runs unpaced and THIS handler
    // fires far faster than the ~31.7 us scanline rate, racing the frame counter
    // and dropping the monitor's lock.  Detect it from inside the handler itself
    // (the one context the storm cannot starve): if the inter-IRQ gap is
    // abnormally short for a sustained burst, restart the pipeline.  Boot-safe --
    // boot runs at the normal line rate, so this never false-triggers.  Uses
    // time_us_32() (a raw timer read, no spinlock).
    {
        static uint32_t last_us = 0;
        static uint32_t fast = 0;
        uint32_t now = time_us_32();
        if ((now - last_us) < 16u) {       // < half a scanline => unpaced storm
            if (++fast >= 256u) {          // sustained => HSTX has lost pacing
                fast = 0;
                last_us = now;
                hstx_resync();             // restarts the chain
                return;                    // skip this stale invocation
            }
        } else {
            fast = 0;
        }
        last_us = now;
    }

    // Advance audio/data-island scheduler exactly once per scanline (HDMI mode only)
    if (!dvi_mode && !vactive_cmdlist_posted) {
        hstx_di_queue_tick();
    }

    scanline_state_t state;
    get_scanline_state(v_scanline, &state);

    if (state.vsync_active) {
        video_output_handle_vsync(ch, v_scanline);
    } else if (state.active_video && dvi_mode) {
        // DVI: one combined transfer per active line, advances v_scanline once
        // (vactive_cmdlist_posted stays false), like a blanking line.
        video_output_handle_active_dvi(ch, v_scanline, state.active_line, dma_pong);
    } else if (state.active_video && !vactive_cmdlist_posted) {
        video_output_handle_active_start(ch, v_scanline, state.active_line, dma_pong);
        vactive_cmdlist_posted = true;
    } else if (state.active_video && vactive_cmdlist_posted) {
        video_output_handle_active_data(ch);
        vactive_cmdlist_posted = false;
    } else {
        video_output_handle_blanking(ch, v_scanline, state.send_acr, dma_pong);
    }
    if (!vactive_cmdlist_posted) {
        v_scanline = (v_scanline + 1) % MODE_V_TOTAL_LINES;
        video_line_count++;
    }
}

// ============================================================================
// Public Interface
// ============================================================================

// ACR N values from HDMI spec Table 7-1; CTS computed from actual pixel clock.
// Formula: f_audio = f_TMDS * N / (128 * CTS)  =>  CTS = f_TMDS * N / (128 * f_audio)
static uint32_t get_acr_n(uint32_t sample_rate)
{
    switch (sample_rate) {
        case 32000:
            return 4096;
        case 44100:
            return 6272;
        case 48000:
            return 6144;
        case 88200:
            return 12544;
        case 96000:
            return 12288;
        case 176400:
            return 25088;
        case 192000:
            return 24576;
        default:
            return 6144; // fallback to 48kHz
    }
}

static void get_acr_params(uint32_t sample_rate, uint32_t *n, uint32_t *cts)
{
    *n = get_acr_n(sample_rate);
    uint32_t pixel_clock = clock_get_hz(clk_hstx) / MODE_HSTX_CSR_CLKDIV;
    *cts = (uint32_t)(((uint64_t)pixel_clock * *n) / (128ULL * sample_rate));
}

static void configure_audio_packets(uint32_t sample_rate)
{
    hstx_di_queue_set_sample_rate(sample_rate);

    // Derive the audio packet cadence from the actual pixel clock instead of
    // assuming exactly 60.000 Hz. 720p currently runs from 372 MHz sys_clk
    // (74.4 MHz pixel clock), so frame rate is slightly above nominal CEA 60 Hz.
    // ACR still advertises 48 kHz; if we also emit 800 samples every video
    // frame, stricter sinks eventually overflow their audio clock domain.
    uint32_t pixel_clock_hz = clock_get_hz(clk_hstx) / MODE_HSTX_CSR_CLKDIV;
    uint32_t spl_fp = (uint32_t)(((uint64_t)sample_rate * MODE_H_TOTAL_PIXELS << 16) / pixel_clock_hz);
    hstx_di_queue_set_samples_per_line_fp(spl_fp);

    hstx_packet_t packet;
    hstx_data_island_t island;

    uint32_t acr_n;
    uint32_t acr_cts;
    get_acr_params(sample_rate, &acr_n, &acr_cts);
    hstx_packet_set_acr(&packet, acr_n, acr_cts);
    hstx_encode_data_island(&island, &packet, true, DI_HSYNC_ACTIVE);
    vblank_acr_vsync_on_len = build_line_with_di(vblank_acr_vsync_on, island.words, true, false);
    hstx_encode_data_island(&island, &packet, false, DI_HSYNC_ACTIVE);
    vblank_acr_vsync_off_len = build_line_with_di(vblank_acr_vsync_off, island.words, false, false);

    hstx_packet_set_audio_infoframe(&packet, sample_rate, 2, 16);
    hstx_encode_data_island(&island, &packet, true, DI_HSYNC_ACTIVE);
    vblank_infoframe_vsync_on_len = build_line_with_di(vblank_infoframe_vsync_on, island.words, true, false);
    hstx_encode_data_island(&island, &packet, false, DI_HSYNC_ACTIVE);
    vblank_infoframe_vsync_off_len = build_line_with_di(vblank_infoframe_vsync_off, island.words, false, false);
}

void video_output_init(uint16_t width, uint16_t height)
{
    frame_width = width;
    frame_height = height;

#if defined(PICO_HDMI_DUMP_COMMAND_LISTS) && PICO_HDMI_DUMP_COMMAND_LISTS
    dump_static_command_lists();
#endif

    // Configure clk_hstx for the current video mode
    // After set_sys_clock_khz(), clk_hstx needs to be reconfigured
    uint32_t sys_freq = clock_get_hz(clk_sys);

    clock_configure_int_divider(clk_hstx,
                                0, // No glitchless mux
                                CLOCKS_CLK_HSTX_CTRL_AUXSRC_VALUE_CLK_SYS, sys_freq, MODE_HSTX_CLK_DIV);

    // Claim DMA channels for HSTX (channels 0 and 1)
    dma_channel_claim(DMACH_PING);
    dma_channel_claim(DMACH_PONG);

    // Set v_total for audio packet timing
    hstx_di_queue_set_v_total(MODE_V_TOTAL_LINES);

    // Initialize HDMI audio packets (default 48kHz)
    configure_audio_packets(48000);

    hstx_packet_t packet;
    hstx_data_island_t island;

    // VIC=1 for 640x480, VIC=4 for 720p60, VIC=0 for non-standard timings (e.g. 240p)
    uint8_t vic = (height == 480) ? 1 : (height == 720) ? 4 : 0;
    hstx_packet_set_avi_infoframe(&packet, vic, 0);
    hstx_encode_data_island(&island, &packet, false, DI_HSYNC_ACTIVE);
    vblank_avi_infoframe_len = build_line_with_di(vblank_avi_infoframe, island.words, false, false);

    vblank_di_null_len =
        build_line_with_di(vblank_di_null, hstx_get_null_data_island(false, DI_HSYNC_ACTIVE), false, false);
    vactive_di_null_len =
        build_line_with_di(vactive_di_null, hstx_get_null_data_island(false, DI_HSYNC_ACTIVE), false, true);

    vblank_di_len = build_line_with_di(vblank_di_ping, hstx_get_null_data_island(false, DI_HSYNC_ACTIVE), false, false);
    memcpy(vblank_di_pong, vblank_di_ping, sizeof(vblank_di_ping));

    // Prefill the constant sync/timing header of both DVI active-line buffers;
    // only the pixel region is rewritten per line at run time.
    memcpy(vactive_dvi_buf[0], vactive_line_dvi, sizeof(vactive_line_dvi));
    memcpy(vactive_dvi_buf[1], vactive_line_dvi, sizeof(vactive_line_dvi));
}

void video_output_set_background_task(video_output_task_fn task)
{
    background_task = task;
}

bool video_output_get_dvi_mode(void)
{
    return dvi_mode;
}

void video_output_set_dvi_mode(bool enabled)
{
    dvi_mode = enabled;
}

// Enable packed-mono 4 bpp output (ABC80 video-displaylist branch).  Must be
// called BEFORE multicore_launch_core1() (the expander is configured once at
// core1 start).  Requires dvi_mode.
void video_output_set_4bpp(bool enabled)
{
    fourbpp_mode = enabled;
}

void video_output_set_scanline_callback(video_output_scanline_cb_t cb)
{
    scanline_callback = cb;
}

void video_output_set_vsync_callback(video_output_vsync_cb_t cb)
{
    vsync_callback = cb;
}

// RAM-resident: spins all the time, must not compete for the shared flash cache.
static void __no_inline_not_in_flash_func(background_loop)(void)
{
    while (1) {
        if (background_task) {
            background_task();
        }
        tight_loop_contents();
    }
}

void video_output_core1_run(void)
{
    // HSTX Hardware Setup
    if (fourbpp_mode) {
        // Packed-mono 4 bpp: every TMDS lane reads the same 4-bit field (NBITS=3,
        // ROT=0) of each pixel; the encoder left-justifies it (0xF -> 0xF0 ~white,
        // 0 -> black).  ENC: 8 pixels of 4 bits per 32-bit word.  RAW (sync/cmd
        // words) unchanged: whole word once.
        hstx_ctrl_hw->expand_tmds = 3 << HSTX_CTRL_EXPAND_TMDS_L2_NBITS_LSB | 0 << HSTX_CTRL_EXPAND_TMDS_L2_ROT_LSB |
                                    3 << HSTX_CTRL_EXPAND_TMDS_L1_NBITS_LSB | 0 << HSTX_CTRL_EXPAND_TMDS_L1_ROT_LSB |
                                    3 << HSTX_CTRL_EXPAND_TMDS_L0_NBITS_LSB | 0 << HSTX_CTRL_EXPAND_TMDS_L0_ROT_LSB;

        hstx_ctrl_hw->expand_shift =
            8 << HSTX_CTRL_EXPAND_SHIFT_ENC_N_SHIFTS_LSB | 4 << HSTX_CTRL_EXPAND_SHIFT_ENC_SHIFT_LSB |
            1 << HSTX_CTRL_EXPAND_SHIFT_RAW_N_SHIFTS_LSB | 0 << HSTX_CTRL_EXPAND_SHIFT_RAW_SHIFT_LSB;
    } else {
        hstx_ctrl_hw->expand_tmds = 4 << HSTX_CTRL_EXPAND_TMDS_L2_NBITS_LSB | 8 << HSTX_CTRL_EXPAND_TMDS_L2_ROT_LSB |
                                    5 << HSTX_CTRL_EXPAND_TMDS_L1_NBITS_LSB | 3 << HSTX_CTRL_EXPAND_TMDS_L1_ROT_LSB |
                                    4 << HSTX_CTRL_EXPAND_TMDS_L0_NBITS_LSB | 29 << HSTX_CTRL_EXPAND_TMDS_L0_ROT_LSB;

        hstx_ctrl_hw->expand_shift =
            2 << HSTX_CTRL_EXPAND_SHIFT_ENC_N_SHIFTS_LSB | 16 << HSTX_CTRL_EXPAND_SHIFT_ENC_SHIFT_LSB |
            1 << HSTX_CTRL_EXPAND_SHIFT_RAW_N_SHIFTS_LSB | 0 << HSTX_CTRL_EXPAND_SHIFT_RAW_SHIFT_LSB;
    }

    // CSR.N_SHIFTS/SHIFT is the TMDS output serializer (5 DDR shifts of 2 bits =
    // one 10-bit TMDS symbol) -- the same for any pixel format, so it is NOT
    // changed for 4 bpp (changing it kills the signal).
    hstx_ctrl_hw->csr = 0;
    hstx_csr_config = HSTX_CTRL_CSR_EXPAND_EN_BITS | (uint32_t)MODE_HSTX_CSR_CLKDIV << HSTX_CTRL_CSR_CLKDIV_LSB |
                      5U << HSTX_CTRL_CSR_N_SHIFTS_LSB | 2U << HSTX_CTRL_CSR_SHIFT_LSB | HSTX_CTRL_CSR_EN_BITS;
    hstx_ctrl_hw->csr = hstx_csr_config; // capture the exact boot csr so a park resync can full-reinit

    // ABC80-Pico note: pico_hdmi's default hstx_pins.h assumes CLK on
    // GP12/13 and D0/D1/D2 on GP14/15, 16/17, 18/19. The Pico-DVI-Sock
    // (Wren6991) board this project uses wires GP12-19 differently:
    // GP12=D0+, GP13=D0-, GP14=CK+, GP15=CK-, GP16=D2+, GP17=D2-,
    // GP18=D1+, GP19=D1-. Remap the HSTX bit[] outputs accordingly so
    // TMDS lanes land on the sock's expected pins.
    {
        uint32_t lane0_sel = 0 << HSTX_CTRL_BIT0_SEL_P_LSB | 1 << HSTX_CTRL_BIT0_SEL_N_LSB;
        uint32_t lane1_sel = 10 << HSTX_CTRL_BIT0_SEL_P_LSB | 11 << HSTX_CTRL_BIT0_SEL_N_LSB;
        uint32_t lane2_sel = 20 << HSTX_CTRL_BIT0_SEL_P_LSB | 21 << HSTX_CTRL_BIT0_SEL_N_LSB;

        hstx_ctrl_hw->bit[0] = lane0_sel;                                          // GP12 = D0+
        hstx_ctrl_hw->bit[1] = lane0_sel | HSTX_CTRL_BIT0_INV_BITS;                // GP13 = D0-
        hstx_ctrl_hw->bit[2] = HSTX_CTRL_BIT0_CLK_BITS;                            // GP14 = CK+
        hstx_ctrl_hw->bit[3] = HSTX_CTRL_BIT0_CLK_BITS | HSTX_CTRL_BIT0_INV_BITS;  // GP15 = CK-
        hstx_ctrl_hw->bit[4] = lane2_sel;                                          // GP16 = D2+
        hstx_ctrl_hw->bit[5] = lane2_sel | HSTX_CTRL_BIT0_INV_BITS;                // GP17 = D2-
        hstx_ctrl_hw->bit[6] = lane1_sel;                                          // GP18 = D1+
        hstx_ctrl_hw->bit[7] = lane1_sel | HSTX_CTRL_BIT0_INV_BITS;                // GP19 = D1-
    }

    // Set GPIO 12-19 to HSTX function (function 0 on RP2350)
    for (int i = PIN_HSTX_CLK; i <= PIN_HSTX_D2 + 1; ++i) {
        gpio_set_function(i, 0);
        gpio_set_slew_rate(i, GPIO_SLEW_RATE_FAST);
        gpio_set_drive_strength(i, GPIO_DRIVE_STRENGTH_12MA);
    }

    // DMA Setup
    dma_channel_config c = dma_channel_get_default_config(DMACH_PING);
    channel_config_set_chain_to(&c, DMACH_PONG);
    channel_config_set_dreq(&c, DREQ_HSTX);
    dma_channel_configure(DMACH_PING, &c, &hstx_fifo_hw->fifo, vblank_line_vsync_off, count_of(vblank_line_vsync_off),
                          false);

    c = dma_channel_get_default_config(DMACH_PONG);
    channel_config_set_chain_to(&c, DMACH_PING);
    channel_config_set_dreq(&c, DREQ_HSTX);
    dma_channel_configure(DMACH_PONG, &c, &hstx_fifo_hw->fifo, vblank_line_vsync_off, count_of(vblank_line_vsync_off),
                          false);

    dma_hw->ints0 = (1U << DMACH_PING) | (1U << DMACH_PONG);
    dma_hw->inte0 = (1U << DMACH_PING) | (1U << DMACH_PONG);
    irq_set_exclusive_handler(DMA_IRQ_0, dma_irq_handler);
    irq_set_priority(DMA_IRQ_0, 0);
    irq_set_enabled(DMA_IRQ_0, true);

    bus_ctrl_hw->priority = BUSCTRL_BUS_PRIORITY_DMA_W_BITS | BUSCTRL_BUS_PRIORITY_DMA_R_BITS;
    dma_channel_start(DMACH_PING);

    background_loop();
}

void pico_hdmi_set_audio_sample_rate(uint32_t sample_rate)
{
    configure_audio_packets(sample_rate);
}
