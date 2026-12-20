#ifndef Z80_H
#define Z80_H

#include <cstdint>
#include "memory.h"
#include "hot_code.h"

class Z80Cpu {
public:
    Z80Cpu();
    
    // Initialization
    void attachBus(MemoryBus &bus);
    void reset();

    // Execution
    uint8_t step();  // Execute one instruction, return cycle count

    // Interrupt control (called by the host/bus)
    // The device that asserts the maskable INT also drives the data bus during
    // the IM2 acknowledge cycle with its interrupt vector.  On the ABC80 the PIO
    // supplies 0x34 (keyboard); default 0xFF mimics an open bus / no device.
    void raiseInt(uint8_t vector = 0xFF) { intVector = vector; intPending = true; }
    void raiseNMI()  { nmiPending  = true; }

    // Register access (for debugging/testing)
    uint16_t getPC() const { return PC; }
    uint16_t getSP() const { return SP; }
    uint16_t getIX() const { return IX; }
    uint16_t getIY() const { return IY; }
    uint16_t getHL_pub() const { return (static_cast<uint16_t>(H)<<8)|L; }
    uint16_t getDE_pub() const { return (static_cast<uint16_t>(D)<<8)|E; }
    uint16_t getBC_pub() const { return (static_cast<uint16_t>(B)<<8)|C; }
    uint8_t  getA()  const { return A;  }
    uint8_t  getF()  const { return F;  }

    void setPC(uint16_t value) { PC = value; }
    void setSP(uint16_t value) { SP = value; }
    void setA(uint8_t  value)  { A  = value; }

    // Statistics (public for diagnostics)
    uint32_t defaultCaseHits;
    uint8_t  lastUnsupportedOpcode;
    
private:
    // Main register set
    uint8_t A, F;
    uint8_t B, C;
    uint8_t D, E;
    uint8_t H, L;

    // Alternate register set (EXX / EX AF,AF')
    uint8_t A_alt, F_alt;
    uint8_t B_alt, C_alt;
    uint8_t D_alt, E_alt;
    uint8_t H_alt, L_alt;

    // 16-bit registers
    uint16_t PC;
    uint16_t SP;
    uint16_t IX;
    uint16_t IY;

    // Special registers
    uint8_t I;   // Interrupt vector register (used in IM 2)
    uint8_t R;   // Memory refresh counter (tracked but not fully accurate)

    // Interrupt state
    bool IFF1;       // Interrupt flip-flop 1 (maskable interrupt enable)
    bool IFF2;       // Interrupt flip-flop 2 (saved during NMI)
    uint8_t IM;      // Interrupt mode: 0, 1, or 2
    bool intPending; // Maskable INT line asserted
    uint8_t intVector = 0xFF; // vector the device drives during IM2 acknowledge
    bool nmiPending; // Non-maskable NMI line asserted

    // Pointer to attached memory bus
    MemoryBus *bus;
    
    // Flag bits
    static constexpr uint8_t FLAG_C = 0x01;  // Carry
    static constexpr uint8_t FLAG_N = 0x02;  // Add/Subtract (for BCD)
    static constexpr uint8_t FLAG_PV = 0x04; // Parity/Overflow
    static constexpr uint8_t FLAG_H = 0x10;  // Half-Carry
    static constexpr uint8_t FLAG_Z = 0x40;  // Zero
    static constexpr uint8_t FLAG_S = 0x80;  // Sign
    
    // Helper functions for 16-bit register pairs
    uint16_t getBC() const { return (static_cast<uint16_t>(B) << 8) | C; }
    uint16_t getDE() const { return (static_cast<uint16_t>(D) << 8) | E; }
    uint16_t getHL() const { return (static_cast<uint16_t>(H) << 8) | L; }
    uint16_t getAF() const { return (static_cast<uint16_t>(A) << 8) | F; }
    
    void setBC(uint16_t val) { B = (val >> 8); C = (val & 0xFF); }
    void setDE(uint16_t val) { D = (val >> 8); E = (val & 0xFF); }
    void setHL(uint16_t val) { H = (val >> 8); L = (val & 0xFF); }
    void setAF(uint16_t val) { A = (val >> 8); F = (val & 0xFF); }
    
    // Instruction helpers
    uint8_t fetch() { return bus->read(PC++); }
    void push(uint16_t val);
    uint16_t pop();

    uint8_t getRegValue(uint8_t code) const;
    void setRegValue(uint8_t code, uint8_t value);

    // Flag helpers — keep all arithmetic flag logic in one place
    static uint8_t parity8(uint8_t v) {
        v ^= v >> 4; v ^= v >> 2; v ^= v >> 1; return (~v) & 1;
    }
    // Add/ADC: isSub=false; Sub/SBC: isSub=true; carry=0 for non-carry forms.
    // f35 = byte whose bits 3&5 go into F (usually result; for CP it's the operand).
    void HOT_FUNC(setArithFlags)(uint8_t oldA, uint8_t operand, uint8_t carry,
                       uint16_t result, bool isSub, uint8_t f35 = 0xFF) {
        uint8_t r = static_cast<uint8_t>(result);
        if (f35 == 0xFF) f35 = r;  // default: use result
        F = isSub ? FLAG_N : 0;
        if (r == 0)        F |= FLAG_Z;
        if (r & 0x80)      F |= FLAG_S;
        if (result > 0xFF) F |= FLAG_C;
        F |= (f35 & 0x28);  // undocumented bits 3 and 5
        if (!isSub) {
            if (((oldA & 0x0F) + (operand & 0x0F) + carry) > 0x0F) F |= FLAG_H;
            if ((~(oldA ^ operand) & (oldA ^ r)) & 0x80)            F |= FLAG_PV;
        } else {
            if ((int)(oldA & 0x0F) - (int)(operand & 0x0F) - (int)carry < 0) F |= FLAG_H;
            if (((oldA ^ operand) & (oldA ^ r)) & 0x80)                       F |= FLAG_PV;
        }
    }
    void HOT_FUNC(setIncFlags)(uint8_t old, uint8_t r) {
        uint8_t c = F & FLAG_C;
        F = 0;
        if (r == 0)                  F |= FLAG_Z;
        if (r & 0x80)                F |= FLAG_S;
        if ((old & 0x0F) == 0x0F)   F |= FLAG_H;
        if (old == 0x7F)             F |= FLAG_PV;
        F |= (r & 0x28);  // undocumented bits 3 and 5
        F |= c;  // N=0, C preserved
    }
    void HOT_FUNC(setDecFlags)(uint8_t old, uint8_t r) {
        uint8_t c = F & FLAG_C;
        F = FLAG_N;
        if (r == 0)                  F |= FLAG_Z;
        if (r & 0x80)                F |= FLAG_S;
        if ((old & 0x0F) == 0x00)   F |= FLAG_H;
        if (old == 0x80)             F |= FLAG_PV;
        F |= (r & 0x28);  // undocumented bits 3 and 5
        F |= c;  // N=1, C preserved
    }
    // CB rotate/shift: C = carry out, result = new value
    void HOT_FUNC(setRotateFlags)(uint8_t result, uint8_t carry) {
        F = carry ? FLAG_C : 0;
        if (result == 0)     F |= FLAG_Z;
        if (result & 0x80)   F |= FLAG_S;
        if (parity8(result)) F |= FLAG_PV;
        F |= (result & 0x28);  // undocumented bits 3 and 5; H=0, N=0 implicitly
    }
    void HOT_FUNC(setLogicFlags)(bool hFlag) {  // AND: hFlag=true; OR/XOR: hFlag=false
        F = hFlag ? FLAG_H : 0;
        if (A == 0)      F |= FLAG_Z;
        if (A & 0x80)    F |= FLAG_S;
        if (parity8(A))  F |= FLAG_PV;
        F |= (A & 0x28);  // undocumented bits 3 and 5 from result (= A)
    }

    // 16-bit ADC/SBC HL helper — sets all flags including PV and F3/F5
    void HOT_FUNC(set16ArithFlags)(uint16_t a, uint16_t b, uint8_t carry, bool isSub) {
        uint32_t result = isSub ? ((uint32_t)a - b - carry) : ((uint32_t)a + b + carry);
        uint16_t r16 = static_cast<uint16_t>(result);
        setHL(r16);
        F = isSub ? FLAG_N : 0;
        if (result > 0xFFFF) F |= FLAG_C;
        if (isSub) {
            if (((int)(a & 0x0FFF) - (b & 0x0FFF) - carry) < 0) F |= FLAG_H;
            if (((a ^ b) & (a ^ r16)) & 0x8000) F |= FLAG_PV;
        } else {
            if (((a & 0x0FFF) + (b & 0x0FFF) + carry) > 0x0FFF) F |= FLAG_H;
            if ((~(a ^ b) & (a ^ r16)) & 0x8000) F |= FLAG_PV;
        }
        if (r16 == 0) F |= FLAG_Z;
        if (r16 & 0x8000) F |= FLAG_S;
        F |= ((r16 >> 8) & 0x28);  // F3/F5 from high byte of result
    }

    // Core instruction execution
    uint8_t executeInstruction(uint8_t opcode);
};

#endif // Z80_H
