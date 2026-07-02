#include "pico/stdlib.h"
#include "pico/multicore.h"
#include "hardware/clocks.h"
#include "hardware/gpio.h"
#include "hardware/uart.h"
#include "hardware/irq.h"

#include "memory.h"
#include "z80.h"
#include "display.h"
#include "disk_controller.h"

#include "pico_hdmi/hstx_data_island_queue.h"
#include "pico_hdmi/video_output.h"

static MemoryBus bus;
static Z80Cpu    cpu;

// Core 1 background task: periodic framebuffer re-render from VRAM and an
// LED heartbeat (~1 Hz). Called repeatedly from video_output_core1_run()'s
// tight loop.
static void core1_background_task() {
    static uint32_t last_frame = 0;
    static bool     led_state  = false;

    // M3: if Core 0 is writing the floppy image to flash, park here (in RAM, IRQs on)
    // until it's done. Returns instantly otherwise. Checked every loop iteration (not
    // just per-frame) so Core 0's wait for the park ack is bounded to microseconds. The
    // per-line DVI IRQ keeps running (video glitch-free) -- only the flash-resident
    // vsync keyboard poll is suspended for the duration, inside the park.
    disk_flash_core1_park();

    uint32_t frame = video_frame_count;
    if (frame != last_frame) {
        last_frame = frame;

        if ((frame % 30) == 0) {
            led_state = !led_state;
            gpio_put(PICO_DEFAULT_LED_PIN, led_state);
        }

        display_render(bus);
    }
}

// Keyboard input, drained from the UART0 RX FIFO once per frame at the START of
// vertical blanking (this runs on Core 1, from the pico_hdmi vsync callback).
// Reading the UART *during active video* -- whether by polling the Z80 loop or
// via a Core-0 RX interrupt -- collides on the peripheral bus with the DMA
// feeding pixels to the HSTX FIFO and triggers a FIFO-underflow storm.  During
// vblank the DMA only feeds blank lines (which drain slowly and can't underflow),
// so the read is harmless here.  Bounded to a few bytes/frame (60 fps * 8 =
// 480 B/s, far more than human typing).  Producer Core 1 / consumer Core 0 (the
// Z80) matches the key queue's SPSC design.
// Map a 2-byte UTF-8 Latin-1-supplement char (lead 0xC2 or 0xC3, plus 2nd byte
// b) to the ABC80 Swedish national-variant code; 0 = unsupported (dropped).
// The host terminal sends e.g. 'ö' as 0xC3 0xB6 and '¤' as 0xC2 0xA4, but the
// ABC80 expects 0x7C and 0x24 respectively.
static uint8_t utf8_to_abc80(uint8_t lead, uint8_t b) {
    if (lead == 0xC3) {
        switch (b) {
            case 0xA4: return 0x7B; // ä
            case 0xB6: return 0x7C; // ö
            case 0xA5: return 0x7D; // å
            case 0xBC: return 0x7E; // ü
            case 0xA9: return 0x60; // é
            case 0x84: return 0x5B; // Ä
            case 0x96: return 0x5C; // Ö
            case 0x85: return 0x5D; // Å
            case 0x9C: return 0x5E; // Ü
            case 0x89: return 0x40; // É
        }
    } else if (lead == 0xC2) {
        switch (b) {
            case 0xA4: return 0x24; // ¤  (ABC80 has ¤ where US-ASCII has $)
        }
    }
    return 0;
}

static void keyboard_vblank_poll() {
    static uint8_t utf8_lead = 0; // pending 0xC2/0xC3 lead byte across reads, else 0
    for (int i = 0; i < 8 && uart_is_readable(uart0); i++) {
        uint8_t c = (uint8_t)uart_getc(uart0);
        if (utf8_lead) {                          // 2nd byte of a 2-byte UTF-8 char
            uint8_t abc = utf8_to_abc80(utf8_lead, c);
            utf8_lead = 0;
            if (abc) bus.enqueueKey(abc);
        } else if (c == 0xC2 || c == 0xC3) {      // 1st byte: wait for the 2nd
            utf8_lead = c;
        } else {                                  // plain 7-bit ASCII / control
            // Terminal Backspace (DEL 0x7F) -> ABC80 backspace (BS 0x08).  Tab
            // (0x09) passes straight through and is the ABC80 forward-arrow.
            if (c == 0x7F) c = 0x08;
            bus.enqueueKey(c);
        }
    }
}

int main() {
    set_sys_clock_khz(126000, true); // required for HSTX DVI DDR mode (252 Mbps)

    stdio_init_all(); // routes stdio to UART0 (GP0/GP1); also inits uart0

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
    video_output_set_vsync_callback(keyboard_vblank_poll); // drain keyboard in vblank

    // M3: populate the flash persistence region BEFORE Core 1/video starts (so this
    // one-time ~1-2 s whole-image write needs no park and can't glitch). No-op once
    // flash already holds this factory disk -- i.e. every boot after the first.
    disk_flash_boot_init();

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
        // HEAP is left 0 by ROM init; set it to BOFA so the canal allocator
        // doesn't land in ROM and trigger a fatal restart.
        uint16_t bofa = bus.read(0xFE1C) | (uint16_t(bus.read(0xFE1D)) << 8);
        bus.write(0xFE20, bofa & 0xFF);
        bus.write(0xFE21, bofa >> 8);
    }

    // M3: the ROM's boot scan has now written DR0: (those writes stayed in RAM). From
    // here on, a SAVE also flushes to flash -- enable persistence past the boot phase.
    disk_enable_persist();

    // Core 0: tight Z80 loop
    //
    // ABC80 has TWO periodic interrupt sources, both paced off the video frame
    // counter (~60 Hz, updated by Core 1 -- a cheap volatile read, no timer/APB
    // poll in the hot loop):
    //
    //  * Maskable INT (keyboard): the PIO combines its port-A/B INT into the Z80
    //    INT, acknowledged in IM2 with vector 0x34 (I=0 -> ISR via 0x0034 ->
    //    0x031E).  Scans the keyboard + the break key (Ctrl+C).  raiseInt() only
    //    latches the line; the CPU accepts it when IFF1 (EI) is set.
    //  * NMI (real-time clock): on the real ABC80 the NMI is the 50 Hz mains tick;
    //    its handler (vector 0x0066 -> 0x0047) decrements the prescaler/clock
    //    counters at 0xFDEF-0xFDF2.  The emulator never asserted it, so the clock
    //    sat frozen at 0.  We fire it on 5 of every 6 frames so a ~60 Hz frame
    //    rate yields ~50 Hz, keeping the clock roughly real-time for ~free.
    uint32_t lastIntFrame = video_frame_count;
    uint32_t nmiFrameDiv  = 0;
    while (true) {
        uint16_t pc = cpu.getPC();
        cpu.step();

        uint32_t frame = video_frame_count;
        if (frame != lastIntFrame) {
            lastIntFrame = frame;
            bus.keyboardTick();  // pace the key press/release pulse with the tick
            cpu.raiseInt(0x34);  // PIO keyboard vector (maskable INT)
            if (++nmiFrameDiv >= 6) nmiFrameDiv = 0; // drop 1 in 6: ~60 Hz -> ~50 Hz
            else cpu.raiseNMI();                     // 50 Hz mains tick -> RTC
        }

        // ROM canal-name workaround: after POP IX at 0x2093, the inline canal's
        // name field (IX+0B..0D) may contain stale bytes that cause the format
        // table scan to miss the screen output entry.  Force spaces so the
        // wildcard match in the lookup succeeds.
        if (pc == 0x2093) {
            uint16_t ix = cpu.getIX();
            bus.write(ix + 0x0B, 0x20);
            bus.write(ix + 0x0C, 0x20);
            bus.write(ix + 0x0D, 0x20);
        }
    }
}
