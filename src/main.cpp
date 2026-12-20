#include "pico/stdlib.h"
#include "pico/multicore.h"
#include "hardware/clocks.h"
#include "hardware/gpio.h"
#include "hardware/irq.h"

#include "memory.h"
#include "z80.h"
#include "display.h"
#include "disk_controller.h"
#include "hardware/structs/m33.h"
#include "audio_out.h"
#include "hot_code.h"
#include "keyboard_matrix.h"

#include "pico_hdmi/hstx_data_island_queue.h"
#include "pico_hdmi/video_output.h"

static MemoryBus bus;
static Z80Cpu    cpu;

// Core 1 background task: periodic framebuffer re-render from VRAM and an
// LED heartbeat (~1 Hz). Called repeatedly from video_output_core1_run()'s
// tight loop.
static void __no_inline_not_in_flash_func(core1_background_task)() {
    static uint32_t last_frame = 0;
    static bool     led_state  = false;

    // M3: if Core 0 is writing the floppy image to flash, park here until it's done
    // (RAM spin, IRQs OFF, video and audio DMA stopped = a quiet bus; the picture
    // restarts after). Returns instantly otherwise. Checked every loop iteration (not
    // just per-frame) so Core 0's wait for the park ack is bounded to microseconds.
    disk_flash_core1_park();

    // Phase 5: sound output -- Core 1 refills the audio DMA blocks from this loop.
    static bool audio_started = false;
    if (!audio_started) { audio_started = true; audio_out_init(&bus); }

    uint32_t frame = video_frame_count;
    if (frame != last_frame) {
        last_frame = frame;

        // Once per frame, right after vsync (blanking): touching DMA/peripheral
        // registers during active video is what upsets the HSTX feed (see the
        // keyboard note below). Blocks are ~46 ms, frames ~17 ms -- plenty.
        keyboard_matrix_scan(bus);   // FW1: the PCB key matrix (~0.4 ms, SIO only)
        audio_out_poll();

        if ((frame % 30) == 0) {
            led_state = !led_state;
            gpio_put(PICO_DEFAULT_LED_PIN, led_state);
        }

        display_render(bus);
    }
}

// V24 (RS-232) on the PCB: Z80 PIO port B bits 0-4 are plain pins to the RS-232 module.
// Bit 0 RxD <- GP1, bit 1 CTS <- GP2, bit 2 DCD <- GP4; bit 3 TxD -> GP0, bit 4 RTS -> GP3.
// The module's line drivers/receivers invert exactly like the original 75188/75189, so
// the logic levels at the PIO match a real ABC80. V24 software bit-bangs these pins (the
// ABC80 ROM has no V24 driver). SIO access only: single-cycle, no APB traffic.
static constexpr uint32_t V24_TXD = 0, V24_RXD = 1, V24_CTS = 2, V24_RTS = 3, V24_DCD = 4;
static uint8_t __not_in_flash_func(v24_in)() {
    const uint32_t g = sio_hw->gpio_in;
    return (uint8_t)(((g >> V24_RXD) & 1) | (((g >> V24_CTS) & 1) << 1) | (((g >> V24_DCD) & 1) << 2));
}
static void __not_in_flash_func(v24_out)(uint8_t pb) {
    const uint32_t m = (1u << V24_TXD) | (1u << V24_RTS);
    const uint32_t v = (((pb >> 3) & 1u) << V24_TXD) | (((pb >> 4) & 1u) << V24_RTS);
    sio_hw->gpio_togl = (sio_hw->gpio_out ^ v) & m;
}
static void v24_init() {
    for (uint32_t p : {V24_TXD, V24_RXD, V24_CTS, V24_RTS, V24_DCD}) gpio_init(p);
    gpio_put(V24_TXD, 1);                    // idle line (mark) until a program drives it
    gpio_put(V24_RTS, 0);
    gpio_set_dir(V24_TXD, GPIO_OUT);
    gpio_set_dir(V24_RTS, GPIO_OUT);
    bus.v24In  = v24_in;
    bus.v24Out = v24_out;
}

volatile uint32_t z80_lag_drops = 0;   // debug: times the 3 MHz throttle gave up catching up

static void __no_inline_not_in_flash_func(z80_run)() {
    // Core 0: tight Z80 loop
    //
    // ABC80 has TWO periodic interrupt sources, both paced off the video frame
    // counter (~60 Hz, updated by Core 1 -- a cheap volatile read, no timer/APB
    // poll in the hot loop):
    //
    //  * Maskable INT (keyboard): the PIO combines its port-A/B INT into the Z80
    //    INT, acknowledged in IM2 with vector 0x34 (I=0 -> ISR via 0x0034 ->
    //    0x031E).  Raised once per key (press or auto-repeat).  raiseInt() only
    //    latches the line; the CPU accepts it when IFF1 (EI) is set.
    //  * NMI (real-time clock): on the real ABC80 the NMI is the 50 Hz mains tick;
    //    its handler (vector 0x0066 -> 0x0047) decrements the prescaler/clock
    //    counters at 0xFDEF-0xFDF2.  The emulator never asserted it, so the clock
    //    sat frozen at 0.  We fire it on 5 of every 6 frames so a ~60 Hz frame
    //    rate yields ~50 Hz, keeping the clock roughly real-time for ~free.
    //  * PIO port A strobe (V24): on a real ABC80 the port A strobe ASTB toggles every
    //    video line (15 600 lines/s), so with port A in mode 1 and interrupts on (what
    //    SOFTSIO and similar V24 drivers do) the CPU gets 7 800 interrupts/s -- their
    //    serial bit clock. We pace them off our own video line counter (31 500 lines/s):
    //    one interrupt every 31500/7800 = 4.0385 lines, kept in 16.16 fixed point.
    //    While port A is in that mode the 60 Hz keyboard interrupt is not raised (on the
    //    real machine port A then interrupts only on its strobe).
    constexpr uint32_t ASTB_STEP = (uint32_t)((31500ull << 16) / 7800);   // lines per tick, 16.16
    uint32_t lastIntFrame = video_frame_count;
    uint32_t nmiFrameDiv  = 0;
    uint32_t lastLine     = video_line_count;
    uint32_t astbAcc      = 0;

    // 3 MHz throttle: after each instruction wait until a real ABC80 (Z80 at 2.9952 MHz =
    // 11.9808 MHz / 4) would have finished it. Paced by this core's own cycle counter
    // (DWT CYCCNT, on the core's private bus: no APB/AHB traffic, so no effect on the HSTX
    // feed). If we fall behind by more than 1 ms (a flash write parks us for ~50 ms), the lost
    // time is dropped instead of caught up in a burst. The boot phase above runs unthrottled.
    m33_hw->demcr    |= M33_DEMCR_TRCENA_BITS;
    m33_hw->dwt_ctrl |= M33_DWT_CTRL_CYCCNTENA_BITS;
    constexpr uint32_t CYC_PER_T_Q12 = (uint32_t)(((126000000ull << 12) + 2995200 / 2) / 2995200);
    constexpr int32_t  MAX_LAG       = 126000;          // 1 ms
    uint32_t due = m33_hw->dwt_cyccnt, dueFrac = 0;
    while (true) {
        const uint32_t t = cpu.step();
        bus.addClock(t);                                // time stamps for OUT 6 (sound)
        dueFrac += t * CYC_PER_T_Q12;
        due     += dueFrac >> 12;
        dueFrac &= 0xFFF;
        int32_t early = (int32_t)(due - m33_hw->dwt_cyccnt);
        if (early < -MAX_LAG) { due -= early; z80_lag_drops = z80_lag_drops + 1; }
        // (The spin count is only a safety net: never hang if the counter should stop.)
        for (int guard = 2000; early > 0 && guard > 0; guard--)
            early = (int32_t)(due - m33_hw->dwt_cyccnt);

        const uint32_t line = video_line_count;
        if (line != lastLine) {
            const uint32_t dl = line - lastLine;
            lastLine = line;
            if (bus.pioAStrobeInts()) {
                astbAcc += dl << 16;
                if (astbAcc >= ASTB_STEP) {
                    astbAcc -= ASTB_STEP;
                    if (astbAcc >= ASTB_STEP) astbAcc = 0;   // fell behind (e.g. a flash park): don't burst
                    cpu.raiseInt(bus.pioAVector());
                }
            } else {
                astbAcc = 0;
            }
        }

        uint32_t frame = video_frame_count;
        if (frame != lastIntFrame) {
            lastIntFrame = frame;
            // One interrupt per key (press or auto-repeat), like the PIO's strobe edge.
            if (bus.keyboardTick() && bus.pioAKeyInts())
                cpu.raiseInt(bus.pioAVector());  // vector 0x34 from the ROM
            if (++nmiFrameDiv >= 6) nmiFrameDiv = 0; // drop 1 in 6: ~60 Hz -> ~50 Hz
            else cpu.raiseNMI();                     // 50 Hz mains tick -> RTC
        }

        // (Removed 2026-12-18: a "canal name" patch at PC 0x2093 that wrote spaces into a
        // new canal descriptor. The ROM allocates it from the HEAP (0x336B), which zero-fills
        // it; the "stale bytes" only appeared while HEAP was broken -- see memory.cpp.)
    }
}

int main() {
    audio_out_quiet_pins();          // FW3: amp pins low at once (no boot static)
    set_sys_clock_khz(126000, true); // required for HSTX DVI DDR mode (252 Mbps)

    v24_init();      // GP0-GP4 = the V24 port (no UART console any more)

    gpio_init(PICO_DEFAULT_LED_PIN);
    gpio_set_dir(PICO_DEFAULT_LED_PIN, GPIO_OUT);

    cpu.attachBus(bus);
    cpu.reset();

    sleep_ms(500);

    display_init();
    hstx_di_queue_init();
    video_output_init(640, 480);
    video_output_set_dvi_mode(true); // DVI Sock has no audio path
    video_output_set_4bpp(true);     // packed-mono 4 bpp framebuffer (must precede core1 launch)
    video_output_set_scanline_callback(display_scanline_callback);
    video_output_set_background_task(core1_background_task);

    // Seed any floppy flash region that isn't set up yet, BEFORE Core 1/video starts
    // (so these one-time whole-image writes need no park and can't glitch). No-op on
    // every boot after the first.
    disk_flash_boot_init();

    keyboard_matrix_init();                    // FW1: matrix pins (before Core 1)

    disk_park_hook_pause  = audio_out_pause;   // stop audio DMA during flash writes
    disk_park_hook_resume = audio_out_resume;

    multicore_launch_core1(video_output_core1_run);

    // Boot phase: run until ROM reaches its idle loop
    {
        uint32_t n = 0;
        uint16_t prevPC = 0;
        uint32_t same = 0;
        while (n < 5000000) {
            cpu.step();
            n++;
            uint16_t pc = cpu.getPC();
            if (pc == prevPC) { if (++same > 20000) break; }
            else { same = 0; prevPC = pc; }
        }
        // (Removed 2026-12-18: a boot-time HEAP = BOFA override. The ROM sets HEAP itself,
        // to end of program + 1; the override pointed it one byte too low.)
    }

    // The ROM's boot scan is over (its one DR0: write -- the free map, unchanged -- was
    // dropped). From here on, disk writes go to flash.
    disk_enable_persist();

    z80_run();          // never returns
}
