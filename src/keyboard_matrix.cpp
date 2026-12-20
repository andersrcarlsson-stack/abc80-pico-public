// FW1: scan the ABC80 key matrix on the single PCB.
//
// Hardware (abc80_single, checked against the board's nets 2026-12-01):
//  * GP8-GP11 = column address A0-A3 -> U1 74HC154, which pulls the chosen column LOW.
//  * GP20, GP21, GP22, GP26 = rows R0-R3, internal pull-ups. A pressed key pulls its
//    row LOW through its diode (anode on the row) -> one diode per key = no ghosting.
//  * GP27 = UPPER CASE lamp (D56 inside SW14), high = on.
//  * Rows: R0 = number row, R1 = Q row (col 0 = UPPER CASE), R2 = A row (col 0 = CTRL),
//    R3 = Z row (col 0 and 11 = SHIFT) + the space bar (col 13). Columns left to right.
//
// Cost: once per video frame on Core 1, 14 columns x ~30 us settle = ~0.4 ms. Only SIO
// pin access and a cycle-count wait -- no APB/timer traffic (that upsets the video).
// Keys go into the same queue as the serial keyboard. That queue is fed from the
// video IRQ (keyboard_vblank_poll) too, so each enqueue here runs with IRQs off for a
// few instructions: never two producers at the same instant.
#include "keyboard_matrix.h"
#include "pico/stdlib.h"
#include "hardware/sync.h"

namespace {
constexpr uint     PIN_A0      = 8;                 // A0-A3 = GP8-GP11
constexpr uint32_t ADDR_MASK   = 0xFu << PIN_A0;
constexpr uint     ROW_PIN[4]  = {20, 21, 22, 26};
constexpr uint     PIN_LED     = 27;
constexpr uint32_t SETTLE_CYC  = 126 * 30;          // ~30 us at 126 MHz
constexpr int      COLS = 14, ROWS = 4;
constexpr uint8_t  DEBOUNCE    = 2;                 // frames a change must last
constexpr uint32_t REPEAT_WAIT = 30;                // frames before auto-repeat (~0.5 s)
constexpr uint32_t REPEAT_RATE = 4;                 // frames between repeats (~15/s)

// Special keys (not characters), in the 'normal' column of the table.
constexpr uint8_t K_SHIFT = 0xF1, K_CTRL = 0xF2, K_UPPER = 0xF3;

// The ABC80 keyboard's own code table: Luxor book fig. 6.2b ("Tangenternas koder"),
// key numbers 1-13 / 19-32 / 37-50 / 55-67 + 74 = our rows R0-R3, columns left to
// right. Four codes per key: normal, SHIFT, CTRL, CTRL+SHIFT (hex, 7-bit Swedish ASCII,
// SIS 63 61 27: { | } ~ ` = ä ö å ü é, [ \ ] ^ @ = Ä Ö Å Ü É, 0x24 = ¤).
// L = a letter key: UPPER CASE turns its normal code into the SHIFT code.
struct Key { uint8_t n, s, c, cs; bool letter; };
constexpr bool L = true, _ = false;
__not_in_flash("kbmap") const Key MAP[ROWS][COLS] = {   // in RAM: no flash reads on Core 1
    { // R0: keys 1-13 (col 13 is empty)
     {0x31,0x21,0x31,0x21,_},{0x32,0x22,0x32,0x22,_},{0x33,0x23,0x33,0x23,_},
     {0x34,0x24,0x34,0x24,_},{0x35,0x25,0x35,0x25,_},{0x36,0x26,0x36,0x26,_},
     {0x37,0x2F,0x37,0x2F,_},{0x38,0x28,0x38,0x28,_},{0x39,0x29,0x39,0x29,_},
     {0x30,0x3D,0x30,0x3D,_},{0x2B,0x3F,0x2B,0x3F,_},{0x60,0x40,0x00,0x00,L},
     {0x3C,0x3E,0x7F,0x7F,_},{0,0,0,0,_}},
    { // R1: key 19 UPPER CASE, 20-31 Q W E R T Y U I O P Å Ü, 32 RETURN
     {K_UPPER,0,0,0,_},
     {0x71,0x51,0x11,0x11,L},{0x77,0x57,0x17,0x17,L},{0x65,0x45,0x05,0x05,L},
     {0x72,0x52,0x12,0x12,L},{0x74,0x54,0x14,0x14,L},{0x79,0x59,0x19,0x19,L},
     {0x75,0x55,0x15,0x15,L},{0x69,0x49,0x09,0x09,L},{0x6F,0x4F,0x0F,0x1F,L},
     {0x70,0x50,0x10,0x00,L},{0x7D,0x5D,0x1D,0x1D,L},{0x7E,0x5E,0x1E,0x1E,L},
     {0x0D,0x0D,0x0D,0x0D,_}},
    { // R2: key 37 CTRL, 38-48 A S D F G H J K L Ö Ä, 49 ' *, 50 left arrow
     {K_CTRL,0,0,0,_},
     {0x61,0x41,0x01,0x01,L},{0x73,0x53,0x13,0x13,L},{0x64,0x44,0x04,0x04,L},
     {0x66,0x46,0x06,0x06,L},{0x67,0x47,0x07,0x07,L},{0x68,0x48,0x08,0x08,L},
     {0x6A,0x4A,0x0A,0x0A,L},{0x6B,0x4B,0x0B,0x1B,L},{0x6C,0x4C,0x0C,0x1C,L},
     {0x7C,0x5C,0x1C,0x1C,L},{0x7B,0x5B,0x1B,0x1B,L},{0x27,0x2A,0x27,0x2A,_},
     {0x08,0x08,0x08,0x08,_}},
    { // R3: key 55 SHIFT, 56-65 Z X C V B N M , . -, 66 SHIFT, 67 right arrow, 74 space
     {K_SHIFT,0,0,0,_},
     {0x7A,0x5A,0x1A,0x1A,L},{0x78,0x58,0x18,0x18,L},{0x63,0x43,0x03,0x03,L},
     {0x76,0x56,0x16,0x16,L},{0x62,0x42,0x02,0x02,L},{0x6E,0x4E,0x0E,0x1E,L},
     {0x6D,0x4D,0x0D,0x1D,L},{0x2C,0x3B,0x2C,0x3B,_},{0x2E,0x3A,0x2E,0x3A,_},
     {0x2D,0x5F,0x2D,0x5F,_},{K_SHIFT,0,0,0,_},{0x09,0x09,0x09,0x09,_},
     {0x20,0x20,0x20,0x20,_}},
};
constexpr bool is_special(uint8_t n) { return n >= K_SHIFT; }

bool     down[ROWS][COLS];      // debounced state
uint8_t  cnt[ROWS][COLS];       // frames the raw state has differed
bool     upper = false;         // UPPER CASE: LED off = normal mode (book p. 135)
uint8_t  rep_code;              // key being auto-repeated (0 = none)
uint32_t rep_timer;
uint32_t scans;                 // debug: read over SWD


void __not_in_flash_func(put)(MemoryBus& bus, uint8_t c) {
    const uint32_t s = save_and_disable_interrupts();
    bus.enqueueKey(c);
    restore_interrupts(s);
}
}

void keyboard_matrix_init() {
    gpio_init_mask(ADDR_MASK);
    gpio_set_dir_out_masked(ADDR_MASK);
    gpio_put_masked(ADDR_MASK, 0);
    for (uint p : ROW_PIN) { gpio_init(p); gpio_set_dir(p, GPIO_IN); gpio_pull_up(p); }
    gpio_init(PIN_LED);
    gpio_set_dir(PIN_LED, GPIO_OUT);
    gpio_put(PIN_LED, upper);
}

void __not_in_flash_func(keyboard_matrix_scan)(MemoryBus& bus) {
    scans++;
    bool shift = false, ctrl = false;
    uint8_t fresh[16]; int nfresh = 0;               // keys newly pressed this scan (N-key rollover)
    bool any_char_down = false;

    for (int c = 0; c < COLS; c++) {
        gpio_put_masked(ADDR_MASK, (uint32_t)c << PIN_A0);
        busy_wait_at_least_cycles(SETTLE_CYC);
        const uint32_t in = gpio_get_all();
        for (int r = 0; r < ROWS; r++) {
            const bool raw = !(in & (1u << ROW_PIN[r]));      // LOW = pressed
            if (raw != down[r][c]) {
                if (++cnt[r][c] >= DEBOUNCE) {
                    down[r][c] = raw; cnt[r][c] = 0;
                    if (raw) {                                  // new press
                        const Key& k = MAP[r][c];
                        if (k.n == K_UPPER) { upper = !upper; gpio_put(PIN_LED, upper); }
                        else if (!is_special(k.n) && (k.n || k.s) && nfresh < 16) fresh[nfresh++] = (uint8_t)(r * COLS + c + 1);
                    }
                }
            } else cnt[r][c] = 0;
            if (down[r][c]) {
                const uint8_t k = MAP[r][c].n;
                if (k == K_SHIFT) shift = true;
                else if (k == K_CTRL) ctrl = true;
                else if (!is_special(k)) any_char_down = true;
            }
        }
    }
    gpio_put_masked(ADDR_MASK, 0);

    auto code_of = [&](int idx) -> uint8_t {
        const Key& k = MAP[(idx - 1) / COLS][(idx - 1) % COLS];
        if (ctrl) return shift ? k.cs : k.c;                     // CTRL+C = 0x03 = break
        if (shift || (upper && k.letter)) return k.s;            // UPPER CASE: letters only
        return k.n;
    };

    if (nfresh) {                                    // send them all; repeat the last if held
        bus.setKeyHeld(true);                        // before queueing: the strobe stays up (INP(56))
        for (int i = 0; i < nfresh; i++) put(bus, code_of(fresh[i]));
        rep_code = fresh[nfresh - 1]; rep_timer = REPEAT_WAIT;
    } else if (rep_code) {
        const int r = (rep_code - 1) / COLS, c = (rep_code - 1) % COLS;
        if (!down[r][c] || !any_char_down) { rep_code = 0; bus.setKeyHeld(false); }
        else if (--rep_timer == 0) { put(bus, code_of(rep_code)); rep_timer = REPEAT_RATE; }
    }
}
