#ifndef MEMORY_H
#define MEMORY_H

#include <cstdint>
#include <array>
#include <string>
#include <vector>

class MemoryBus {
public:
    MemoryBus();
    
    // Memory access (virtual so test harnesses can subclass)
    virtual uint8_t read(uint16_t addr);
    virtual void write(uint16_t addr, uint8_t value);
    
    // I/O port access
    uint8_t ioRead(uint8_t port);
    void ioWrite(uint8_t port, uint8_t value);

    // USB / external I/O state
    void enqueueKey(uint8_t ascii);   // queue one ASCII keypress for injection
    void keyboardTick();              // advance key press/release pulse (call ~per interrupt tick)
    void setTapeControl(uint8_t value);
    void setTapeData(uint8_t data);
    const std::string &getPrinterOutput() const;
    void clearPrinterOutput();
    
    // ROM loading
    bool loadRomFile(uint16_t baseAddr, const std::string &filename);
    bool loadRomFiles(const std::vector<std::string> &paths);
    
    // Video RAM access
    const std::array<uint8_t, 1024> &getVideoRam() const;
    std::array<uint8_t, 1024> &getVideoRamMutable();
    
    // Diagnostics

    // Sound (SN76477) — OUT 6 latches the control word, like the real 74LS273.
    // Written by Core 0, read by the synth; one byte, so no locking needed.
    uint8_t  getSoundControl() const { return soundControl; }
    uint32_t getSoundWriteCount() const { return soundWrites; }

    // --- Z80 PIO (ports 0x38-0x3B): control-word model + V24 pins ---------------
    // Port A = keyboard. The ROM sets it to mode 3 (bit control) with an interrupt on
    // bit 7 (the key strobe). V24 software such as SOFTSIO switches it to mode 1 with
    // interrupts on: on a real ABC80 the port A strobe (ASTB) is a video-line clock, so
    // that gives a steady 7.8 kHz interrupt used as the serial bit clock (see main.cpp).
    bool    pioAProgrammed() const { return pio[0].programmed; }
    bool    pioAStrobeInts() const { return pio[0].intEnable && pio[0].mode != 3; }
    bool    pioAKeyInts()    const { return !pio[0].programmed || (pio[0].intEnable && pio[0].mode == 3); }
    uint8_t pioAVector()     const { return pio[0].programmed ? pio[0].vector : 0x34; }
    // Port B bits 0-4 are the V24 port: 0 RxD, 1 CTS, 2 DCD (in), 3 TxD, 4 RTS (out).
    // Hooks to the real pins (set by main.cpp); left null in the host harness.
    uint8_t (*v24In)()        = nullptr;   // returns bits 0-2
    void    (*v24Out)(uint8_t) = nullptr;  // gets the whole port B byte (uses bits 3-4)

    // VRAM write tracking — set on every VRAM write, cleared by caller
    bool     vramDirty;
    uint16_t lastVramWriteAddr;
    uint8_t  lastVramWriteVal;

    // Screen descriptor write tracking [0xFEBB..0xFECC]
    bool     writtenFEBB;
    uint16_t lastFEBBwriteAddr;
    uint8_t  lastFEBBwriteVal;

    
private:
    // 64 KB memory space
    std::array<uint8_t, 0x10000> mem;
    
    // Memory map constants
    static constexpr uint16_t ROM_START = 0x0000;
    static constexpr uint16_t ROM_END = 0x3FFF;
    static constexpr uint16_t ROM_SIZE = 0x4000;  // 16 KB

    // ABCDOS option ROM (floppy DOS) — mapped at the ABC80 option-ROM slot 0x6000
    static constexpr uint16_t DOS_ROM_START = 0x6000;
    static constexpr uint16_t DOS_ROM_END   = 0x6FFF;  // 4 KB
    
    static constexpr uint16_t VRAM_START = 0x7C00;
    static constexpr uint16_t VRAM_END = 0x7FFF;
    static constexpr uint16_t VRAM_SIZE = 0x0400;  // 1 KB
    
    static constexpr uint16_t RAM_START = 0xC000;
    static constexpr uint16_t RAM_END = 0xFFFF;

    uint8_t tapeControl;
    uint8_t tapeData;
    struct PioPort {
        uint8_t mode = 1;          // Z80 PIO reset state: mode 1, interrupts off
        uint8_t vector = 0;
        uint8_t expect = 0;        // 1 = next byte is the I/O mask, 2 = the interrupt mask
        bool    intEnable = false;
        bool    programmed = false;
    } pio[2];                      // [0] = port A, [1] = port B
    void pioControl(int port, uint8_t v);
    volatile uint8_t  soundControl;
    volatile uint32_t soundWrites;
    std::string printerOutput;

    // Keyboard injection queue (ring buffer).
    // Now that the ABC80 keyboard interrupt fires (~60 Hz), each queued key is
    // presented to port A as a brief PRESS pulse (a few interrupt ticks) followed
    // by a RELEASE gap, paced by keyboardTick() — NOT held for thousands of port
    // reads.  A long hold would span many interrupt ticks and trip the ABC80's
    // hardware auto-repeat (debounce counter 0xFDF7=0x46), giving double/repeat
    // keys.  Short pulse => exactly one keypress per queued key.
    static constexpr int     KEY_QUEUE_SIZE  = 64;
    static constexpr uint32_t KEY_PRESS_TICKS = 1; // interrupt ticks a key reads as "pressed"
    static constexpr uint32_t KEY_GAP_TICKS   = 1; // released ticks before the next key
    uint8_t  keyQueue[KEY_QUEUE_SIZE];
    int      keyQueueHead, keyQueueTail;
    uint32_t keyPressTicks; // >0 while current key is "pressed"
    uint32_t keyGapTicks;   // >0 during release gap after a key
};

#endif // MEMORY_H
