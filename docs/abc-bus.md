# The ABC-bus: an outline for a version 2

The original ABC80 has a 64-pin bus connector at the back (the ABC-bus, the smaller variant of the
4680 bus). This board does not. This page answers the question "could it?".

> **Paper outline only.** Nothing here has been designed, built or tested, and no version 2 is
> planned. The design files are open, so anyone who wants to try is welcome.

**Short answer:** yes. It takes a larger chip from the same family (RP2350B) and about 6–8 buffer
chips. A second Pico 2 is not needed.

**Is it worth it?** Only if you own original ABC-bus cards. The floppy is already built in, and the
[V24 port](v24.md) can drive a serial printer.

## What the bus carries

39 signals plus power, on a DIN 41612 connector:

| Signals | Count | Direction (from the ABC80) |
|---|---|---|
| Address A0–A15 | 16 | out |
| Data D0–D7 | 8 | both ways |
| I/O strobes: output ports 0–5, input ports 0–1 | 8 | out |
| XMEMFL (memory read), XMEMW (memory write), RST (reset), φ (3 MHz clock) | 4 | out |
| RESIN (reset in), INT (interrupt), RDY (wait) | 3 | in |
| +5 V, +12 V, −12 V, 0 V | – | power |

The data bus runs **downwards**: D7 is pin A6 and D0 is pin A13. (*Mikrodatorns ABC* has it the wrong
way round in the table on p. 171. Its connector drawing on p. 125 and Luxor's own manual are right.)
Luxor's manual also shows two optional lines, NMI and KILLDOG, which the expansion unit only brings
out to solder pads.

- **4680 I/O cards do not use the address bus.** `OUT 1` puts a card number (0–63) on the data bus.
  The card with that number stays selected until the next `OUT 1`, and the other strobes then go to it.
- **Luxor's own "ABC" I/O cards can also use the memory lines.** The I/O slots have the address bus
  and XMEMFL too, and jumpers on the backplane add XMEMW or an interrupt line. For full
  compatibility, build the whole bus and not only the I/O part.
- **Memory cards** use the address bus with XMEMFL and XMEMW, which are only active for the address
  areas reserved for external memory.
- **Drive strength:** the 4680 manual asks for at least **16 mA per output**. The original uses
  74LS241 buffers for the address lines and a two-way buffer that turns round for reads on the data
  lines.
- **The cable** should be short, under 1 m.

## Why not on this board

All 26 GPIO pins on the Pico 2 are in use.

## One way to do it

**Processor.** The RP2350B has 48 GPIO pins instead of 30, and is sold on small modules (for example
the Pimoroni PGA2350). With today's 26 pins kept, 22 are free. The firmware should carry over, but
the analogue inputs are on other pins, so the volume knob has to move.

**Pins.** Address and data take turns on 8 shared pins:

| Use | Pins |
|---|---|
| Shared address / data | 8 |
| Address latch strobes (low byte, high byte) | 2 |
| Data buffer: direction, enable | 2 |
| Strobe decoder: 4-bit code + enable | 5 |
| 3 MHz clock | 1 |
| Inputs: RESIN, INT, RDY | 3 |
| **Total** | **21** |

**Buffers.** They also convert between the chip's 3.3 V and the bus's 5 V:

- two 8-bit latches for the address (e.g. 74ACT573, 24 mA);
- one two-way, dual-supply level shifter for the data (e.g. 74LVC8T245);
- one 4-to-16 decoder for the strobes (the same type as the keyboard's 74HC154, in the HCT version
  that accepts 3.3 V signals on a 5 V supply);
- two or so line drivers after the decoder and for the clock, because an HCT output is too weak for
  the 16 mA;
- one buffer for the three inputs.

**Power.** The bus also carries ±12 V, which this board does not have, and it does not need it. Luxor
sold an expansion unit with its own mains supply (+5 V 2.5 A, +12 V 2 A, −12 V 0.3 A) and room for four
I/O cards and three memory cards. An original one, or a home-made equivalent, would share only 0 V and
the signals with the computer. Leave the supply pins unconnected on the computer side.

**Firmware.**

- The emulated Z80 runs at the original speed on average, but each bus access also needs the real
  ABC80 timing for its signals, and has to respect RDY.
- The virtual floppy already answers as card 45 (2D hex) on an emulated bus. Other card numbers
  could go out to the real one, so the two could live side by side.
- An interrupt from the bus gives the Z80 the vector FF hex, which the emulator core can already do.

## What about a second Pico 2?

It could work, but it is clumsier. The first Pico has no free pins for a link between the two, unless
the V24 port moves to the second one. The bus has more signals than one Pico 2 has pins, so most of
the buffer chips are needed anyway.

## Sources

All from the [abc80.net](https://www.abc80.net/archive/luxor/) archive:

- [*Expansionsenhet ABC*](https://www.abc80.net/archive/luxor/ABC80/ABC80-expanstionsl%c3%a5da-ABC-bruksanvisning.pdf),
  Luxor's expansion unit manual (Swedish, English, German): connector drawings, supply, jumpers.
- [*DataBoard 4680 System Manual*](https://www.abc80.net/archive/luxor/misc_hw/1979-04-01_DataBoard_4680_System_Manual_Sattco.pdf),
  Sattco 1979 (English): how the bus works, signal order, drive strength. Start here.
- [DataBoard data sheets](https://www.abc80.net/archive/luxor/misc_hw/databoard/) for the single
  cards.
- [*Mikrodatorns ABC*](https://www.abc80.net/archive/luxor/ABC80/Mikrodatorns-ABC_searchable.pdf)
  (Swedish), printed pages 96, 125–132 and 168–180: how the ABC80 makes the signals.
