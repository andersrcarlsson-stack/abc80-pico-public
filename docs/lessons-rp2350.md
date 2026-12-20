# Lessons learned (RP2350, HSTX DVI, and the ABC80)

Things that cost days to find. If you build on this code — or on the RP2350's HSTX video in
general — these may save you the same.

## Video (HSTX DVI at 640 × 480)

- **Clock:** 126 MHz system clock + HSTX in DDR mode = exactly the 252 Mbit/s TMDS rate. No
  overclock needed.
- **Keep the per-line video path in RAM.** Core 0 reading floppy data from flash evicts Core 1's
  code from the shared XIP cache; one cache miss in the scanline IRQ is enough to underflow the HSTX
  FIFO. That includes hidden calls: a plain `memcpy` was reached through a veneer back into flash.
  Mark the IRQ and its helpers `__not_in_flash`/`__scratch_*`, and check the disassembly.
- **Better still: keep everything that runs all the time in RAM, on both cores.** With the emulator loop
  in flash, a harmless change elsewhere merely shifted the code, and the two cores started pushing each
  other's code out of the shared cache: 210 000 flash fetches per second instead of 76 000, at an idle
  prompt. The monitor kept losing the picture, while every frame and line counter in the firmware
  looked perfect. With the hot code in RAM: zero fetches, steady picture. The XIP hit and access
  counters show this in seconds — look at them first.
- **Don't touch APB peripherals during active video.** Polling the UART (or the timer) in the
  emulator's hot loop starved the HSTX DMA feed and the monitor lost lock. Read the UART once per
  frame in vertical blanking instead.
- **USB stdio could not coexist** with the DVI pipeline here; the build uses UART stdio.
- **4 bpp mono framebuffer:** HSTX's encoder left-justifies an N-bit channel, so 1 bpp comes out
  as 50 % grey — 4 bpp with "on" = 0xF gives near-white. The 4 bpp expander emits each 32-bit word's
  nibbles in the order 1,2,3,4,5,6,7,0: store pixel `col` in nibble `(col & ~7) | ((col + 1) & 7)`.
- **Blink and cursor as an output-only overlay** (blank words in the line buffer, never touch the
  framebuffer) keeps the per-line IRQ trivially short.

## Writing flash while the video runs

- **A flash erase/program needs a quiet bus.** `flash_safe_execute` was unusable (its multicore
  lockout enables an IRQ on Core 1 that kills the video). What works: Core 1 disables IRQs,
  **aborts the video (and audio) DMA**, parks in a RAM-resident spin; Core 0 erases/programs; then
  the video pipeline is restarted with a **full** HSTX re-init (just toggling the enable bit
  re-locked badly). DMA traffic during an erase corrupted the write.
- **RP2350 erratum E5:** aborting a pair of **chained** DMA channels can re-trigger the chain. Clear
  `EN` on both channels before the abort, set it back when restarting. Missing this made every
  floppy SAVE a 4–10 s black screen once a second DMA user (sound) was added.
- **Skip unchanged writes:** ABCDOS often rewrites a sector unchanged; comparing first removed most
  flash writes (and their screen blinks).
- **Don't defer the writes to "later".** Coalescing them worked, but a flash erase freezes Core 0
  (the Z80) for ~50 ms, and doing that while BASIC waits for a key corrupted its input state. Writing
  immediately, inside the DOS call, never did.

## Sound

- **No audio interrupt on Core 1** — it collided with the video IRQ during flash writes. Polling the
  DMA completion flags once per frame is enough with ~46 ms blocks.
- **Use a DMA read ring** (block size = ring size): a late refill then repeats the old block
  instead of streaming whatever RAM follows it.
- **Start the I²S late** (a few seconds after boot): started while the video was still coming up,
  the amp produced static. Hold the amp's pins low until then.

## The ABC80 itself

- The keyboard is **interrupt-driven**: the ROM runs in IM 2 with `I = 0` and the PIO supplies
  vector **0x34** (keyboard ISR at 0x031E). Without that interrupt, Ctrl+C break and the clock are
  dead. Raise it **once per key**, not every frame: the ISR leaves the key at 0xFDF5 until it is used.
- **Port 0x38** holds the last key code in bits 0–6, also after the key is released. Bit 7 is the
  strobe, high for as long as the key is held. Games poll this with `INP(56)`; show a key only as a
  short pulse and they miss most presses. While bit 7 is high the ROM repeats the key itself, timed
  by a counting loop, so an emulator that runs too fast must hold that back.
- **Run it at the original speed.** Games and music depend on it. Here Core 0 counts the Z80's clock
  cycles and waits on its own cycle counter (DWT), which causes no bus traffic and so does not touch
  the video. Check the cycle counts first: block moves (`LDIR`) take 21 cycles **per byte**.
- The **50 Hz NMI** drives the real-time clock. Z80 emulators take note: **`RETN` must restore
  IFF1 from IFF2**, or the first NMI disables the maskable interrupt for good.
- The ABC80 floppy is **not** dumb sectors: the DOS ROM drives an intelligent controller over the
  ABC bus with a command protocol. Three status bits mattered: bit 7 (ready / command accepted),
  bit 3 (transfer OK — also in idle) and bit 0 (per-byte handshake).
- Disk images from the abc80.net archive are in **physical** sector order (interleave 7).
- **V24 needs the PIO's port A strobe:** V24 drivers use port A in strobe mode as a 7.8 kHz bit
  clock (the strobe is a video-line signal on the real board), and they set the PIO up with `OTIR`
  — make sure your Z80 core has the block I/O instructions.
