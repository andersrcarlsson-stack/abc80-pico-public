#include "display.h"

#include "embedded_char_rom.h"
#include "hot_code.h"

#include "pico.h"

#include <string.h>

// Provided by pico_hdmi (video_output.c); incremented once per video frame.
// Used for blink timing so display_render never touches the timer spinlock,
// which would disable interrupts on Core 1 and steal DMA-IRQ latency headroom.
extern volatile uint32_t video_frame_count;

// VRAM -> 480x480 framebuffer -> HSTX scanline pipeline. See ARCHITECTURE.md,
// "Phase 2 - Rendering specification" for the VRAM mode-switching rules and
// block mosaic bit layout this file implements.

namespace {

constexpr int FB_WIDTH     = 480;
constexpr int FB_HEIGHT    = 480;
constexpr int FB_ROW_BYTES = FB_WIDTH / 2; // 240 (4 bpp packed: 2 px/byte)
constexpr int COLS         = 40;
constexpr int ROWS         = 24;
constexpr int CELL_W       = 12;
constexpr int CELL_H       = 20;
constexpr int H_BORDER_PX  = 80; // black band each side of the 480px active area

// 4 bpp packed-mono framebuffer (matches video_output_set_4bpp): one nibble per
// pixel, 0xF -> ~white, 0x0 -> black (all three TMDS lanes read the nibble).
// Within a byte the LOW nibble is the left/even pixel, the HIGH nibble the
// right/odd pixel -- so a framebuffer row IS the exact word stream HSTX consumes
// for the active image, and the scanline callback streams it directly (no
// per-pixel expansion).
// Word-aligned so the scanline IRQ can stream rows as uint32_t (240 B/row, a
// multiple of 4) without a flash-resident memcpy -- see display_scanline_callback.
alignas(uint32_t) uint8_t framebuffer[FB_HEIGHT][FB_ROW_BYTES];

uint8_t prevVram[ROWS][COLS];
bool    firstRender = true;

// Per-cell blink-attribute map: blinkCell[r][c] != 0 when cell (r,c) has the
// ABC80 blink attribute (VRAM bit 7).  Written by display_render, read by
// display_scanline_callback to blank those cells during the blink-off phase as an
// OUTPUT-ONLY overlay (no framebuffer write -> no DMA contention).  A byte map
// (not a 64-bit mask) keeps the IRQ callback's code small enough for scratch RAM.
volatile uint8_t blinkCell[ROWS][COLS];

// Scanline -> text row lookup, so the IRQ callback needs no divide.  display_init.
uint8_t lineToRow[FB_HEIGHT];

// Blink cadence (the software equivalent of the ABC80's discrete blink signal):
// video_frame_count is the global ~60 Hz frame counter, constant within a frame,
// so the phase (frame / BLINK_HALF_FRAMES) & 1 read per-scanline gives one global
// signal for the whole screen.  10 -> a 20-frame cycle = 3.0 Hz, close to the
// ABC80's 3.125 Hz.  (A constant divide is cheap; once-per-frame caching proved flaky.)
constexpr uint32_t BLINK_HALF_FRAMES = 10;

// ABC80 cursor cell, packed (row << 8) | col.  Updated each frame by
// display_render (from 0xFDF3/0xFDF4) and read by the scanline callback to draw
// a steady full-block cursor as an OUTPUT-ONLY overlay -- no framebuffer write,
// so it can't contend with the DMA / cause a storm.  0xFFFF = none/off-screen.
volatile uint16_t cursorRC = 0xFFFF;

// ABC80 VRAM interlaced layout: row N, col 0 starts at this address
inline uint16_t vramRowAddr(int row) {
    return 0x7C00 + (row / 8) * 40 + (row % 8) * 128;
}

inline void setPixel(int row, int col, bool on) {
    // The HSTX 4 bpp expander shifts-then-outputs, emitting each 8px word's
    // nibbles rotated (1,2,3,4,5,6,7,0).  Compensate by storing pixel `col` into
    // nibble (col%8 + 1)%8 of its word -> global nibble (col & ~7) | ((col+1)&7).
    int g = (col & ~7) | ((col + 1) & 7);
    uint8_t &b = framebuffer[row][g >> 1];
    if (g & 1) b = on ? (uint8_t)(b | 0xF0) : (uint8_t)(b & 0x0F); // odd nibble = high
    else       b = on ? (uint8_t)(b | 0x0F) : (uint8_t)(b & 0xF0); // even nibble = low
}

// Render a character ROM glyph (code 0x00-0x7F) into cell (cellRow, cellCol)
// at 2x scale (6x10 source -> 12x20 px).
uint8_t font[sizeof(embedded_char_rom)];   // RAM copy, filled by display_init

void HOT_FUNC(renderGlyph)(int cellRow, int cellCol, uint8_t code) {
    int baseRow = cellRow * CELL_H;
    int baseCol = cellCol * CELL_W;
    for (int sl = 0; sl < 10; sl++) {
        uint8_t bits = font[code * 10 + sl];
        int py = baseRow + sl * 2;
        for (int p = 0; p < 6; p++) {
            bool on = (bits >> (6 - p)) & 1;
            int px = baseCol + p * 2;
            setPixel(py,     px,     on);
            setPixel(py,     px + 1, on);
            setPixel(py + 1, px,     on);
            setPixel(py + 1, px + 1, on);
        }
    }
}

// Render a Teletext G1 block mosaic (6-bit pattern, see ARCHITECTURE.md)
// into cell (cellRow, cellCol) using 7+6+7 row bands at 2x scale.
void HOT_FUNC(renderMosaic)(int cellRow, int cellCol, uint8_t pattern) {
    int baseRow = cellRow * CELL_H;
    int baseCol = cellCol * CELL_W;
    for (int y = 0; y < CELL_H; y++) {
        int band = (y < 7) ? 0 : (y < 13) ? 1 : 2; // top / middle / bottom
        for (int x = 0; x < CELL_W; x++) {
            int side = (x < 6) ? 0 : 1; // left / right
            bool on = (pattern >> (band * 2 + side)) & 1;
            setPixel(baseRow + y, baseCol + x, on);
        }
    }
}

// Render one VRAM row (40 bytes) into the framebuffer, following the ABC80
// text/graphics mode switching rules.  The cell CONTENT is always rendered
// steadily (no software blink); the ~1.9 Hz blink is applied separately as an
// output-only overlay in the scanline callback.  Also records each cell's blink
// attribute (VRAM bit 7) into blinkCell[row], in sync with the content written.
void HOT_FUNC(renderRow)(const uint8_t *vram, int row) {
    bool modeGraphics = false; // each row starts in text mode

    for (int col = 0; col < COLS; col++) {
        uint8_t v = vram[col];

        // Graphics-mode markers. The ROM's PRINT/TTY path strips bit 7 on output,
        // so CHR$(151)/CHR$(135) reach VRAM as 0x17/0x07 (verified on HW: PRINT
        // CHR$(151) stores 23). POKE/direct writes keep the full 0x97/0x87. Accept
        // both forms. The marker cell itself renders blank.
        if (v == 0x17 || v == 0x97) { modeGraphics = true;  renderGlyph(row, col, 0x20); blinkCell[row][col] = 0; continue; }
        if (v == 0x07 || v == 0x87) { modeGraphics = false; renderGlyph(row, col, 0x20); blinkCell[row][col] = 0; continue; }

        uint8_t code = v & 0x7F;
        blinkCell[row][col] = (v & 0x80) ? 1 : 0; // blink attribute -> overlay handles it

        if (!modeGraphics) {
            renderGlyph(row, col, code);
        } else if (code >= 0x40 && code <= 0x5F) {
            renderGlyph(row, col, code); // graphics mode passthrough (uppercase ASCII)
        } else if ((code >= 0x20 && code <= 0x3F) || (code >= 0x60 && code <= 0x7F)) {
            uint8_t pattern = (code <= 0x3F) ? (uint8_t)(code - 0x20) : (uint8_t)(code - 0x60 + 32);
            renderMosaic(row, col, pattern);
        } else {
            renderGlyph(row, col, code); // 0x00-0x1F: char ROM is blank
        }
    }
}

} // namespace

void display_init() {
    for (size_t i = 0; i < sizeof(font); i++) font[i] = embedded_char_rom[i];
    for (int row = 0; row < ROWS; row++) {
        for (int col = 0; col < COLS; col++) {
            blinkCell[row][col] = 0;
            prevVram[row][col] = 0xFF; // force first repaint
        }
    }
    for (int y = 0; y < FB_HEIGHT; y++) lineToRow[y] = (uint8_t)(y / CELL_H);
    firstRender = true;
}

// Max character rows re-rendered per call.  A full-screen change (e.g. the
// scroll on RETURN, or a fast LIST) dirties all 24 rows at once; the old per-line
// LUT pipeline could not absorb that burst (framebuffer-write burst on Core 1
// colliding with the DMA feeding the HSTX FIFO -> underflow/storm), so this cap
// spread the work over several frames -- at the cost of visible scroll lag on a
// fast LIST.  The 4 bpp-direct rework made the per-line IRQ trivial (a memcpy),
// so we render ALL dirty rows per frame (cap == ROWS = no effective cap) and rely
// on the storm class being gone.  If a heavy LIST ever reintroduces a storm, that
// is the signal that the *burst-bandwidth* contention still needs scratch-bank
// isolation of the DMA line buffers (the hard RP2350 linker path); soak-tested.
static constexpr int MAX_ROWS_PER_FRAME = ROWS; // render all dirty rows (no cap)

void HOT_FUNC(display_render)(MemoryBus &bus) {
    // Cell content is rendered steadily (no software blink) so an idle screen does
    // ZERO framebuffer writes and can't storm; the ~2.5 Hz blink is applied as an
    // output-only overlay in display_scanline_callback.  display_render only
    // records each rendered row's blink-cell bitmask (blinkRowMask), in sync with
    // the framebuffer content it just wrote.

    // Track the ABC80 cursor cell (0xFDF3 = row, 0xFDF4 = col) for the
    // block-cursor overlay in display_scanline_callback.  Packed atomically
    // (single 16-bit store) so the callback never reads a mismatched row/col.
    cursorRC = (uint16_t)((bus.read(0xFDF3) << 8) | bus.read(0xFDF4));

    int rendered = 0;
    for (int row = 0; row < ROWS; row++) {
        uint16_t base = vramRowAddr(row);
        uint8_t  vramBytes[COLS];
        bool     changed = firstRender;
        for (int col = 0; col < COLS; col++) {
            vramBytes[col] = bus.read(base + col);
            if (vramBytes[col] != prevVram[row][col]) changed = true;
        }
        if (!changed) continue;

        renderRow(vramBytes, row);
        for (int col = 0; col < COLS; col++) prevVram[row][col] = vramBytes[col];

        if (++rendered >= MAX_ROWS_PER_FRAME) break; // cap burst; finish next frame
    }

    firstRender = false;
}

// Set (on=true=solid white) or clear (on=false=black) the 12 px of cell column cc
// directly in the line buffer.  Shared by the cursor and per-char-blink overlays
// (output-only; never touches the framebuffer).  WORD-GRANULAR: because every
// pixel of the cell takes the SAME value, the per-word nibble rotation is
// irrelevant (0x0/0xF read the same in any nibble), so a cell is one full 32-bit
// word + a fixed half-word mask -- ~3 ops instead of 12 per-pixel RMWs.  A cell is
// 12 px (1.5 words) starting at gx0; even columns are word-aligned, odd columns
// start mid-word (offset 4).  Partial-word masks (derived from the rotation):
//   even cc: full word w, then nibbles 1..4 of w+1  -> 0x000FFFF0
//   odd  cc: nibbles 5,6,7,0 of word w, then full word w+1 -> 0xFFF0000F
static void __scratch_y("") overlay_cell(uint32_t *line_buffer, uint32_t cc, bool on) {
    uint32_t gx0 = H_BORDER_PX + cc * CELL_W;
    uint32_t w   = gx0 >> 3;
    if ((gx0 & 7u) == 0) { // even column: full word w + low part of w+1
        if (on) { line_buffer[w] = 0xFFFFFFFFu; line_buffer[w + 1] |= 0x000FFFF0u; }
        else    { line_buffer[w] = 0;           line_buffer[w + 1] &= ~0x000FFFF0u; }
    } else {               // odd column (offset 4): high part of word w + full w+1
        if (on) { line_buffer[w] |= 0xFFF0000Fu; line_buffer[w + 1] = 0xFFFFFFFFu; }
        else    { line_buffer[w] &= ~0xFFF0000Fu; line_buffer[w + 1] = 0;          }
    }
}

// RAM-resident, FPU-free, NO-libcall per-scanline line fill (borders + image copy).
// This MUST stay entirely off flash.  Core 0's DR1: reads come straight from flash
// (.rodata XIP); that traffic evicts Core 1's hot video code from the SHARED XIP
// cache, so any flash-resident code in this per-line path stalls re-fetching ->
// late per-line work -> HSTX FIFO underflow -> "recovery".  The previous `memcpy`
// here was flash-resident (reached via a veneer that long-branched back into XIP),
// which is exactly the DR1:-only recovery coupling we are removing.
//   - __scratch_y: the code itself lives in scratch RAM (out of XIP entirely).
//   - no-tree-vectorize: stops -O2 auto-vectorizing the word copy to FPU vldr/vstmia.
//     The FPU in this DMA IRQ pays lazy-stacking on every entry (the 4240101
//     regression) -- keep it integer.  (Verify: objdump -d must show NO v* here.)
//   - no-tree-loop-distribute-patterns: stops the loops being rewritten into calls
//     to the flash-resident memcpy/memset -- which would silently re-introduce flash.
static void __scratch_y("")
__attribute__((optimize("no-tree-vectorize", "no-tree-loop-distribute-patterns")))
fill_scanline(uint32_t *line_buffer, const uint32_t *src) {
    constexpr uint32_t BORDER_WORDS = H_BORDER_PX / 8; // 10 words = 80 px
    constexpr uint32_t IMAGE_WORDS  = FB_WIDTH / 8;    // 60 words = 480 px
    for (uint32_t i = 0; i < BORDER_WORDS; i++) line_buffer[i] = 0;
    for (uint32_t i = 0; i < IMAGE_WORDS;  i++) line_buffer[BORDER_WORDS + i] = src[i];
    for (uint32_t i = 0; i < BORDER_WORDS; i++) line_buffer[BORDER_WORDS + IMAGE_WORDS + i] = 0;
}

// Runs in DMA-IRQ context with strict timing; placed in scratch RAM so it never
// stalls on XIP flash cache misses (Core 0's Z80 emulator hammers the shared XIP
// cache reading embedded_rom on every instruction fetch).  In SCRATCH_Y (not X)
// because X is full of core1's stack + video_output.c's IRQ code; Y has room and
// is equally non-striped (no DMA contention).
void __scratch_y("") display_scanline_callback(uint32_t v_scanline, uint32_t active_line, uint32_t *line_buffer) {
    (void)v_scanline;

    // 4 bpp: 8 px/word.  Line = [80px black border][480px image][80px border] =
    // 10 + 60 + 10 = 80 words.  The image is a DIRECT copy of the framebuffer row
    // (already in HSTX 4 bpp word order) -- no per-pixel expansion.

    // RAM-resident + FPU-free fill (see fill_scanline above).  framebuffer is
    // alignas(uint32_t), so the uint32_t* view of the row is well-aligned.
    fill_scanline(line_buffer, (const uint32_t *)framebuffer[active_line]);

    // Per-char blink AND the cursor share one global ~3 Hz phase (output-only, free:
    // a single frame-counter read).  blinkOff = the "off" half of the cycle.
    bool blinkOff = (video_frame_count / BLINK_HALF_FRAMES) & 1u;

    // Per-char blink: during the off phase, blank every cell on this row that carries
    // the ABC80 blink attribute (bit 7).  Output-only -- clears the cell's 12 px in the
    // line buffer, never the framebuffer.
    if (blinkOff) {
        uint32_t textRow = lineToRow[active_line];
        for (uint32_t cc = 0; cc < COLS; cc++)
            if (blinkCell[textRow][cc]) overlay_cell(line_buffer, cc, false); // blank blink cell
    }

    // Blinking full-block cursor: output-only overlay at the ABC80 cursor cell, drawn
    // only during the "on" half of the phase (off half shows the cell's normal content
    // -> the cursor blinks).  Drawn last so it sits on top; never touches the
    // framebuffer, so it adds no DMA contention.
    //
    // AUTHENTIC GATING: on a real ABC80 the cursor exists only while the ROM's
    // keyboard key-wait loop runs (READY prompt / INPUT / editor) -- that loop
    // SETs blink-attribute bit 7 on the cursor cell (ROM 0x02FE) and RESets it
    // once a key arrives (0x0329).  During RUN the loop never executes, so no cell
    // carries the cursor bit and the cursor vanishes -- exactly the behaviour we
    // want.  blinkCell[cr][cc] mirrors that VRAM bit 7, so gating the overlay on it
    // reproduces the hardware: cursor shown only when the ROM is awaiting input.
    uint16_t rc = cursorRC;
    uint8_t  cr = (uint8_t)(rc >> 8);
    uint8_t  cc = (uint8_t)(rc & 0xFF);
    if (cr < ROWS && cc < COLS && !blinkOff && blinkCell[cr][cc]) {
        uint32_t top = (uint32_t)cr * CELL_H;
        if (active_line >= top && active_line < top + CELL_H)
            overlay_cell(line_buffer, cc, true); // force cursor cell on
    }
}
