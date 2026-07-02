// Swedish (sv_SE) USB-HID -> byte-stream translation for the probe keyboard adapter.
//
// Output encoding (uint16_t): 0 = nothing; <=0xFF = one byte; >0xFF = two bytes
// (hi, lo) -- used for the UTF-8 sequences of the Latin-1 letters. This reproduces
// EXACTLY what a Swedish-layout terminal in a UTF-8 locale emits, so the ABC80
// target (which already decodes that stream in keyboard_vblank_poll) needs no change.
//
// HID usage codes are the Keyboard/Keypad page (0x07); index = keycode.

#ifndef KEYMAP_SE_H_
#define KEYMAP_SE_H_

#include <stdint.h>

// Dead-key sentinels (accents that compose with the next key).
enum {
    DEAD_ACUTE      = 0xF001,
    DEAD_GRAVE      = 0xF002,
    DEAD_DIAERESIS  = 0xF003,
    DEAD_CIRCUMFLEX = 0xF004,
    DEAD_TILDE      = 0xF005,
};
#define IS_DEAD(x) ((x) >= 0xF000)

#define KM_LEN 0x68

// Base (unshifted). Letters are filled by code (0x04..0x1D). Special keys that map
// to a single control/whitespace byte live here too.
static const uint16_t se_base[KM_LEN] = {
    [0x1E] = '1', [0x1F] = '2', [0x20] = '3', [0x21] = '4', [0x22] = '5',
    [0x23] = '6', [0x24] = '7', [0x25] = '8', [0x26] = '9', [0x27] = '0',

    [0x28] = 0x0D,  // Enter -> CR
    [0x29] = 0x1B,  // Esc
    [0x2A] = 0x7F,  // Backspace -> DEL (target maps -> 0x08)
    [0x2B] = 0x09,  // Tab (ABC80 forward-arrow)
    [0x2C] = 0x20,  // Space

    [0x2D] = '+',            // + ? \ key
    [0x2E] = DEAD_ACUTE,     // ´ ` key
    [0x2F] = 0xC3A5,         // å
    [0x30] = DEAD_DIAERESIS, // ¨ ^ ~ key
    [0x31] = '\'',           // ' * key
    [0x33] = 0xC3B6,         // ö
    [0x34] = 0xC3A4,         // ä
    [0x35] = 0,              // § ½  (no ABC80 glyph)
    [0x36] = ',',
    [0x37] = '.',
    [0x38] = '-',
    [0x64] = '<',            // ISO key left of Z

    // Keypad (assume NumLock on)
    [0x54] = '/', [0x55] = '*', [0x56] = '-', [0x57] = '+', [0x58] = 0x0D,
    [0x59] = '1', [0x5A] = '2', [0x5B] = '3', [0x5C] = '4', [0x5D] = '5',
    [0x5E] = '6', [0x5F] = '7', [0x60] = '8', [0x61] = '9', [0x62] = '0',
    [0x63] = '.',
};

// Shifted layer.
static const uint16_t se_shift[KM_LEN] = {
    [0x1E] = '!', [0x1F] = '"', [0x20] = '#', [0x21] = 0xC2A4 /*¤*/, [0x22] = '%',
    [0x23] = '&', [0x24] = '/', [0x25] = '(', [0x26] = ')', [0x27] = '=',

    [0x2D] = '?',
    [0x2E] = DEAD_GRAVE,      // `
    [0x2F] = 0xC385,         // Å
    [0x30] = DEAD_CIRCUMFLEX, // ^
    [0x31] = '*',
    [0x33] = 0xC396,         // Ö
    [0x34] = 0xC384,         // Ä
    [0x36] = ';',
    [0x37] = ':',
    [0x38] = '_',
    [0x64] = '>',
};

// AltGr (RightAlt) layer -- the programming punctuation.
static const uint16_t se_altgr[KM_LEN] = {
    [0x1F] = '@',            // AltGr+2
    [0x21] = '$',            // AltGr+4
    [0x24] = '{',            // AltGr+7
    [0x25] = '[',            // AltGr+8
    [0x26] = ']',            // AltGr+9
    [0x27] = '}',            // AltGr+0
    [0x2D] = '\\',           // AltGr++
    [0x30] = DEAD_TILDE,     // AltGr+¨  -> ~
    [0x64] = '|',            // AltGr+<
};

// Compose a dead accent with a base letter's ASCII code. Returns the precomposed
// UTF-8 (>0xFF) or 0 if the pair doesn't compose.
static inline uint16_t se_compose(uint16_t dead, uint8_t a) {
    switch (dead) {
        case DEAD_ACUTE: switch (a) {
            case 'a': return 0xC3A1; case 'e': return 0xC3A9; case 'i': return 0xC3AD;
            case 'o': return 0xC3B3; case 'u': return 0xC3BA; case 'y': return 0xC3BD;
            case 'A': return 0xC381; case 'E': return 0xC389; case 'I': return 0xC38D;
            case 'O': return 0xC393; case 'U': return 0xC39A; case 'Y': return 0xC39D;
        } break;
        case DEAD_GRAVE: switch (a) {
            case 'a': return 0xC3A0; case 'e': return 0xC3A8; case 'i': return 0xC3AC;
            case 'o': return 0xC3B2; case 'u': return 0xC3B9;
            case 'A': return 0xC380; case 'E': return 0xC388; case 'I': return 0xC38C;
            case 'O': return 0xC392; case 'U': return 0xC399;
        } break;
        case DEAD_DIAERESIS: switch (a) {
            case 'a': return 0xC3A4; case 'e': return 0xC3AB; case 'i': return 0xC3AF;
            case 'o': return 0xC3B6; case 'u': return 0xC3BC; case 'y': return 0xC3BF;
            case 'A': return 0xC384; case 'E': return 0xC38B; case 'I': return 0xC38F;
            case 'O': return 0xC396; case 'U': return 0xC39C;
        } break;
        case DEAD_CIRCUMFLEX: switch (a) {
            case 'a': return 0xC3A2; case 'e': return 0xC3AA; case 'i': return 0xC3AE;
            case 'o': return 0xC3B4; case 'u': return 0xC3BB;
            case 'A': return 0xC382; case 'E': return 0xC38A; case 'I': return 0xC38E;
            case 'O': return 0xC394; case 'U': return 0xC39B;
        } break;
        case DEAD_TILDE: switch (a) {
            case 'a': return 0xC3A3; case 'n': return 0xC3B1; case 'o': return 0xC3B5;
            case 'A': return 0xC383; case 'N': return 0xC391; case 'O': return 0xC395;
        } break;
    }
    return 0;
}

// The standalone character a dead key produces when it doesn't compose (e.g.
// pressed before Space) -- matches typical terminal behaviour.
static inline uint16_t se_dead_standalone(uint16_t dead) {
    switch (dead) {
        case DEAD_ACUTE:      return 0xC2B4; // ´
        case DEAD_GRAVE:      return '`';
        case DEAD_DIAERESIS:  return 0xC2A8; // ¨
        case DEAD_CIRCUMFLEX: return '^';
        case DEAD_TILDE:      return '~';
    }
    return 0;
}

#endif // KEYMAP_SE_H_
