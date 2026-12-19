#include "z80.h"

Z80Cpu::Z80Cpu()
    : defaultCaseHits(0), lastUnsupportedOpcode(0),
      A(0), F(0), B(0), C(0), D(0), E(0), H(0), L(0),
      A_alt(0), F_alt(0), B_alt(0), C_alt(0), D_alt(0), E_alt(0), H_alt(0), L_alt(0),
      PC(0), SP(0), IX(0), IY(0),
      I(0), R(0),
      IFF1(false), IFF2(false), IM(0),
      intPending(false), nmiPending(false),
      bus(nullptr) {
}

void Z80Cpu::attachBus(MemoryBus &b) {
    bus = &b;
}

void Z80Cpu::reset() {
    A = F = 0;
    B = C = D = E = H = L = 0;
    A_alt = F_alt = B_alt = C_alt = D_alt = E_alt = H_alt = L_alt = 0;
    IX = IY = 0;
    PC = 0x0000;
    SP = 0x0000;  // Z80 reset leaves SP undefined; ROM will set it
    I = R = 0;
    IFF1 = IFF2 = false;
    IM = 0;
    intPending = nmiPending = false;
}

void Z80Cpu::push(uint16_t val) {
    SP -= 2;
    bus->write(SP, val & 0xFF);
    bus->write(SP + 1, (val >> 8) & 0xFF);
}

uint16_t Z80Cpu::pop() {
    uint16_t val = bus->read(SP) | (static_cast<uint16_t>(bus->read(SP + 1)) << 8);
    SP += 2;
    return val;
}

uint8_t Z80Cpu::getRegValue(uint8_t code) const {
    switch (code) {
        case 0: return B;
        case 1: return C;
        case 2: return D;
        case 3: return E;
        case 4: return H;
        case 5: return L;
        case 6: return bus->read(getHL());
        case 7: return A;
        default: return 0;
    }
}

void Z80Cpu::setRegValue(uint8_t code, uint8_t value) {
    switch (code) {
        case 0: B = value; break;
        case 1: C = value; break;
        case 2: D = value; break;
        case 3: E = value; break;
        case 4: H = value; break;
        case 5: L = value; break;
        case 6: bus->write(getHL(), value); break;
        case 7: A = value; break;
        default: break;
    }
}

uint8_t Z80Cpu::step() {
    if (!bus) return 0;

    // NMI takes priority; not maskable
    if (nmiPending) {
        nmiPending = false;
        IFF2 = IFF1;
        IFF1 = false;
        push(PC);
        PC = 0x0066;
        return 11;
    }

    // Maskable INT, only when enabled
    if (IFF1 && intPending) {
        intPending = false;
        IFF1 = IFF2 = false;
        push(PC);
        switch (IM) {
            case 1:  // RST 38H
            default:
                PC = 0x0038;
                return 13;
            case 2: {  // Vector from I register + data bus (device-supplied)
                uint16_t vecAddr = (static_cast<uint16_t>(I) << 8) | intVector;
                PC = bus->read(vecAddr) | (static_cast<uint16_t>(bus->read(vecAddr + 1)) << 8);
                return 19;
            }
        }
    }

    R = (R + 1) & 0x7F;  // Refresh counter (low 7 bits)
    uint8_t opcode = fetch();
    return executeInstruction(opcode);
}

uint8_t Z80Cpu::executeInstruction(uint8_t opcode) {
    uint8_t cycles = 0;
    uint16_t addr;
    uint8_t val;
    
    // Handle IX/IY prefixes first
    if (opcode == 0xDD || opcode == 0xFD) {
        uint16_t &index = (opcode == 0xDD) ? IX : IY;
        uint8_t nextOpcode = fetch();

        // Skip repeated IX/IY prefixes (e.g., DD DD or FD FD)
        while (nextOpcode == 0xDD || nextOpcode == 0xFD) {
            nextOpcode = fetch();
        }
        int8_t displacement;

        switch (nextOpcode) {
            // LD IX/IY, nn
            case 0x21: {
                index = fetch();
                index |= (static_cast<uint16_t>(fetch()) << 8);
                cycles = 14;
                return cycles;
            }

            // LD (nn), IX/IY
            case 0x22: {
                addr = fetch();
                addr |= (static_cast<uint16_t>(fetch()) << 8);
                bus->write(addr, index & 0xFF);
                bus->write(addr + 1, (index >> 8) & 0xFF);
                cycles = 20;
                return cycles;
            }

            // LD IX/IY, (nn)
            case 0x2A: {
                addr = fetch();
                addr |= (static_cast<uint16_t>(fetch()) << 8);
                index = bus->read(addr) | (static_cast<uint16_t>(bus->read(addr + 1)) << 8);
                cycles = 20;
                return cycles;
            }

            // INC IX/IY
            case 0x23: {
                index++;
                cycles = 10;
                return cycles;
            }

            // DEC IX/IY
            case 0x2B: {
                index--;
                cycles = 10;
                return cycles;
            }

            // ADD IX/IY, rr / SP — F3/F5 from high byte of result
            case 0x09: case 0x19: case 0x29: case 0x39: {
                uint16_t addend;
                if (nextOpcode == 0x09) addend = getBC();
                else if (nextOpcode == 0x19) addend = getDE();
                else if (nextOpcode == 0x29) addend = index;
                else addend = SP;

                uint16_t oldIndex = index;
                uint32_t result = static_cast<uint32_t>(oldIndex) + addend;
                index = static_cast<uint16_t>(result);

                F &= ~(FLAG_N | FLAG_H | FLAG_C | 0x28);
                if (((oldIndex & 0x0FFF) + (addend & 0x0FFF)) & 0x1000) F |= FLAG_H;
                if (result > 0xFFFF) F |= FLAG_C;
                F |= ((index >> 8) & 0x28);  // F3/F5 from high byte
                cycles = 15;
                return cycles;
            }

            // LD (IX+d), n / LD (IY+d), n
            case 0x36: {
                displacement = static_cast<int8_t>(fetch());
                addr = index + displacement;
                bus->write(addr, fetch());
                cycles = 19;
                return cycles;
            }

            // INC (IX+d) / INC (IY+d)
            case 0x34: {
                displacement = static_cast<int8_t>(fetch());
                addr = index + (uint16_t)displacement;
                val = bus->read(addr);
                uint8_t result = val + 1;
                bus->write(addr, result);
                setIncFlags(val, result);
                cycles = 23;
                return cycles;
            }

            // DEC (IX+d) / DEC (IY+d)
            case 0x35: {
                displacement = static_cast<int8_t>(fetch());
                addr = index + (uint16_t)displacement;
                val = bus->read(addr);
                uint8_t result = val - 1;
                bus->write(addr, result);
                setDecFlags(val, result);
                cycles = 23;
                return cycles;
            }

            // LD A, (IX+d) / LD A, (IY+d)
            case 0x7E: {
                displacement = static_cast<int8_t>(fetch());
                addr = index + displacement;
                A = bus->read(addr);
                cycles = 19;
                return cycles;
            }

            // LD r, (IX+d) / LD r, (IY+d)
            case 0x46:
            case 0x4E:
            case 0x56:
            case 0x5E:
            case 0x66:
            case 0x6E: {
                displacement = static_cast<int8_t>(fetch());
                addr = index + displacement;
                uint8_t src = (nextOpcode >> 3) & 0x07;
                setRegValue(src, bus->read(addr));
                cycles = 19;
                return cycles;
            }

            // LD (IX+d), r / LD (IY+d), r
            case 0x70: case 0x71: case 0x72: case 0x73:
            case 0x74: case 0x75: case 0x77: {
                displacement = static_cast<int8_t>(fetch());
                addr = index + displacement;
                uint8_t src = nextOpcode & 0x07;
                bus->write(addr, getRegValue(src));
                cycles = 19;
                return cycles;
            }

            // PUSH IX/IY
            case 0xE5: {
                push(index);
                cycles = 15;
                return cycles;
            }

            // POP IX/IY
            case 0xE1: {
                index = pop();
                cycles = 14;
                return cycles;
            }

            // EX (SP), IX/IY
            case 0xE3: {
                uint16_t temp = bus->read(SP) | (static_cast<uint16_t>(bus->read(SP + 1)) << 8);
                bus->write(SP, index & 0xFF);
                bus->write(SP + 1, (index >> 8) & 0xFF);
                index = temp;
                cycles = 23;
                return cycles;
            }

            // CB-prefixed indexed operations: DD CB d opcode / FD CB d opcode
            case 0xCB: {
                displacement = static_cast<int8_t>(fetch());
                uint8_t op = fetch();
                addr = index + displacement;
                uint8_t memVal = bus->read(addr);
                uint8_t operation = (op >> 3) & 0x07;
                uint8_t result = memVal;

                if ((op & 0xC0) == 0x00) {
                    uint8_t c;
                    switch (operation) {
                        case 0x00: c=(memVal>>7)&1; result=(memVal<<1)|c;                              break; // RLC
                        case 0x01: c=memVal&1;      result=(memVal>>1)|(c<<7);                         break; // RRC
                        case 0x02: c=(memVal>>7)&1; result=(memVal<<1)|((F&FLAG_C)?1:0);               break; // RL
                        case 0x03: c=memVal&1;      result=(memVal>>1)|((F&FLAG_C)?0x80:0);            break; // RR
                        case 0x04: c=(memVal>>7)&1; result=memVal<<1;                                  break; // SLA
                        case 0x05: c=memVal&1;      result=(memVal>>1)|(memVal&0x80);                  break; // SRA
                        case 0x06: c=(memVal>>7)&1; result=(memVal<<1)|0x01;                           break; // SLL
                        default:   c=memVal&1;      result=memVal>>1;                                  break; // SRL
                    }
                    setRotateFlags(result, c);
                    bus->write(addr, result);
                    cycles = 23;
                    return cycles;
                }

                if ((op & 0xC0) == 0x40) {
                    uint8_t bit = (op >> 3) & 0x07;
                    bool bitSet = (memVal & (1 << bit)) != 0;
                    F &= ~(FLAG_N | FLAG_Z | FLAG_S);
                    F |= FLAG_H;  // H always set by BIT
                    if (!bitSet) { F |= FLAG_Z; F |= FLAG_PV; } else F &= ~FLAG_PV;
                    if ((bit == 7) && bitSet) F |= FLAG_S;
                    cycles = 20;
                    return cycles;
                }

                if ((op & 0xC0) == 0x80) {
                    uint8_t bit = (op >> 3) & 0x07;
                    result = memVal & ~(1 << bit);
                    bus->write(addr, result);
                    cycles = 23;
                    return cycles;
                }

                if ((op & 0xC0) == 0xC0) {
                    uint8_t bit = (op >> 3) & 0x07;
                    result = memVal | (1 << bit);
                    bus->write(addr, result);
                    cycles = 23;
                    return cycles;
                }

                defaultCaseHits++;
                lastUnsupportedOpcode = op; // report the CB sub-opcode
                cycles = 4;
                return cycles;
            }

            // JP (IX/IY)
            case 0xE9: {
                PC = index;
                cycles = 8;
                return cycles;
            }

            // LD SP,IX / LD SP,IY
            case 0xF9: {
                SP = index;
                cycles = 10;
                return cycles;
            }

            // Undocumented IXH/IXL (or IYH/IYL) operations
            // IXH = (index >> 8), IXL = (index & 0xFF)
            case 0x26: // LD IXH,n
                index = (static_cast<uint16_t>(fetch()) << 8) | (index & 0xFF);
                cycles = 11; return cycles;
            case 0x2E: // LD IXL,n
                index = (index & 0xFF00) | fetch();
                cycles = 11; return cycles;
            case 0x24: { // INC IXH
                uint8_t h = index >> 8; setIncFlags(h, h+1);
                index = (static_cast<uint16_t>((h+1) & 0xFF) << 8) | (index & 0xFF);
                cycles = 8; return cycles; }
            case 0x25: { // DEC IXH
                uint8_t h = index >> 8; setDecFlags(h, h-1);
                index = (static_cast<uint16_t>((h-1) & 0xFF) << 8) | (index & 0xFF);
                cycles = 8; return cycles; }
            case 0x2C: { // INC IXL
                uint8_t l = index & 0xFF; setIncFlags(l, l+1);
                index = (index & 0xFF00) | ((l+1) & 0xFF);
                cycles = 8; return cycles; }
            case 0x2D: { // DEC IXL
                uint8_t l = index & 0xFF; setDecFlags(l, l-1);
                index = (index & 0xFF00) | ((l-1) & 0xFF);
                cycles = 8; return cycles; }
            // LD r,IXH
            case 0x44: B = index >> 8; cycles = 8; return cycles;
            case 0x4C: C = index >> 8; cycles = 8; return cycles;
            case 0x54: D = index >> 8; cycles = 8; return cycles;
            case 0x5C: E = index >> 8; cycles = 8; return cycles;
            case 0x7C: A = index >> 8; cycles = 8; return cycles;
            // LD r,IXL
            case 0x45: B = index & 0xFF; cycles = 8; return cycles;
            case 0x4D: C = index & 0xFF; cycles = 8; return cycles;
            case 0x55: D = index & 0xFF; cycles = 8; return cycles;
            case 0x5D: E = index & 0xFF; cycles = 8; return cycles;
            case 0x7D: A = index & 0xFF; cycles = 8; return cycles;
            // LD IXH,r
            case 0x60: index=(static_cast<uint16_t>(B)<<8)|(index&0xFF); cycles=8; return cycles;
            case 0x61: index=(static_cast<uint16_t>(C)<<8)|(index&0xFF); cycles=8; return cycles;
            case 0x62: index=(static_cast<uint16_t>(D)<<8)|(index&0xFF); cycles=8; return cycles;
            case 0x63: index=(static_cast<uint16_t>(E)<<8)|(index&0xFF); cycles=8; return cycles;
            case 0x64: cycles=8; return cycles; // LD IXH,IXH (no-op)
            case 0x65: index=((index&0xFF)<<8)|(index&0xFF); cycles=8; return cycles; // LD IXH,IXL
            case 0x67: index=(static_cast<uint16_t>(A)<<8)|(index&0xFF); cycles=8; return cycles;
            // LD IXL,r
            case 0x68: index=(index&0xFF00)|B; cycles=8; return cycles;
            case 0x69: index=(index&0xFF00)|C; cycles=8; return cycles;
            case 0x6A: index=(index&0xFF00)|D; cycles=8; return cycles;
            case 0x6B: index=(index&0xFF00)|E; cycles=8; return cycles;
            case 0x6C: index=(index&0xFF00)|(index>>8); cycles=8; return cycles; // LD IXL,IXH
            case 0x6D: cycles=8; return cycles; // LD IXL,IXL (no-op)
            case 0x6F: index=(index&0xFF00)|A; cycles=8; return cycles;
            // ALU A,IXH
            case 0x84: val=index>>8; setArithFlags(A,val,0,(uint16_t)A+val,false); A+=val; cycles=8; return cycles;
            case 0x8C: { uint8_t c=(F&FLAG_C)?1:0; val=index>>8; setArithFlags(A,val,c,(uint16_t)A+val+c,false); A=A+val+c; cycles=8; return cycles; }
            case 0x94: val=index>>8; setArithFlags(A,val,0,(uint16_t)A-val,true); A-=val; cycles=8; return cycles;
            case 0x9C: { uint8_t c=(F&FLAG_C)?1:0; val=index>>8; setArithFlags(A,val,c,(uint16_t)A-val-c,true); A=A-val-c; cycles=8; return cycles; }
            case 0xA4: A&=(index>>8); setLogicFlags(true); cycles=8; return cycles;
            case 0xAC: A^=(index>>8); setLogicFlags(false); cycles=8; return cycles;
            case 0xB4: A|=(index>>8); setLogicFlags(false); cycles=8; return cycles;
            case 0xBC: val=index>>8; setArithFlags(A,val,0,(uint16_t)A-val,true,val); cycles=8; return cycles;
            // ALU A,IXL
            case 0x85: val=index&0xFF; setArithFlags(A,val,0,(uint16_t)A+val,false); A+=val; cycles=8; return cycles;
            case 0x8D: { uint8_t c=(F&FLAG_C)?1:0; val=index&0xFF; setArithFlags(A,val,c,(uint16_t)A+val+c,false); A=A+val+c; cycles=8; return cycles; }
            case 0x95: val=index&0xFF; setArithFlags(A,val,0,(uint16_t)A-val,true); A-=val; cycles=8; return cycles;
            case 0x9D: { uint8_t c=(F&FLAG_C)?1:0; val=index&0xFF; setArithFlags(A,val,c,(uint16_t)A-val-c,true); A=A-val-c; cycles=8; return cycles; }
            case 0xA5: A&=(index&0xFF); setLogicFlags(true); cycles=8; return cycles;
            case 0xAD: A^=(index&0xFF); setLogicFlags(false); cycles=8; return cycles;
            case 0xB5: A|=(index&0xFF); setLogicFlags(false); cycles=8; return cycles;
            case 0xBD: val=index&0xFF; setArithFlags(A,val,0,(uint16_t)A-val,true,val); cycles=8; return cycles;

            // HALT under IX/IY prefix is still HALT
            case 0x76: {
                cycles = 4;
                PC--; // stay on HALT
                return cycles;
            }

            // Arithmetic/logic with (IX/IY+d)
            case 0x86: { // ADD A,(IX/IY+d)
                displacement = static_cast<int8_t>(fetch());
                val = bus->read(index + displacement);
                setArithFlags(A, val, 0, (uint16_t)A + val, false);
                A += val; cycles = 19; return cycles;
            }
            case 0x8E: { // ADC A,(IX/IY+d)
                displacement = static_cast<int8_t>(fetch());
                val = bus->read(index + displacement);
                { uint8_t c = (F & FLAG_C) ? 1 : 0;
                  setArithFlags(A, val, c, (uint16_t)A + val + c, false);
                  A = A + val + c; }
                cycles = 19; return cycles;
            }
            case 0x96: { // SUB (IX/IY+d)
                displacement = static_cast<int8_t>(fetch());
                val = bus->read(index + displacement);
                setArithFlags(A, val, 0, (uint16_t)A - val, true);
                A -= val; cycles = 19; return cycles;
            }
            case 0x9E: { // SBC A,(IX/IY+d)
                displacement = static_cast<int8_t>(fetch());
                val = bus->read(index + displacement);
                { uint8_t c = (F & FLAG_C) ? 1 : 0;
                  setArithFlags(A, val, c, (uint16_t)A - val - c, true);
                  A = A - val - c; }
                cycles = 19; return cycles;
            }
            case 0xA6: { // AND (IX/IY+d)
                displacement = static_cast<int8_t>(fetch());
                A &= bus->read(index + displacement);
                setLogicFlags(true); cycles = 19; return cycles;
            }
            case 0xAE: { // XOR (IX/IY+d)
                displacement = static_cast<int8_t>(fetch());
                A ^= bus->read(index + displacement);
                setLogicFlags(false); cycles = 19; return cycles;
            }
            case 0xB6: { // OR (IX/IY+d)
                displacement = static_cast<int8_t>(fetch());
                A |= bus->read(index + displacement);
                setLogicFlags(false); cycles = 19; return cycles;
            }
            case 0xBE: { // CP (IX/IY+d) — F3/F5 from operand, not result
                displacement = static_cast<int8_t>(fetch());
                val = bus->read(index + displacement);
                setArithFlags(A, val, 0, (uint16_t)A - val, true, val);
                cycles = 19; return cycles;
            }

            default:
                // DD/FD prefix ignored for non-IX/IY opcodes — execute base opcode
                return executeInstruction(nextOpcode);
        }
    }

    switch (opcode) {
        // NOP
        case 0x00:
            cycles = 4;
            break;
        
        // RLCA — clears H and N, sets C from bit 7, F3/F5 from result
        case 0x07: {
            uint8_t c = A >> 7;
            A = (A << 1) | c;
            F = (F & (FLAG_S | FLAG_Z | FLAG_PV)) | (c ? FLAG_C : 0) | (A & 0x28);
            cycles = 4;
            break;
        }

        // RRCA — clears H and N, sets C from bit 0, F3/F5 from result
        case 0x0F: {
            uint8_t c = A & 0x01;
            A = (A >> 1) | (c << 7);
            F = (F & (FLAG_S | FLAG_Z | FLAG_PV)) | (c ? FLAG_C : 0) | (A & 0x28);
            cycles = 4;
            break;
        }

        // DAA (Decimal Adjust A) — single-correction from original A (YAZE/z80.js style)
        case 0x27: {
            uint8_t origA = A;
            bool N = (F & FLAG_N) != 0;
            bool C = (F & FLAG_C) != 0;
            bool H = (F & FLAG_H) != 0;

            // From z80emu (anotherlin): single-step using original A for both checks
            uint8_t d = 0;
            bool newC = false;
            if (A > 0x99 || C) { d = 0x60; newC = true; }
            if ((A & 0x0F) > 9 || H) d += 0x06;
            A += N ? -d : d;

            bool newH = ((A ^ origA) & FLAG_H) != 0;
            F = (N ? FLAG_N : 0)
              | (A == 0    ? FLAG_Z  : 0)
              | (A & 0x80  ? FLAG_S  : 0)
              | (parity8(A)? FLAG_PV : 0)
              | (newC      ? FLAG_C  : 0)
              | (newH      ? FLAG_H  : 0)
              | (A & 0x28);
            cycles = 4;
            break;
        }

        // CPL (Complement A) — sets H and N, F3/F5 from result
        case 0x2F:
            A = ~A;
            F = (F & (FLAG_S | FLAG_Z | FLAG_C | FLAG_PV)) | FLAG_H | FLAG_N | (A & 0x28);
            cycles = 4;
            break;

        // SCF — C=1, H=0, N=0; F3/F5 from A
        case 0x37:
            F = (F & (FLAG_S | FLAG_Z | FLAG_PV)) | FLAG_C | (A & 0x28);
            cycles = 4;
            break;

        // CCF — C=~C, H=old_C, N=0; F3/F5 from A
        case 0x3F: {
            uint8_t oldC = F & FLAG_C;
            F = (F & (FLAG_S | FLAG_Z | FLAG_PV))
              | (oldC ? FLAG_H : 0)
              | (oldC ? 0 : FLAG_C)
              | (A & 0x28);
            cycles = 4;
            break;
        }
        
        // LD BC, nn
        case 0x01:
            C = fetch();
            B = fetch();
            cycles = 10;
            break;
        
        // LD (BC), A
        case 0x02:
            bus->write(getBC(), A);
            cycles = 7;
            break;
        
        // INC BC
        case 0x03:
            setBC(getBC() + 1);
            cycles = 6;
            break;

        // DEC BC
        case 0x0B:
            setBC(getBC() - 1);
            cycles = 6;
            break;

        // ADD HL, rr  (BC/DE/HL/SP) — F3/F5 from H (high byte of result)
        case 0x09: case 0x19: case 0x29: case 0x39: {
            uint16_t hl = getHL();
            uint16_t rr;
            if (opcode == 0x09) rr = getBC();
            else if (opcode == 0x19) rr = getDE();
            else if (opcode == 0x29) rr = hl;
            else rr = SP;
            uint32_t result = static_cast<uint32_t>(hl) + rr;
            setHL(static_cast<uint16_t>(result));
            F &= ~(FLAG_N | FLAG_H | FLAG_C | 0x28);
            if (result > 0xFFFF) F |= FLAG_C;
            if (((hl & 0x0FFF) + (rr & 0x0FFF)) > 0x0FFF) F |= FLAG_H;
            F |= (H & 0x28);  // F3/F5 from high byte of result
            cycles = 11;
            break;
        }

        // LD DE, nn
        case 0x11:
            E = fetch();
            D = fetch();
            cycles = 10;
            break;

        // LD A, (BC)
        case 0x0A:
            A = bus->read(getBC());
            cycles = 7;
            break;

        // LD A, (DE)
        case 0x1A:
            A = bus->read(getDE());
            cycles = 7;
            break;

        // LD (DE), A
        case 0x12:
            bus->write(getDE(), A);
            cycles = 7;
            break;

        // INC DE
        case 0x13:
            setDE(getDE() + 1);
            cycles = 6;
            break;

        // DEC DE
        case 0x1B:
            setDE(getDE() - 1);
            cycles = 6;
            break;

        // PUSH DE
        case 0xD5:
            push(getDE());
            cycles = 11;
            break;

        // POP DE
        case 0xD1:
            setDE(pop());
            cycles = 10;
            break;

        // PUSH HL
        case 0xE5:
            push(getHL());
            cycles = 11;
            break;

        // POP HL
        case 0xE1:
            setHL(pop());
            cycles = 10;
            break;

        // PUSH AF
        case 0xF5:
            push(getAF());
            cycles = 11;
            break;

        // POP AF
        case 0xF1:
            setAF(pop());
            cycles = 10;
            break;
        
        // INC B
        case 0x04: { uint8_t o=B++; setIncFlags(o,B); cycles=4; break; }
        // DEC B
        case 0x05: { uint8_t o=B--; setDecFlags(o,B); cycles=4; break; }
        // INC C
        case 0x0C: { uint8_t o=C++; setIncFlags(o,C); cycles=4; break; }
        // DEC C
        case 0x0D: { uint8_t o=C--; setDecFlags(o,C); cycles=4; break; }
        // INC D
        case 0x14: { uint8_t o=D++; setIncFlags(o,D); cycles=4; break; }
        // DEC D
        case 0x15: { uint8_t o=D--; setDecFlags(o,D); cycles=4; break; }
        // INC E
        case 0x1C: { uint8_t o=E++; setIncFlags(o,E); cycles=4; break; }
        // DEC E
        case 0x1D: { uint8_t o=E--; setDecFlags(o,E); cycles=4; break; }
        // INC H
        case 0x24: { uint8_t o=H++; setIncFlags(o,H); cycles=4; break; }
        // DEC H
        case 0x25: { uint8_t o=H--; setDecFlags(o,H); cycles=4; break; }
        // INC (HL)
        case 0x34: {
            uint16_t address = getHL();
            uint8_t o = bus->read(address), r = o + 1;
            bus->write(address, r); setIncFlags(o, r);
            cycles = 11; break;
        }
        // DEC (HL)
        case 0x35: {
            uint16_t address = getHL();
            uint8_t o = bus->read(address), r = o - 1;
            bus->write(address, r); setDecFlags(o, r);
            cycles = 11; break;
        }
        // INC A
        case 0x3C: { uint8_t o=A++; setIncFlags(o,A); cycles=4; break; }
        // DEC A
        case 0x3D: { uint8_t o=A--; setDecFlags(o,A); cycles=4; break; }

        // LD B, n
        case 0x06:
            B = fetch();
            cycles = 7;
            break;

        // LD C, n
        case 0x0E:
            C = fetch();
            cycles = 7;
            break;

        // LD D, n
        case 0x16:
            D = fetch();
            cycles = 7;
            break;

        // LD E, n
        case 0x1E:
            E = fetch();
            cycles = 7;
            break;

        // LD H, n
        case 0x26:
            H = fetch();
            cycles = 7;
            break;

        // LD L, n
        case 0x2E:
            L = fetch();
            cycles = 7;
            break;

        // LD HL, nn
        case 0x21:
            L = fetch();
            H = fetch();
            cycles = 10;
            break;

        // LD SP, nn
        case 0x31:
            SP = fetch();
            SP |= (static_cast<uint16_t>(fetch()) << 8);
            cycles = 10;
            break;
        
        // LD (HL), n
        case 0x36:
            val = fetch();
            bus->write(getHL(), val);
            cycles = 10;
            break;

        // LD A, (nn)
        case 0x3A: {
            addr = fetch();
            addr |= (static_cast<uint16_t>(fetch()) << 8);
            A = bus->read(addr);
            cycles = 13;
            break;
        }

        // LD (nn), A (already have 0x32, but add for completeness)
        case 0x32: {
            addr = fetch();
            addr |= (static_cast<uint16_t>(fetch()) << 8);
            bus->write(addr, A);
            cycles = 13;
            break;
        }

        // INC SP
        case 0x33:
            SP = SP + 1;
            cycles = 6;
            break;

        // DEC SP
        case 0x3B:
            SP = SP - 1;
            cycles = 6;
            break;

        // EXX (exchange BC, DE, HL with alternates)
        case 0xD9:
            std::swap(B, B_alt); std::swap(C, C_alt);
            std::swap(D, D_alt); std::swap(E, E_alt);
            std::swap(H, H_alt); std::swap(L, L_alt);
            cycles = 4;
            break;

        // EX AF, AF'
        case 0x08:
            std::swap(A, A_alt);
            std::swap(F, F_alt);
            cycles = 4;
            break;

        // EX DE, HL
        case 0xEB: {
            uint16_t temp = getDE();
            setDE(getHL());
            setHL(temp);
            cycles = 4;
            break;
        }

        // DJNZ e (decrement B, jump if not zero)
        case 0x10: {
            B--;
            int8_t offset = fetch();
            if (B != 0) {
                PC += offset;
                cycles = 13;
            } else {
                cycles = 8;
            }
            break;
        }

        // RLA — clears H and N, rotates A left through carry, F3/F5 from result
        case 0x17: {
            uint8_t newC = A >> 7;
            A = (A << 1) | ((F & FLAG_C) ? 1 : 0);
            F = (F & (FLAG_S | FLAG_Z | FLAG_PV)) | (newC ? FLAG_C : 0) | (A & 0x28);
            cycles = 4;
            break;
        }

        // RRA — clears H and N, rotates A right through carry, F3/F5 from result
        case 0x1F: {
            uint8_t newC = A & 0x01;
            A = (A >> 1) | ((F & FLAG_C) ? 0x80 : 0);
            F = (F & (FLAG_S | FLAG_Z | FLAG_PV)) | (newC ? FLAG_C : 0) | (A & 0x28);
            cycles = 4;
            break;
        }

        // LD HL, (nn)
        case 0x2A: {
            addr = fetch();
            addr |= (static_cast<uint16_t>(fetch()) << 8);
            setHL(bus->read(addr) | (static_cast<uint16_t>(bus->read(addr + 1)) << 8));
            cycles = 16;
            break;
        }

        // LD (nn), HL
        case 0x22: {
            addr = fetch();
            addr |= (static_cast<uint16_t>(fetch()) << 8);
            bus->write(addr, L);
            bus->write(addr + 1, H);
            cycles = 16;
            break;
        }

        // LD A, n
        case 0x3E:
            A = fetch();
            cycles = 7;
            break;

        // ADD A, n
        case 0xC6: {
            val = fetch();
            uint8_t oldA = A;
            uint16_t result = static_cast<uint16_t>(A) + val;
            A = static_cast<uint8_t>(result);
            setArithFlags(oldA, val, 0, result, false);
            cycles = 7; break;
        }

        // ADD A, r
        case 0x80: case 0x81: case 0x82: case 0x83:
        case 0x84: case 0x85: case 0x86: case 0x87: {
            uint8_t src = opcode & 0x07;
            val = getRegValue(src);
            uint8_t oldA = A;
            uint16_t result = static_cast<uint16_t>(A) + val;
            A = static_cast<uint8_t>(result);
            setArithFlags(oldA, val, 0, result, false);
            cycles = (src == 6) ? 7 : 4; break;
        }

        // ADC A, r
        case 0x88: case 0x89: case 0x8A: case 0x8B:
        case 0x8C: case 0x8D: case 0x8E: case 0x8F: {
            uint8_t src = opcode & 0x07;
            val = getRegValue(src);
            uint8_t c = (F & FLAG_C) ? 1 : 0, oldA = A;
            uint16_t result = static_cast<uint16_t>(A) + val + c;
            A = static_cast<uint8_t>(result);
            setArithFlags(oldA, val, c, result, false);
            cycles = (src == 6) ? 7 : 4; break;
        }

        // ADC A, n
        case 0xCE: {
            val = fetch();
            uint8_t c = (F & FLAG_C) ? 1 : 0, oldA = A;
            uint16_t result = static_cast<uint16_t>(A) + val + c;
            A = static_cast<uint8_t>(result);
            setArithFlags(oldA, val, c, result, false);
            cycles = 7; break;
        }

        // SUB n
        case 0xD6: {
            val = fetch();
            uint8_t oldA = A;
            uint16_t result = static_cast<uint16_t>(A) - val;
            A = static_cast<uint8_t>(result);
            setArithFlags(oldA, val, 0, result, true);
            cycles = 7; break;
        }

        // SUB r
        case 0x90: case 0x91: case 0x92: case 0x93:
        case 0x94: case 0x95: case 0x96: case 0x97: {
            uint8_t src = opcode & 0x07;
            val = getRegValue(src);
            uint8_t oldA = A;
            uint16_t result = static_cast<uint16_t>(A) - val;
            A = static_cast<uint8_t>(result);
            setArithFlags(oldA, val, 0, result, true);
            cycles = (src == 6) ? 7 : 4; break;
        }

        // SBC A, r
        case 0x98: case 0x99: case 0x9A: case 0x9B:
        case 0x9C: case 0x9D: case 0x9E: case 0x9F: {
            uint8_t src = opcode & 0x07;
            val = getRegValue(src);
            uint8_t c = (F & FLAG_C) ? 1 : 0, oldA = A;
            uint16_t result = static_cast<uint16_t>(A) - val - c;
            A = static_cast<uint8_t>(result);
            setArithFlags(oldA, val, c, result, true);
            cycles = (src == 6) ? 7 : 4; break;
        }

        // SBC A, n
        case 0xDE: {
            val = fetch();
            uint8_t c = (F & FLAG_C) ? 1 : 0, oldA = A;
            uint16_t result = static_cast<uint16_t>(A) - val - c;
            A = static_cast<uint8_t>(result);
            setArithFlags(oldA, val, c, result, true);
            cycles = 7; break;
        }

        // AND n
        case 0xE6: { val = fetch(); A &= val; setLogicFlags(true);  cycles = 7; break; }
        // AND r
        case 0xA0: case 0xA1: case 0xA2: case 0xA3:
        case 0xA4: case 0xA5: case 0xA6: case 0xA7: {
            A &= getRegValue(opcode & 0x07); setLogicFlags(true);
            cycles = (opcode == 0xA6) ? 7 : 4; break;
        }

        // OR n
        case 0xF6: { val = fetch(); A |= val; setLogicFlags(false); cycles = 7; break; }
        // OR r
        case 0xB0: case 0xB1: case 0xB2: case 0xB3:
        case 0xB4: case 0xB5: case 0xB6: case 0xB7: {
            A |= getRegValue(opcode & 0x07); setLogicFlags(false);
            cycles = (opcode == 0xB6) ? 7 : 4; break;
        }

        // XOR n
        case 0xEE: { val = fetch(); A ^= val; setLogicFlags(false); cycles = 7; break; }
        // XOR r
        case 0xA8: case 0xA9: case 0xAA: case 0xAB:
        case 0xAC: case 0xAD: case 0xAE: case 0xAF: {
            A ^= getRegValue(opcode & 0x07); setLogicFlags(false);
            cycles = (opcode == 0xAE) ? 7 : 4; break;
        }

        // CP r
        case 0xB8: case 0xB9: case 0xBA: case 0xBB:
        case 0xBC: case 0xBD: case 0xBE: case 0xBF: {
            uint8_t src = opcode & 0x07;
            val = getRegValue(src);
            setArithFlags(A, val, 0, (uint16_t)A - val, true, val); // F3/F5 from operand
            cycles = (src == 6) ? 7 : 4; break;
        }

        // CP n — F3/F5 from operand
        case 0xFE: {
            val = fetch();
            setArithFlags(A, val, 0, (uint16_t)A - val, true, val);
            cycles = 7; break;
        }

        // LD A, (HL)
        case 0x7E:
            A = bus->read(getHL());
            cycles = 7;
            break;
        
        // LD (HL), A
        case 0x77:
            bus->write(getHL(), A);
            cycles = 7;
            break;

        // INC HL
        case 0x23:
            setHL(getHL() + 1);
            cycles = 6;
            break;
        
        // DEC HL
        case 0x2B:
            setHL(getHL() - 1);
            cycles = 6;
            break;
        
        // INC L
        case 0x2C: { uint8_t o=L++; setIncFlags(o,L); cycles=4; break; }
        // DEC L
        case 0x2D: { uint8_t o=L--; setDecFlags(o,L); cycles=4; break; }

        // JR NZ, e
        case 0x20: {
            int8_t offset = fetch();
            if (!(F & FLAG_Z)) {
                PC += offset;
                cycles = 12;
            } else {
                cycles = 7;
            }
            break;
        }
        
        // JR Z, e
        case 0x28: {
            int8_t offset = fetch();
            if (F & FLAG_Z) {
                PC += offset;
                cycles = 12;
            } else {
                cycles = 7;
            }
            break;
        }
        
        // JR C, e
        case 0x38: {
            int8_t offset = fetch();
            if (F & FLAG_C) {
                PC += offset;
                cycles = 12;
            } else {
                cycles = 7;
            }
            break;
        }

        // JR NC, e
        case 0x30: {
            int8_t offset = fetch();
            if (!(F & FLAG_C)) {
                PC += offset;
                cycles = 12;
            } else {
                cycles = 7;
            }
            break;
        }
        
        // JR e
        case 0x18: {
            int8_t offset = fetch();
            PC += offset;
            cycles = 12;
            break;
        }


        // JP nn (unconditional)
        case 0xC3: {
            uint16_t target = fetch();
            target |= (static_cast<uint16_t>(fetch()) << 8);
            PC = target;
            cycles = 10;
            break;
        }

        // JP (HL)
        case 0xE9:
            PC = getHL();
            cycles = 4;
            break;

        // EX (SP), HL
        case 0xE3: {
            uint16_t tmp = bus->read(SP) | (static_cast<uint16_t>(bus->read(SP + 1)) << 8);
            bus->write(SP,     L);
            bus->write(SP + 1, H);
            setHL(tmp);
            cycles = 19;
            break;
        }

        // JP Z, nn
        case 0xCA: {
            uint16_t target = fetch();
            target |= (static_cast<uint16_t>(fetch()) << 8);
            if (F & FLAG_Z) {
                PC = target;
                cycles = 10;
            } else {
                cycles = 10;
            }
            break;
        }

        // JP NZ, nn
        case 0xC2: {
            uint16_t target = fetch();
            target |= (static_cast<uint16_t>(fetch()) << 8);
            if (!(F & FLAG_Z)) {
                PC = target;
            }
            cycles = 10;
            break;
        }

        // JP C, nn
        case 0xDA: {
            uint16_t target = fetch();
            target |= (static_cast<uint16_t>(fetch()) << 8);
            if (F & FLAG_C) {
                PC = target;
            }
            cycles = 10;
            break;
        }

        // JP NC, nn
        case 0xD2: {
            uint16_t target = fetch();
            target |= (static_cast<uint16_t>(fetch()) << 8);
            if (!(F & FLAG_C)) {
                PC = target;
            }
            cycles = 10;
            break;
        }

        // JP PO, nn (jump if parity odd)
        case 0xE2: {
            uint16_t target = fetch();
            target |= (static_cast<uint16_t>(fetch()) << 8);
            if (!(F & FLAG_PV)) {
                PC = target;
            }
            cycles = 10;
            break;
        }

        // JP PE, nn (jump if parity even)
        case 0xEA: {
            uint16_t target = fetch();
            target |= (static_cast<uint16_t>(fetch()) << 8);
            if (F & FLAG_PV) {
                PC = target;
            }
            cycles = 10;
            break;
        }

        // JP P, nn (jump if plus, sign clear)
        case 0xF2: {
            uint16_t target = fetch();
            target |= (static_cast<uint16_t>(fetch()) << 8);
            if (!(F & FLAG_S)) {
                PC = target;
            }
            cycles = 10;
            break;
        }

        // JP M, nn (jump if minus, sign set)
        case 0xFA: {
            uint16_t target = fetch();
            target |= (static_cast<uint16_t>(fetch()) << 8);
            if (F & FLAG_S) {
                PC = target;
            }
            cycles = 10;
            break;
        }
        
        // CALL NZ, nn
        case 0xC4: {
            uint16_t target = fetch();
            target |= (static_cast<uint16_t>(fetch()) << 8);
            if (!(F & FLAG_Z)) {
                push(PC);
                PC = target;
                cycles = 17;
            } else {
                cycles = 10;
            }
            break;
        }

        // CALL Z, nn
        case 0xCC: {
            uint16_t target = fetch();
            target |= (static_cast<uint16_t>(fetch()) << 8);
            if (F & FLAG_Z) {
                push(PC);
                PC = target;
                cycles = 17;
            } else {
                cycles = 10;
            }
            break;
        }

        // CALL NC, nn
        case 0xD4: {
            uint16_t target = fetch();
            target |= (static_cast<uint16_t>(fetch()) << 8);
            if (!(F & FLAG_C)) {
                push(PC);
                PC = target;
                cycles = 17;
            } else {
                cycles = 10;
            }
            break;
        }

        // CALL C, nn
        case 0xDC: {
            uint16_t target = fetch();
            target |= (static_cast<uint16_t>(fetch()) << 8);
            if (F & FLAG_C) {
                push(PC);
                PC = target;
                cycles = 17;
            } else {
                cycles = 10;
            }
            break;
        }

        // CALL PO, nn (parity odd)
        case 0xE4: {
            uint16_t target = fetch();
            target |= (static_cast<uint16_t>(fetch()) << 8);
            if (!(F & FLAG_PV)) {
                push(PC);
                PC = target;
                cycles = 17;
            } else {
                cycles = 10;
            }
            break;
        }

        // CALL PE, nn (parity even)
        case 0xEC: {
            uint16_t target = fetch();
            target |= (static_cast<uint16_t>(fetch()) << 8);
            if (F & FLAG_PV) {
                push(PC);
                PC = target;
                cycles = 17;
            } else {
                cycles = 10;
            }
            break;
        }

        // CALL P, nn (plus)
        case 0xF4: {
            uint16_t target = fetch();
            target |= (static_cast<uint16_t>(fetch()) << 8);
            if (!(F & FLAG_S)) {
                push(PC);
                PC = target;
                cycles = 17;
            } else {
                cycles = 10;
            }
            break;
        }

        // CALL M, nn (minus)
        case 0xFC: {
            uint16_t target = fetch();
            target |= (static_cast<uint16_t>(fetch()) << 8);
            if (F & FLAG_S) {
                push(PC);
                PC = target;
                cycles = 17;
            } else {
                cycles = 10;
            }
            break;
        }

        // CALL nn
        case 0xCD:
            addr = fetch();
            addr |= (static_cast<uint16_t>(fetch()) << 8);
            push(PC);
            PC = addr;
            cycles = 17;
            break;
        
        // RET NZ
        case 0xC0:
            if (!(F & FLAG_Z)) {
                PC = pop();
                cycles = 11;
            } else {
                cycles = 5;
            }
            break;

        // RET Z
        case 0xC8:
            if (F & FLAG_Z) {
                PC = pop();
                cycles = 11;
            } else {
                cycles = 5;
            }
            break;

        // RET NC
        case 0xD0:
            if (!(F & FLAG_C)) {
                PC = pop();
                cycles = 11;
            } else {
                cycles = 5;
            }
            break;

        // RET C
        case 0xD8:
            if (F & FLAG_C) {
                PC = pop();
                cycles = 11;
            } else {
                cycles = 5;
            }
            break;

        // RET PO (parity odd)
        case 0xE0:
            if (!(F & FLAG_PV)) {
                PC = pop();
                cycles = 11;
            } else {
                cycles = 5;
            }
            break;

        // RET PE (parity even)
        case 0xE8:
            if (F & FLAG_PV) {
                PC = pop();
                cycles = 11;
            } else {
                cycles = 5;
            }
            break;

        // RET P (plus)
        case 0xF0:
            if (!(F & FLAG_S)) {
                PC = pop();
                cycles = 11;
            } else {
                cycles = 5;
            }
            break;

        // RET M (minus)
        case 0xF8:
            if (F & FLAG_S) {
                PC = pop();
                cycles = 11;
            } else {
                cycles = 5;
            }
            break;
        
        // RET
        case 0xC9:
            PC = pop();
            cycles = 10;
            break;
        
        // PUSH BC
        case 0xC5:
            push(getBC());
            cycles = 11;
            break;
        
        // POP BC
        case 0xC1:
            setBC(pop());
            cycles = 10;
            break;
        
        // LD SP, HL
        case 0xF9:
            SP = getHL();
            cycles = 6;
            break;
        
        // DI (disable interrupts)
        case 0xF3:
            IFF1 = IFF2 = false;
            cycles = 4;
            break;

        // EI (enable interrupts)
        case 0xFB:
            IFF1 = IFF2 = true;
            cycles = 4;
            break;
        
        // IN A, (n)
        case 0xDB:
            A = bus->ioRead(fetch());
            cycles = 11;
            break;

        // OUT (n), A
        case 0xD3:
            bus->ioWrite(fetch(), A);
            cycles = 11;
            break;
        
        // RST n — push PC, jump to fixed vector
        case 0xC7: push(PC); PC = 0x00; cycles = 11; break;
        case 0xCF: push(PC); PC = 0x08; cycles = 11; break;
        case 0xD7: push(PC); PC = 0x10; cycles = 11; break;
        case 0xDF: push(PC); PC = 0x18; cycles = 11; break;
        case 0xE7: push(PC); PC = 0x20; cycles = 11; break;
        case 0xEF: push(PC); PC = 0x28; cycles = 11; break;
        case 0xF7: push(PC); PC = 0x30; cycles = 11; break;
        case 0xFF: push(PC); PC = 0x38; cycles = 11; break;

        // HALT
        case 0x76:
            cycles = 4;
            PC--;  // Halt loops on itself
            break;
        
        // CB prefix - bit operations on registers and (HL)
        case 0xCB: {
            uint8_t op = fetch();
            uint8_t reg = op & 0x07;
            uint8_t operation = (op >> 3) & 0x07;
            uint8_t opClass = (op >> 6) & 0x03;
            
            uint8_t value;
            if (reg == 6) {
                value = bus->read(getHL());
            } else {
                value = getRegValue(reg);
            }
            
            if (opClass == 0x00) {  // Rotate/shift
                uint8_t c;
                switch (operation) {
                    case 0x00: c=(value>>7)&1; value=(value<<1)|c;                             break; // RLC
                    case 0x01: c=value&1;      value=(value>>1)|(c<<7);                        break; // RRC
                    case 0x02: c=(value>>7)&1; value=(value<<1)|((F&FLAG_C)?1:0);              break; // RL
                    case 0x03: c=value&1;      value=(value>>1)|((F&FLAG_C)?0x80:0);           break; // RR
                    case 0x04: c=(value>>7)&1; value=value<<1;                                 break; // SLA
                    case 0x05: c=value&1;      value=(value>>1)|(value&0x80);                  break; // SRA
                    case 0x06: c=(value>>7)&1; value=(value<<1)|0x01;                          break; // SLL
                    default:   c=value&1;      value=value>>1;                                 break; // SRL
                }
                setRotateFlags(value, c);
            } else if (opClass == 0x01) {  // BIT n,r — F3/F5: from reg value, or from H for (HL)
                uint8_t bit = 1 << operation;
                bool set = (value & bit) != 0;
                F &= ~(FLAG_N | FLAG_Z | FLAG_S | 0x28);
                F |= FLAG_H;
                F |= ((reg == 6 ? H : value) & 0x28);  // (HL) uses H addr byte
                if (!set) { F |= FLAG_Z; F |= FLAG_PV; } else F &= ~FLAG_PV;
                if ((operation == 7) && set) F |= FLAG_S;
                // BIT does NOT write result back — skip the writeback below
                cycles = (reg == 6) ? 12 : 8;
                break;
            } else if (opClass == 0x02) {  // RES
                value = value & ~(1 << operation);
            } else if (opClass == 0x03) {  // SET
                value = value | (1 << operation);
            }
            
            // Write result back
            if (reg == 6) {
                bus->write(getHL(), value);
            } else {
                setRegValue(reg, value);
            }
            
            cycles = (reg == 6) ? 15 : 8;
            break;
        }

        // ED prefix - extended opcodes
        case 0xED: {
            uint8_t op = fetch();
            switch (op) {
                // LDI — F3/F5 from (A + transferred byte)
                case 0xA0: {
                    uint8_t v = bus->read(getHL());
                    bus->write(getDE(), v);
                    setHL(getHL() + 1); setDE(getDE() + 1); setBC(getBC() - 1);
                    F &= ~(FLAG_N | FLAG_H | 0x28);
                    if (getBC() != 0) F |= FLAG_PV; else F &= ~FLAG_PV;
                    { uint8_t n = A + v; F |= (n & 0x08); F |= ((n & 0x02) << 4); }
                    cycles = 16; break;
                }

                // LDIR — like LDI repeated; final F3/F5 from A+last_byte
                case 0xB0: {
                    uint8_t lastV = 0;
                    do {
                        lastV = bus->read(getHL());
                        bus->write(getDE(), lastV);
                        setHL(getHL() + 1); setDE(getDE() + 1); setBC(getBC() - 1);
                    } while (getBC() != 0);
                    F &= ~(FLAG_N | FLAG_H | FLAG_PV | 0x28);
                    { uint8_t n = A + lastV; F |= (n & 0x08) | ((n & 0x02) << 4); }
                    cycles = 21; break;
                }

                // LDD — F3/F5 from (A + transferred byte)
                case 0xA8: {
                    uint8_t v = bus->read(getHL());
                    bus->write(getDE(), v);
                    setHL(getHL() - 1); setDE(getDE() - 1); setBC(getBC() - 1);
                    F &= ~(FLAG_N | FLAG_H | 0x28);
                    if (getBC() != 0) F |= FLAG_PV; else F &= ~FLAG_PV;
                    { uint8_t n = A + v; F |= (n & 0x08); F |= ((n & 0x02) << 4); }
                    cycles = 16; break;
                }

                // LDDR — final F3/F5 from A+last_byte
                case 0xB8: {
                    uint8_t lastV = 0;
                    do {
                        lastV = bus->read(getHL());
                        bus->write(getDE(), lastV);
                        setHL(getHL() - 1); setDE(getDE() - 1); setBC(getBC() - 1);
                    } while (getBC() != 0);
                    F &= ~(FLAG_N | FLAG_H | FLAG_PV | 0x28);
                    { uint8_t n = A + lastV; F |= (n & 0x08) | ((n & 0x02) << 4); }
                    cycles = 21; break;
                }

                // CPI
                case 0xA1: {
                    uint8_t v = bus->read(getHL());
                    uint8_t result = A - v;
                    uint8_t oldC = F & FLAG_C;
                    bool hf = (A & 0x0F) < (v & 0x0F);
                    setHL(getHL() + 1);
                    setBC(getBC() - 1);
                    uint8_t n = result - (hf ? 1 : 0);
                    F = FLAG_N | oldC;
                    if (result == 0) F |= FLAG_Z;
                    if (result & 0x80) F |= FLAG_S;
                    if (hf) F |= FLAG_H;
                    if (getBC() != 0) F |= FLAG_PV;
                    F |= (n & 0x08) | ((n & 0x02) << 4);
                    cycles = 16;
                    break;
                }

                // CPIR
                case 0xB1: {
                    uint8_t savedC = F & FLAG_C;
                    while (true) {
                        uint8_t v = bus->read(getHL());
                        uint8_t result = A - v;
                        bool hf = (A & 0x0F) < (v & 0x0F);
                        setHL(getHL() + 1);
                        setBC(getBC() - 1);
                        uint8_t n = result - (hf ? 1 : 0);
                        F = FLAG_N | savedC;
                        if (result == 0) F |= FLAG_Z;
                        if (result & 0x80) F |= FLAG_S;
                        if (hf) F |= FLAG_H;
                        if (getBC() != 0) F |= FLAG_PV;
                        F |= (n & 0x08) | ((n & 0x02) << 4);
                        if (result == 0 || getBC() == 0) break;
                    }
                    cycles = 21;
                    break;
                }

                // CPD
                case 0xA9: {
                    uint8_t v = bus->read(getHL());
                    uint8_t result = A - v;
                    uint8_t oldC = F & FLAG_C;
                    bool hf = (A & 0x0F) < (v & 0x0F);
                    setHL(getHL() - 1);
                    setBC(getBC() - 1);
                    uint8_t n = result - (hf ? 1 : 0);
                    F = FLAG_N | oldC;
                    if (result == 0) F |= FLAG_Z;
                    if (result & 0x80) F |= FLAG_S;
                    if (hf) F |= FLAG_H;
                    if (getBC() != 0) F |= FLAG_PV;
                    F |= (n & 0x08) | ((n & 0x02) << 4);
                    cycles = 16;
                    break;
                }

                // CPDR
                case 0xB9: {
                    uint8_t savedC = F & FLAG_C;
                    while (true) {
                        uint8_t v = bus->read(getHL());
                        uint8_t result = A - v;
                        bool hf = (A & 0x0F) < (v & 0x0F);
                        setHL(getHL() - 1);
                        setBC(getBC() - 1);
                        uint8_t n = result - (hf ? 1 : 0);
                        F = FLAG_N | savedC;
                        if (result == 0) F |= FLAG_Z;
                        if (result & 0x80) F |= FLAG_S;
                        if (hf) F |= FLAG_H;
                        if (getBC() != 0) F |= FLAG_PV;
                        F |= (n & 0x08) | ((n & 0x02) << 4);
                        if (result == 0 || getBC() == 0) break;
                    }
                    cycles = 21;
                    break;
                }

                // IN B, (C)
                case 0x40:
                    B = bus->ioRead(C);
                    cycles = 12;
                    break;

                // OUT (C), B
                case 0x41:
                    bus->ioWrite(C, B);
                    cycles = 12;
                    break;

                // SBC HL, BC
                case 0x42: {
                    uint8_t cy = (F & FLAG_C) ? 1 : 0;
                    set16ArithFlags(getHL(), getBC(), cy, true);
                    cycles = 15; break;
                }

                // LD (nn), BC
                case 0x43: {
                    addr = fetch();
                    addr |= (static_cast<uint16_t>(fetch()) << 8);
                    bus->write(addr, C);
                    bus->write(addr + 1, B);
                    cycles = 20;
                    break;
                }

                // NEG
                case 0x44: {
                    uint8_t oldA = A;
                    uint16_t result = static_cast<uint16_t>(0) - oldA;
                    A = static_cast<uint8_t>(result);
                    setArithFlags(0, oldA, 0, result, true);
                    cycles = 8;
                    break;
                }

                // RETN — return from NMI: restore IFF1 from IFF2 (re-enables the
                // maskable INT that the NMI acknowledge cleared).  Without this the
                // first NMI permanently disables the keyboard INT.
                case 0x45:
                    IFF1 = IFF2;
                    PC = pop();
                    cycles = 14;
                    break;

                // IM 0
                case 0x46:
                    IM = 0;
                    cycles = 8;
                    break;

                // LD I, A
                case 0x47:
                    I = A;
                    cycles = 9;
                    break;

                // LD A, I — H=0, N=0, S, Z, PV=IFF2; F3/F5 from A
                case 0x57:
                    A = I;
                    F = (F & FLAG_C) | (A & 0x28);
                    if (A == 0) F |= FLAG_Z;
                    if (A & 0x80) F |= FLAG_S;
                    if (IFF2) F |= FLAG_PV;
                    cycles = 9;
                    break;

                // IN C, (C)
                case 0x48:
                    C = bus->ioRead(C);
                    cycles = 12;
                    break;

                // OUT (C), C
                case 0x49:
                    bus->ioWrite(C, C);
                    cycles = 12;
                    break;

                // ADC HL, BC
                case 0x4A: {
                    uint8_t cy = (F & FLAG_C) ? 1 : 0;
                    set16ArithFlags(getHL(), getBC(), cy, false);
                    cycles = 15; break;
                }

                // LD BC, (nn) — low byte first (little-endian)
                case 0x4B: {
                    addr = fetch(); addr |= (static_cast<uint16_t>(fetch()) << 8);
                    setBC(bus->read(addr) | (static_cast<uint16_t>(bus->read(addr+1)) << 8));
                    cycles = 20; break;
                }

                // LD DE, (nn) — low byte first
                case 0x5B: {
                    addr = fetch(); addr |= (static_cast<uint16_t>(fetch()) << 8);
                    setDE(bus->read(addr) | (static_cast<uint16_t>(bus->read(addr+1)) << 8));
                    cycles = 20; break;
                }

                // RETI
                case 0x4D:
                    PC = pop();
                    cycles = 14;
                    break;

                // IM 1
                case 0x56:
                    IM = 1;
                    cycles = 8;
                    break;

                // LD R, A
                case 0x4F:
                    R = A;
                    cycles = 9;
                    break;

                // IN D, (C)
                case 0x50:
                    D = bus->ioRead(C);
                    cycles = 12;
                    break;

                // OUT (C), D
                case 0x51:
                    bus->ioWrite(C, D);
                    cycles = 12;
                    break;

                // SBC HL, DE
                case 0x52: {
                    uint8_t cy = (F & FLAG_C) ? 1 : 0;
                    set16ArithFlags(getHL(), getDE(), cy, true);
                    cycles = 15; break;
                }

                // ADC HL, DE
                case 0x5A: {
                    uint8_t cy = (F & FLAG_C) ? 1 : 0;
                    set16ArithFlags(getHL(), getDE(), cy, false);
                    cycles = 15; break;
                }

                // LD (nn), DE
                case 0x53: {
                    addr = fetch();
                    addr |= (static_cast<uint16_t>(fetch()) << 8);
                    bus->write(addr, E);
                    bus->write(addr + 1, D);
                    cycles = 20;
                    break;
                }

                // IM 2
                case 0x5E:
                    IM = 2;
                    cycles = 8;
                    break;

                // LD A, R — H=0, N=0, S, Z, PV=IFF2; F3/F5 from A
                case 0x5F:
                    A = R;
                    F = (F & FLAG_C) | (A & 0x28);
                    if (A == 0) F |= FLAG_Z;
                    if (A & 0x80) F |= FLAG_S;
                    if (IFF2) F |= FLAG_PV;
                    cycles = 9;
                    break;

                // IN E, (C)
                case 0x58:
                    E = bus->ioRead(C);
                    cycles = 12;
                    break;

                // OUT (C), E
                case 0x59:
                    bus->ioWrite(C, E);
                    cycles = 12;
                    break;

                // SBC HL, HL
                case 0x62: {
                    uint8_t cy = (F & FLAG_C) ? 1 : 0;
                    uint16_t hl = getHL();
                    set16ArithFlags(hl, hl, cy, true);
                    cycles = 15; break;
                }

                // SBC HL, SP
                case 0x72: {
                    uint8_t cy = (F & FLAG_C) ? 1 : 0;
                    set16ArithFlags(getHL(), SP, cy, true);
                    cycles = 15; break;
                }

                // LD HL, (nn)
                case 0x63: {
                    addr = fetch();
                    addr |= (static_cast<uint16_t>(fetch()) << 8);
                    setHL(bus->read(addr) | (static_cast<uint16_t>(bus->read(addr + 1)) << 8));
                    cycles = 20;
                    break;
                }

                // LD (nn), SP
                case 0x73: {
                    addr = fetch();
                    addr |= (static_cast<uint16_t>(fetch()) << 8);
                    bus->write(addr, static_cast<uint8_t>(SP & 0xFF));
                    bus->write(addr + 1, static_cast<uint8_t>((SP >> 8) & 0xFF));
                    cycles = 20;
                    break;
                }

                // RRD: A = A_hi | [HL]_lo; [HL] = A_lo | [HL]_hi; flags from new A
                case 0x67: {
                    uint8_t mem = bus->read(getHL());
                    uint8_t newMem = ((A & 0x0F) << 4) | (mem >> 4);
                    A = (A & 0xF0) | (mem & 0x0F);
                    bus->write(getHL(), newMem);
                    F = (F & FLAG_C) | (A & 0x28);
                    if (A == 0)      F |= FLAG_Z;
                    if (A & 0x80)    F |= FLAG_S;
                    if (parity8(A))  F |= FLAG_PV;
                    cycles = 18; break;
                }

                // IN H, (C)
                case 0x60:
                    H = bus->ioRead(C);
                    cycles = 12;
                    break;

                // OUT (C), H
                case 0x61:
                    bus->ioWrite(C, H);
                    cycles = 12;
                    break;

                // ADC HL, HL
                case 0x6A: {
                    uint8_t cy = (F & FLAG_C) ? 1 : 0;
                    uint16_t hl = getHL();
                    set16ArithFlags(hl, hl, cy, false);
                    cycles = 15; break;
                }

                // ADC HL, SP
                case 0x7A: {
                    uint8_t cy = (F & FLAG_C) ? 1 : 0;
                    set16ArithFlags(getHL(), SP, cy, false);
                    cycles = 15; break;
                }

                // LD HL, (nn)
                case 0x6B: {
                    addr = fetch();
                    addr |= (static_cast<uint16_t>(fetch()) << 8);
                    setHL(bus->read(addr) | (static_cast<uint16_t>(bus->read(addr + 1)) << 8));
                    cycles = 20;
                    break;
                }

                // LD SP, (nn)
                case 0x7B: {
                    addr = fetch();
                    addr |= (static_cast<uint16_t>(fetch()) << 8);
                    SP = bus->read(addr) | (static_cast<uint16_t>(bus->read(addr + 1)) << 8);
                    cycles = 20;
                    break;
                }

                // RLD: A = A_hi | [HL]_hi; [HL] = [HL]_lo | A_lo; flags from new A
                case 0x6F: {
                    uint8_t mem = bus->read(getHL());
                    uint8_t newMem = ((mem & 0x0F) << 4) | (A & 0x0F);
                    A = (A & 0xF0) | (mem >> 4);
                    bus->write(getHL(), newMem);
                    F = (F & FLAG_C) | (A & 0x28);
                    if (A == 0)      F |= FLAG_Z;
                    if (A & 0x80)    F |= FLAG_S;
                    if (parity8(A))  F |= FLAG_PV;
                    cycles = 18; break;
                }

                // IN L, (C)
                case 0x68:
                    L = bus->ioRead(C);
                    cycles = 12;
                    break;

                // OUT (C), L
                case 0x69:
                    bus->ioWrite(C, L);
                    cycles = 12;
                    break;

                // IN A, (C)
                case 0x78:
                    A = bus->ioRead(C);
                    cycles = 12;
                    break;

                // OUT (C), A
                case 0x79:
                    bus->ioWrite(C, A);
                    cycles = 12;
                    break;

                // Block I/O: INI/IND/INIR/INDR and OUTI/OUTD/OTIR/OTDR (missing until
                // 2026-12-18; V24 drivers such as SOFTSIO program the PIO with OTIR).
                // Port = C. B counts down; the repeat forms run to B = 0 in one go, like
                // LDIR here. Flags: N set, Z = (B == 0), carry kept (simplified).
                case 0xA2: case 0xAA: case 0xB2: case 0xBA: {          // INI IND INIR INDR
                    const int d = (op & 0x08) ? -1 : 1;
                    do {
                        bus->write(getHL(), bus->ioRead(C));
                        setHL(getHL() + d); B--;
                    } while ((op & 0x10) && B != 0);
                    F = (F & FLAG_C) | FLAG_N | (B == 0 ? FLAG_Z : 0);
                    cycles = 16; break;
                }
                case 0xA3: case 0xAB: case 0xB3: case 0xBB: {          // OUTI OUTD OTIR OTDR
                    const int d = (op & 0x08) ? -1 : 1;
                    do {
                        const uint8_t v = bus->read(getHL());
                        B--;
                        bus->ioWrite(C, v);
                        setHL(getHL() + d);
                    } while ((op & 0x10) && B != 0);
                    F = (F & FLAG_C) | FLAG_N | (B == 0 ? FLAG_Z : 0);
                    cycles = 16; break;
                }

                default:
                    // Unsupported ED sub-opcode — report the sub-opcode
                    defaultCaseHits++;
                    lastUnsupportedOpcode = op;
                    cycles = 8;
                    break;
            }
            break;
        }

        default:
            if (opcode >= 0x40 && opcode <= 0x7F) {
                uint8_t dest = (opcode >> 3) & 0x07;
                uint8_t src = opcode & 0x07;
                setRegValue(dest, getRegValue(src));
                cycles = 4;
            } else {
                defaultCaseHits++;
                lastUnsupportedOpcode = opcode;
                cycles = 4;
            }
            break;
    }
    
    return cycles;
}
