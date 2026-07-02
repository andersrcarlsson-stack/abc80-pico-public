// USB-HID keyboard host: read boot-protocol keyboard reports, translate via the
// Swedish keymap, and emit the resulting byte stream to the target over UART.
//
// The byte writer lives in main.c (it owns uart1); we call kbd_uart_putc().

#include <stdint.h>
#include <stdbool.h>

#include "pico/stdlib.h"
#include "tusb.h"
#include "keymap_se.h"

// Provided by main.c
void kbd_uart_putc(uint8_t b);

// ---- typematic (auto-repeat) tuning ----
#define REPEAT_DELAY_MS     400   // hold this long before repeating
#define REPEAT_INTERVAL_MS   45   // then repeat this often

// ---- state ----
static hid_keyboard_report_t prev_report = { 0, 0, {0} };
static bool     caps_lock   = false;
static uint16_t pending_dead = 0;   // dead accent awaiting the next key

static uint8_t  repeat_kc   = 0;    // keycode currently repeating (0 = none)
static uint8_t  repeat_mods = 0;
static uint32_t repeat_at   = 0;    // absolute ms of next repeat

// --------------------------------------------------------------------------

static void emit_out(uint16_t v) {
    if (v == 0) return;
    if (v <= 0xFF) {
        kbd_uart_putc((uint8_t)v);
    } else {                    // 2-byte UTF-8 (0xC2xx / 0xC3xx)
        kbd_uart_putc((uint8_t)(v >> 8));
        kbd_uart_putc((uint8_t)(v & 0xFF));
    }
}

// Translate one keycode+modifiers and emit its bytes (honouring dead keys).
static void handle_key(uint8_t kc, uint8_t mods) {
    const bool shift = mods & (KEYBOARD_MODIFIER_LEFTSHIFT | KEYBOARD_MODIFIER_RIGHTSHIFT);
    const bool altgr = mods & KEYBOARD_MODIFIER_RIGHTALT;
    // AltGr on many keyboards also asserts LeftCtrl -- don't mistake it for Ctrl.
    const bool ctrl  = (mods & (KEYBOARD_MODIFIER_LEFTCTRL | KEYBOARD_MODIFIER_RIGHTCTRL)) && !altgr;

    uint16_t out;

    if (kc >= 0x04 && kc <= 0x1D) {                 // letter a..z
        if (ctrl) { emit_out((uint16_t)(kc - 0x04 + 1)); return; } // Ctrl+A..Z -> 0x01..0x1A (Ctrl+C=break)
        const bool upper = shift ^ caps_lock;
        out = (uint16_t)((kc - 0x04) + (upper ? 'A' : 'a'));
    } else {
        if (kc >= KM_LEN) return;
        if (altgr && se_altgr[kc])      out = se_altgr[kc];
        else if (shift && se_shift[kc]) out = se_shift[kc];
        else                            out = se_base[kc];
    }

    if (out == 0) return;

    if (IS_DEAD(out)) { pending_dead = out; return; }

    if (pending_dead) {
        uint16_t comp = (out <= 0xFF) ? se_compose(pending_dead, (uint8_t)out) : 0;
        if (comp) {
            emit_out(comp);
        } else {
            emit_out(se_dead_standalone(pending_dead));
            emit_out(out);
        }
        pending_dead = 0;
        return;
    }

    emit_out(out);
}

static bool key_in_report(const hid_keyboard_report_t* r, uint8_t kc) {
    for (int i = 0; i < 6; i++) if (r->keycode[i] == kc) return true;
    return false;
}

static void process_kbd_report(const hid_keyboard_report_t* r) {
    const uint32_t now = to_ms_since_boot(get_absolute_time());

    for (int i = 0; i < 6; i++) {
        uint8_t kc = r->keycode[i];
        if (kc == 0) continue;
        if (key_in_report(&prev_report, kc)) continue;   // still-held: not a new press

        if (kc == 0x39) { caps_lock = !caps_lock; continue; } // CapsLock toggle

        handle_key(kc, r->modifier);

        // this key becomes the repeat candidate
        repeat_kc   = kc;
        repeat_mods = r->modifier;
        repeat_at   = now + REPEAT_DELAY_MS;
    }

    // If the repeating key was released, stop repeating.
    if (repeat_kc && !key_in_report(r, repeat_kc)) repeat_kc = 0;

    prev_report = *r;
}

// Called from the main loop: drive typematic repeat.
void hid_app_task(void) {
    if (!repeat_kc) return;
    const uint32_t now = to_ms_since_boot(get_absolute_time());
    if ((int32_t)(now - repeat_at) < 0) return;
    handle_key(repeat_kc, repeat_mods);
    repeat_at = now + REPEAT_INTERVAL_MS;
}

// --------------------------------------------------------------------------
// TinyUSB host HID callbacks
// --------------------------------------------------------------------------

void tuh_hid_mount_cb(uint8_t dev_addr, uint8_t instance,
                      uint8_t const* desc_report, uint16_t desc_len) {
    (void)desc_report; (void)desc_len;
    if (tuh_hid_interface_protocol(dev_addr, instance) == HID_ITF_PROTOCOL_KEYBOARD) {
        // Boot protocol -> fixed 8-byte reports, simplest to parse.
        tuh_hid_set_protocol(dev_addr, instance, HID_PROTOCOL_BOOT);
        tuh_hid_receive_report(dev_addr, instance);
    }
}

void tuh_hid_umount_cb(uint8_t dev_addr, uint8_t instance) {
    (void)dev_addr; (void)instance;
    repeat_kc = 0;
    pending_dead = 0;
    for (int i = 0; i < 6; i++) prev_report.keycode[i] = 0;
    prev_report.modifier = 0;
}

void tuh_hid_report_received_cb(uint8_t dev_addr, uint8_t instance,
                                uint8_t const* report, uint16_t len) {
    if (tuh_hid_interface_protocol(dev_addr, instance) == HID_ITF_PROTOCOL_KEYBOARD) {
        if (len >= sizeof(hid_keyboard_report_t)) {
            process_kbd_report((const hid_keyboard_report_t*)report);
        }
    }
    tuh_hid_receive_report(dev_addr, instance); // keep the reports flowing
}
