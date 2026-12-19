# Virtual floppy (ABCDOS)

The ABC80 talked to its floppy drives over the ABC bus through an *intelligent* disk controller.
The Pico emulates that controller, so the **real ABCDOS ROM** runs the file system unchanged and
`SAVE`, `LOAD`, `RUN LIB` etc. work from the BASIC prompt exactly as on the original. The disks
live in the Pico's flash and **survive power-off**.

## Drives

| Drive | What | Mode |
|---|---|---|
| `DR0:` | your ABCDOS system disk (built into the firmware, copied to flash on first boot) | read/write |
| `DR1:` | an optional second disk built into the firmware (e.g. games) | read-only |
| `DR2:`, `DR3:` | empty formatted disks, created on first boot | read/write |
| `DR4:` | — | "not ready" |

Each disk is 160 KB (ABC830 `mo` format: 40 tracks × 16 sectors × 256 bytes).
A `SAVE` to `DR1:` gives a clean `HARDWARE WRITE PROTECT`.

## Using it

```
NEW
10 PRINT "HELLO"
SAVE DR2:HELLO
NEW
LOAD DR2:HELLO
LIST
```
- `RUN DR2:NAME` loads and runs.
- `RUN LIB` lists a disk's files (it asks for options; `D`, then the drive number, e.g. `2`).
- **Delete:** `KILL "DR2:NAME.BAC"` — the quotes **and** the `.BAC` extension are required;
  without them `KILL` silently does nothing.
- **Protection:** `RUN WPROT`, then the drive *number* (`2`, not `DR2:`), the name without extension,
  and `W` (write-protect), `D` (delete-protect) or `X` (remove). Answer in **capitals**.
- `BYE` starts the stand-alone Disk System; there you type the name of a `.ABS` program on the disk
  (e.g. `MAP`, `COPY DR0:A.BAC DR2:B.BAC`); `$BAS` (`¤BAS` on the keyboard) returns to BASIC.
  `DOSGEN` (formatting) is not supported and not needed: `DR2:`/`DR3:` come formatted.

During each `SAVE` the picture blanks for a moment and the sound has a short break: the flash write
needs a quiet bus, so the video and sound DMA are paused for it. **Never power off or reset during a
SAVE.**

## Bring your own disk images

The ABCDOS disks are third-party and not in this repo. You need a **160 KB `mo`-format `.img`**
(exactly 163 840 bytes, in physical sector order — the format of the images in the abc80.net
archive) that matches **your ABCDOS ROM version**. Turn it into a header and rebuild:

```
python3 tools/img2header.py system.img embedded_disk_image src/embedded_disk_image.h "DR0: system disk"
python3 tools/img2header.py games.img  embedded_disk_dr1   src/embedded_disk_dr1.h   "DR1: games"   # optional
```

Without `src/embedded_disk_image.h` the firmware still builds and runs, but with **no floppy drives
at all** (CMake prints a warning). Without `embedded_disk_dr1.h`, `DR1:` is just "not ready".

**Changing the DR0: image later:** the firmware notices that the built-in disk changed and copies
the new one into flash on the next boot — this **replaces** what was saved on `DR0:`. `DR2:` and
`DR3:` are kept.

## Flash layout (for the curious)

Each writable drive is a flash region `[4 KB metadata][160 KB image]`: `DR0:` at 2 MB, `DR2:` at
2 MB + 256 KB, `DR3:` at 2 MB + 512 KB. Reads come straight from flash; a SAVE rewrites the 4 KB
(one track) it touches, and unchanged sectors are not rewritten. With an SWD probe you can back a
drive up, e.g. `DR2:`:
```
openocd -f interface/cmsis-dap.cfg -f target/rp2350.cfg -c "adapter speed 5000" \
  -c "init; halt; dump_image dr2.bin 0x10240000 167936; reset run; exit"
```
(only while the machine is idle at the prompt — never during a SAVE).
