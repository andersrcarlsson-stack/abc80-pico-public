#include "memory.h"
#include "embedded_rom.h"
#include "embedded_dos_rom.h"
#include "disk_controller.h"
#include <cstring>
#if __has_include("pico.h")
#include "pico.h"                       // __not_in_flash_func
#endif
#ifndef __not_in_flash_func
#define __not_in_flash_func(f) f        // host builds
#endif

MemoryBus::MemoryBus() {
    // ROM area and unmapped expansion space default to 0xFF
    mem.fill(0xFF);
    // All user RAM (0x8000-0xFFFF) must default to 0x00 at cold start.
    // On real hardware, SRAM powers up with undefined values but the ROM
    // only explicitly initialises specific locations — the rest is expected
    // to be 0 (as on a freshly cleared machine).
    for (uint32_t i = 0x8000; i <= 0xFFFF; i++) mem[i] = 0x00;

    // Simulate the keyboard MCU's power-on INT (byte 0x83) which fires
    // before the first user interaction on real hardware. The ISR at 0x031E
    // sets these three locations; without the INT they stay 0 which causes
    // the keyboard polling loop to behave incorrectly.
    mem[0xFE07] = 0x83;  // keyboard status: initialized
    mem[0xFDF5] = 0x00;  // current key: none (bit7=0 = no key-present strobe)
    mem[0xFDF7] = 0x46;  // debounce counter initial value
    
    // Initialize I/O state
    vramDirty = false; lastVramWriteAddr = 0; lastVramWriteVal = 0;
    writtenFEBB = false; lastFEBBwriteAddr = 0; lastFEBBwriteVal = 0;
    tapeControl  = 0x08;  // port B out: TxD (bit 3) at mark = idle line
    tapeData     = 0xFF;
    soundControl = 0;     // POC clears the latch: bit 0 = 0 = silent
    soundWrites  = 0;
    printerOutput.clear();
    keyQueueHead = keyQueueTail = 0;
    keyPressTicks = 0;
    keyGapTicks   = 0;
    
    // Load embedded ROM into 0x0000-0x3FFF
    std::copy(embedded_rom.begin(), embedded_rom.end(), mem.begin() + ROM_START);

    // Load the ABCDOS option ROM into 0x6000-0x6FFF (floppy DOS). The main ABC80
    // ROM's boot scan reaches this slot's vector table and initialises it.
    std::copy(embedded_dos_rom.begin(), embedded_dos_rom.end(), mem.begin() + DOS_ROM_START);

    // Load the ABC-DOS system disk into DR0: so the DOS can boot from drive 0.
    disk_init_image();
}

uint8_t MemoryBus::read(uint16_t addr) {
    return mem[addr];
}

void MemoryBus::write(uint16_t addr, uint8_t value) {
    if (addr >= ROM_START && addr <= ROM_END) return;
    if (addr >= DOS_ROM_START && addr <= DOS_ROM_END) return; // ABCDOS option ROM is read-only
    // Watch writes to screen descriptor area [0xFEBB..0xFECC]
    if (addr >= 0xFEBB && addr <= 0xFECC && value != 0) {
        writtenFEBB = true;
        lastFEBBwriteAddr = addr;
        lastFEBBwriteVal = value;
    }
    // (Removed 2026-12-18: an old workaround that replaced a 0 written to either byte of
    // HEAP [0xFE20/21] with the matching BOFA byte. The ROM never writes HEAP = 0 -- at
    // 0x0A9B it sets HEAP = end of program + 1 -- so the patch only corrupted legal
    // values like 0x8600 whenever BOFA was moved (e.g. by SOFTSIO reserving memory).)
    mem[addr] = value;
    if (addr >= VRAM_START && addr <= VRAM_END) {
        vramDirty = true;
        lastVramWriteAddr = addr;
        lastVramWriteVal  = value;
    }
}

uint8_t MemoryBus::ioRead(uint8_t port) {
    // ABC-bus disk controller: IN ports 0 (data/aux) and 1 (status).
    if (port <= 0x04) return disk_in(port);

    // PIO: partial address decode — selected when A3:A5 are all 1
    // Register chosen by A0:A1 (0=Port A data, 1=Port A ctrl, 2=Port B data, 3=Port B ctrl)
    if ((port & 0x38) == 0x38) {
        switch (port & 0x03) {
            case 0: { // Port A Data — keyboard matrix columns
                // Report the current physical key state: the head key is "pressed"
                // only during its PRESS pulse (keyPressTicks>0, paced by
                // keyboardTick); otherwise the port reads idle.  This makes a
                // queued key a clean press→release event, so the ~60 Hz keyboard
                // ISR registers it exactly once (no auto-repeat / double).
                // Bit 7 is the ABC80 "key-present" strobe: the ROM's key-wait
                // routine (0x02EA, used by GET and line input) waits while bit 7
                // is clear and accepts a key when it is set. So idle MUST read bit
                // 7 = 0 (0x00); a pressed key sets bit 7 (0x80|ascii). Returning
                // 0x80 when idle makes GET think a key is always ready and never
                // wait (it returns CHR$(0)); line input only survived because the
                // editor discards keycode 0 in a spin loop.
                if (keyPressTicks > 0 && keyQueueHead != keyQueueTail) {
                    __sync_synchronize(); // acquire: see data written by Core 1 before head was updated
                    return 0x80 | (keyQueue[keyQueueTail] & 0x7F);
                }
                return 0x00; // idle: bit7=0 (no key strobe), keycode 0
            }
            case 1: // Port A Control — always ready
                return 0xFF;
            case 2: // Port B Data — bits 0-2 V24 in (RxD, CTS, DCD), bit 7 tape in
                return v24In ? (uint8_t)((tapeData & 0xF8) | (v24In() & 0x07)) : tapeData;
            case 3: // Port B Control
                return 0xFF;
        }
    }

    switch (port) {
        case 0x07: // Video status — return ready (bit 7 = 1 means ready in ABC80)
            return 0xFF;
        case 0x10:
            return tapeControl;
        case 0x11:
            return tapeData;
        default:
            return 0xFF;
    }
}

void MemoryBus::ioWrite(uint8_t port, uint8_t value) {
    // ABC-bus disk controller: OUT 1 = device select; OUT 0/2/4 = command/reset.
    if (port <= 0x04) {
        if (port == 0x01) disk_select(value);
        else              disk_out(port, value);
        return;
    }

    // PIO: same partial address decode as ioRead
    if ((port & 0x38) == 0x38) {
        switch (port & 0x03) {
            case 0: // Port A Data — keyboard row select (the matrix is scanned in hardware: ignore)
                return;
            case 1: // Port A Control
                pioControl(0, value);
                return;
            case 2: // Port B Data — bits 3-4 V24 out (TxD, RTS), 5-6 tape
                tapeControl = value;
                if (v24Out) v24Out(value);
                return;
            case 3: // Port B Control
                pioControl(1, value);
                return;
        }
    }

    switch (port) {
        case 0x06: // Sound: 74LS273 latch -> SN76477 (docs/sound-sn76477.md)
            soundControl = value;
            soundWrites  = soundWrites + 1;
            break;
        case 0x10:
            tapeControl = value;
            break;
        case 0x11:
            tapeData = value;
            break;
        case 0x30: // Debug printer output
            printerOutput.push_back(static_cast<char>(value));
            break;
        default:
            break;
    }
}

// Z80 PIO control word decoding (Zilog PIO manual): after a mode-3 word the next byte
// is the I/O direction mask; after an interrupt control word with bit 4 set, the next
// byte is the interrupt mask. Otherwise: bit 0 = 0 -> interrupt vector; low nibble 0xF
// -> mode word (mode in bits 7-6); 0x7 -> interrupt control (bit 7 = enable); 0x3 ->
// interrupt enable flip-flop only (bit 7).
void MemoryBus::pioControl(int port, uint8_t v) {
    PioPort& p = pio[port];
    p.programmed = true;
    if (p.expect == 1) { p.expect = 0; return; }                 // I/O mask (not modelled)
    if (p.expect == 2) { p.expect = 0; return; }                 // interrupt mask (not modelled)
    if ((v & 0x01) == 0)      p.vector = v;
    else if ((v & 0x0F) == 0x0F) { p.mode = v >> 6; if (p.mode == 3) p.expect = 1; }
    else if ((v & 0x0F) == 0x07) { p.intEnable = v & 0x80; if (v & 0x10) p.expect = 2; }
    else if ((v & 0x0F) == 0x03)   p.intEnable = v & 0x80;
}

bool MemoryBus::loadRomFile(uint16_t baseAddr, const std::string &filename) {
    (void)baseAddr;
    (void)filename;
    // ROM is now embedded; file loading is not supported on Pico
    return true;  // Stub - ROM already loaded in constructor
}

bool MemoryBus::loadRomFiles(const std::vector<std::string> &paths) {
    (void)paths;
    // ROM is now embedded; file loading is not supported on Pico
    return true;  // Stub - ROM already loaded in constructor
}

// RAM-resident: called from the video IRQ (keyboard_vblank_poll) -- see main.cpp.
void __not_in_flash_func(MemoryBus::enqueueKey)(uint8_t ascii) {
    int next = (keyQueueHead + 1) % KEY_QUEUE_SIZE;
    if (next != keyQueueTail) {
        keyQueue[keyQueueHead] = ascii;
        __sync_synchronize(); // release: data must be visible before head is updated (Core 1 → Core 0)
        keyQueueHead = next;
    }
}

// Advance the keyboard press/release pulse one interrupt tick.  Called from the
// Core-0 loop at the ~60 Hz keyboard-interrupt cadence (consumer side of the
// SPSC queue, same core as ioRead).  Sequence per queued key: PRESS for
// KEY_PRESS_TICKS (port reads the key) -> advance queue -> GAP for
// KEY_GAP_TICKS (port reads idle) -> begin the next key.
void MemoryBus::keyboardTick() {
    if (keyPressTicks > 0) {
        if (--keyPressTicks == 0) {
            // press finished: consume this key, then enforce a release gap
            keyQueueTail = (keyQueueTail + 1) % KEY_QUEUE_SIZE;
            keyGapTicks  = KEY_GAP_TICKS;
        }
    } else if (keyGapTicks > 0) {
        --keyGapTicks;
    } else if (keyQueueHead != keyQueueTail) {
        keyPressTicks = KEY_PRESS_TICKS; // start pressing the next queued key
    }
}

void MemoryBus::setTapeControl(uint8_t value) {
    tapeControl = value;
}

void MemoryBus::setTapeData(uint8_t data) {
    tapeData = data;
}

const std::string &MemoryBus::getPrinterOutput() const {
    return printerOutput;
}

void MemoryBus::clearPrinterOutput() {
    printerOutput.clear();
}

const std::array<uint8_t, 1024> &MemoryBus::getVideoRam() const {
    return reinterpret_cast<const std::array<uint8_t, 1024>&>(mem[VRAM_START]);
}

std::array<uint8_t, 1024> &MemoryBus::getVideoRamMutable() {
    return reinterpret_cast<std::array<uint8_t, 1024>&>(mem[VRAM_START]);
}
