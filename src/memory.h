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
    void setKeyboardRow(uint8_t row);
    void setKeyboardData(uint8_t data);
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
    uint32_t getPort38ReadCount() const { return port38ReadCount; }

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

    uint8_t keyboardRow;
    uint8_t keyboardData;
    uint8_t tapeControl;
    uint8_t tapeData;
    std::string printerOutput;
    uint32_t port38ReadCount;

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
