#ifndef DISPLAY_H
#define DISPLAY_H

#include <cstdint>

#include "memory.h"

// Initialize the DVI display pipeline: builds the byte->RGB565 expansion
// table and resets the framebuffer/dirty-tracking state. Call once at boot.
void display_init();

// Re-render the 480x480 1bpp framebuffer from ABC80 VRAM. Only rows whose
// VRAM bytes (or blink state) changed since the last call are redrawn.
// Call periodically (e.g. ~30 Hz) from Core 1.
void display_render(MemoryBus &bus);

// pico_hdmi scanline callback. Fills one 640-pixel RGB565 scanline (320
// uint32_t words) from the framebuffer, with 80px black bands on each side.
void display_scanline_callback(uint32_t v_scanline, uint32_t active_line, uint32_t *line_buffer);

#endif // DISPLAY_H
