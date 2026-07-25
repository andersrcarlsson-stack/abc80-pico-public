# probe-usb-keyboard — uf2 #2 for the ABC80-Pico spare Pico

Turns the **spare Pico 2 W** (normally the SWD debug probe) into a **USB-HID
keyboard → UART adapter**: plug a real USB keyboard into it, and it emits the
**exact byte stream the laptop terminal sends today** into the ABC80 target's
UART0 RX. The target (`abc80-pico`) needs **zero changes** — its
`keyboard_vblank_poll` already decodes that stream.

The spare time-shares two firmware images, swapped by BOOTSEL:
- **uf2 #1** = `debugprobe_on_pico2.uf2` — SWD debug probe (flash/debug the target).
  Kept in [`prebuilt/`](prebuilt/) (upstream Raspberry Pi debugprobe v2.3.1, BSD-3).
- **uf2 #2** = *this* — keyboard adapter (day-to-day input, laptop absent).

## Wiring (reuses the existing debug-probe wiring)
| Spare Pico 2 W | → | Target Pico 2 |
|---|---|---|
| GP4 (UART1 TX) | → | GP1 (UART0 RX) — keystrokes to the ABC80 |
| GND | ↔ | GND (shared with the external +5 V supply) |

The probe already uses **GP4 as its UART TX** to the target, so **no re-wiring** —
just reflash the spare. UART is **115200 8N1** (matches the target's stdio).

### Power (laptop is gone in keyboard mode)
Feed external **+5 V through a Schottky diode** (anode → +5 V, cathode → VBUS) to
**both** the spare's VBUS *and* the target's VBUS; tie all grounds. The diode lets
the laptop win when it's plugged in (probe mode) and lets the bench supply source
5 V out the spare's USB port to the keyboard when it isn't (keyboard mode) — no
switch, no contention. Remove the old `probe-VBUS → target-VSYS` jumper (the bench
rail now powers the target directly). A 5 V / 2 A supply is ample.

## Build
```sh
export PICO_SDK_PATH=/path/to/pico-sdk
mkdir build && cd build
cmake -DPICO_BOARD=pico2_w .. && make -j$(nproc)
# -> build/probe_usb_keyboard.uf2   (RP2350, ~25 KB)
```

## Flash
Hold **BOOTSEL** on the spare, plug it into the laptop, drag
`build/probe_usb_keyboard.uf2` onto the `RP2350` drive. To go back to probing the
target, flash `debugprobe_on_pico2.uf2` the same way.

## Layout / behaviour
- **Swedish (sv_SE), UTF-8** — reproduces what a `sv_SE.UTF-8` terminal sends:
  `å ä ö ü é` → 2-byte UTF-8 (target maps to the ABC80 codes); `¤` = Shift+4.
- Enter → CR (0x0D); Backspace → DEL (0x7F, target → 0x08); Tab → 0x09 (ABC80
  forward-arrow); **Ctrl+C → 0x03 (break)**, Ctrl+A..Z → 0x01..0x1A.
- AltGr punctuation (`@ $ { } [ ] \ |`), CapsLock, and dead keys (´ ` ¨ ^ ~,
  composing e.g. `´`+`e` → é, `¨`+`u` → ü). Typematic auto-repeat (~400 ms / 45 ms).

## Status
**Working on hardware.** Native RP2350 USB host + boot-protocol HID enumerated a
plain USB keyboard directly (no PIO-USB needed); Swedish characters, Tab =
forward-arrow, Ctrl+C break, and smooth typematic repeat all confirmed driving a
real ABC80. If a particular keyboard won't enumerate on the native port, the
fallback is Pico-PIO-USB on a second pair of pins.

**BOOTSEL gotcha:** if the board is kept powered by an always-on external supply,
plugging USB won't cause the power-on reset BOOTSEL needs — fully unpower first,
then hold BOOTSEL and plug USB (or briefly short RUN / pin 30 to GND).

## Files
- `src/main.c` — UART1/GP4 + TinyUSB host init + main loop.
- `src/hid_app.c` — HID boot-report parsing, modifiers, dead keys, typematic.
- `src/keymap_se.h` — the Swedish layout tables + accent composition.
- `src/tusb_config.h` — host stack config (HID, no hub, native port 0).
