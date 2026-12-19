#include "disk_controller.h"
#include <cstring>
#include "hardware/flash.h"  // flash_range_erase/program, FLASH_SECTOR_SIZE/PAGE_SIZE
#include "hardware/sync.h"   // save_and_disable_interrupts / restore_interrupts
#include "hardware/regs/addressmap.h" // XIP_BASE
#include "pico_hdmi/video_output.h"   // video_output_pause / _resync (quiet-bus SAVE)

// Disk images are large (160 KB) generated headers kept out of git (swappable
// test data; make them with tools/img2header.py). DR0: is the writable system
// disk; DR1: is an optional read-only disk read straight from flash. Absent
// headers -> that drive reports "not ready".
#if __has_include("embedded_disk_image.h")
#include "embedded_disk_image.h"
#define HAVE_DISK_IMAGE 1
#endif
#if __has_include("embedded_disk_dr1.h")
#include "embedded_disk_dr1.h"
#define HAVE_DISK_DR1 1
#endif

// ABC80 floppy controller (ABC-bus), modelled on abc80sim src/disk.c but with the
// status-bit semantics the real ABCDOS80 ROM (at 0x6000) actually requires -- see
// docs/floppy-protocol-re.md for the full reverse-engineering.
//
// The DOS selects drive type "mo" (sel 0x2D): 40 trk * 1 side * 16 sec = 640
// sectors of 256 B = 160 KB. BASIC's DRn: maps to controller UNIT n (k[1] & 7).
// Each unit is a Drive in the table below. Every image lives in flash, none in RAM:
// DR0:/DR2:/DR3: are writable flash regions (see "Flash-backed writable drives");
// DR1: points at a read-only .rodata image and write-protects on SAVE. The
// ABCDOS ROM builds the filesystem (directory, allocation) on the raw sectors.
//
// Protocol: OUT 1 selects the device. A command is 4 bytes written to port 0
// (k[0..3]); k[0] bits = 0x01 read-sector->buf, 0x02 buf->host (download),
// 0x04 host->buf (upload), 0x08 write-buf->sector. k[1] = unit|buffer(bits 6-7),
// k[2..3] = sector address. IN 0 = data byte / aux-status; IN 1 = status. OUT 2 =
// "start/prepare new command" strobe (issued before the k bytes); OUT 4 = reset.
//
// Status byte (IN 1): bit0 (0x01) per-byte handshake (always ready here); bit3
// (0x08) "ready / transfer-OK" -- gates the ROM's 256-byte bulk read/write loop
// (routine 6106) AND signals write-completion (routine 609F); bit7 (0x80)
// "ready / command-accepted" -- the ROM spins on it (60D7/60F1) before a transfer.

namespace {

constexpr unsigned SEC_BYTES   = 256;
constexpr unsigned MO_SECTORS  = 40u * 1u * 16u; // 640
constexpr unsigned SECPERCLUST = 1;

constexpr unsigned NDRIVES = 8;          // controller units 0..7 (k[1] & 7)

constexpr uint32_t DISK_BYTES = MO_SECTORS * SEC_BYTES; // 160 KB

// Per-unit backing. Every drive is read straight from flash (XIP) -- there are NO RAM
// disk images (DR0: had one until 2026-11-12; moving it freed 160 KB).
struct Drive {
    const uint8_t* read  = nullptr;      // nullptr = no media ("not ready")
    uint32_t       flash_img = 0;        // != 0: WRITABLE -- a write does a 4 KB read-modify-
                                         // write at this flash offset. 0 = read-only (DR1:).
};
Drive drives[NDRIVES];                   // filled by disk_init_image()

inline bool present(unsigned unit) { return unit < NDRIVES && drives[unit].read; }

enum State { K0, K1, K2, K3, UPLOAD, DOWNLOAD };

int8_t  cur_sel  = -1;
State   state     = K0;
uint8_t k[4]      = {0, 0, 0, 0};
uint8_t buf[4][SEC_BYTES];
int     in_ptr    = -1;  // >=0 while downloading buf to host
int     out_ptr   = 0;   // write pointer while uploading host->buf
int     status     = 0;
int     aux_status = 0;
int     notready_ctr = 0; // controller reports "not ready" a few polls after reset
bool    wprot_err  = false; // last write was rejected (read-only) -> report write-protect

inline bool is_disk_sel(int s) { return s == 36 || s == 44 || s == 45 || s == 46; }

// Sector address from k[2],k[3] (non-"new" addressing, secperclust=1 for mo).
inline unsigned cur_sector() {
    return (((unsigned)k[2] << 3) + (k[3] >> 5)) * SECPERCLUST + (k[3] & 31);
}

// Logical -> physical sector mapping (sector interleave within each 16-sector
// track), per abc80sim's mo parameters ilfac=7, ilmsk=15. The abc80.net .img files
// are stored in PHYSICAL order, so a logical sector must be de-interleaved before
// indexing the image. (Track-boundary sectors like 16 map to themselves.)
constexpr unsigned IL_FAC = 7, IL_MASK = 15;
inline unsigned phys_sector(unsigned s) {
    return (s & ~IL_MASK) | ((s * IL_FAC) & IL_MASK);
}

// --- Flash-backed writable drives (manual Core-1 park) ------------------------
// DR0:, DR2:, DR3: each own a [4 KB metadata][160 KB image] region of the 4 MB flash,
// at the 2 MB mark in 256 KB strides (firmware is ~600 KB, well clear). Reads come
// straight from XIP; a sector write copies its 4 KB flash sector into `fscratch`,
// patches the 256 B and erases+programs it. SAVEs therefore survive power-off.
//   DR0: metadata = [DISK_MAGIC][size][checksum of the embedded factory disk]: seeded as
//        a COPY of the factory disk, and re-seeded if the factory disk changes. Same
//        layout as the old RAM-backed M3 region, so existing DR0: contents carry over.
//        (tools/backup-disk.sh depends on this layout.)
//   DR2:/DR3: [FLASH_DRIVE_MAGIC][size][-]: seeded EMPTY, never re-seeded automatically.
//
// flash_safe_execute is UNUSABLE here: its multicore lockout enables the SIO FIFO
// IRQ on Core 1, which kills the HSTX/DVI pipeline. Instead we PARK Core 1 by hand:
// Core 0 raises g_flash_req and waits until Core 1 (in its video background task,
// disk_flash_core1_park) acknowledges by spinning in a RAM-resident loop; only then
// does Core 0 disable its own IRQs and run the flash erase/program.
constexpr uint32_t FLASH_DISK_OFFSET = 2u * 1024 * 1024;              // 2 MB into flash
constexpr uint32_t DISK_MAGIC        = 0x38434243u; // DR0: tag; bump to force a re-seed from the factory disk
constexpr uint32_t FLASH_DRIVE_MAGIC = 0x43444243u; // DR2:/DR3: tag; bump to re-seed them empty
                                     // (history: 0x46.. factory copy, 0x45.. bad empty dir, 0x44.. system label)
constexpr unsigned SEC_PER_FSECTOR   = FLASH_SECTOR_SIZE / SEC_BYTES; // 16 sectors / 4 KB

struct FlashDrive { unsigned unit; uint32_t meta_off; uint32_t magic; bool factory; };
constexpr FlashDrive FLASH_DRIVES[] = {
    { 0, FLASH_DISK_OFFSET + 0u * 0x40000u, DISK_MAGIC,        true  }, // DR0: system disk
    { 2, FLASH_DISK_OFFSET + 1u * 0x40000u, FLASH_DRIVE_MAGIC, false }, // DR2: empty
    { 3, FLASH_DISK_OFFSET + 2u * 0x40000u, FLASH_DRIVE_MAGIC, false }, // DR3: empty
};
constexpr unsigned N_FLASH_DRIVES = sizeof FLASH_DRIVES / sizeof FLASH_DRIVES[0];
uint8_t  fscratch[FLASH_SECTOR_SIZE];               // RMW buffer (Core 0 only)
bool     fdrive_needs_init[N_FLASH_DRIVES] = {};

uint32_t g_emb_sum        = 0;     // FNV-1a checksum of the embedded factory image
bool     persist_enabled  = false; // gate: writes before the end of the ROM boot phase are
                                   // DROPPED (no park mid-boot). Verified harmless in the host
                                   // harness: the only boot write is DR0:'s free map, unchanged.

volatile bool g_flash_req    = false; // Core 0 -> Core 1: park (off flash) now
volatile bool g_flash_parked = false; // Core 1 -> Core 0: parked in RAM, flash is yours

uint32_t embedded_checksum() {
    uint32_t s = 2166136261u;
#ifdef HAVE_DISK_IMAGE
    const uint8_t* p = embedded_disk_image.data();
    for (unsigned i = 0; i < DISK_BYTES; i++) s = (s ^ p[i]) * 16777619u;
#endif
    return s;
}

// Write the 4 KB fscratch buffer to flash offset `off` (4 KB aligned).
void __not_in_flash_func(do_flash_scratch)(uint32_t off) {
    flash_range_erase(off, FLASH_SECTOR_SIZE);
    flash_range_program(off, fscratch, FLASH_SECTOR_SIZE);
}

// Contents of logical sector `ls` of an EMPTY ABCDOS "mo" disk, read off the factory
// disk006 layout (2026-11-12, by diffing a SAVE on DR2:):
//   0-5    label + reserved   -> kept from the factory disk
//   6      free-space map     -> bit per sector, MSB first, 1 = used. Empty = sectors
//                                0-23 used; bytes 0x50-0xEE 0xFF (past the 640 sectors);
//                                0xEF-0xF6 = entry count of directory sectors 16-23
//                                (1 = just the leading null entry)
//   7      (unused copy)      -> the factory disk already holds exactly the empty map here
//   8-23   directory          -> 16-byte entries: [addr hi][addr lo | protect bits][0 0]
//                                [8+3 name][FF]. The DOS uses 16-23 (8-15 is a stale
//                                copy). Empty = a zero leading entry, then FREE SLOTS
//                                MUST BE 0xFF -- all-zero slots give "FILE SPACE FULL"
//                                (found with a host harness, 2026-11-12)
//   24-    file data          -> zero
void empty_sector(unsigned ls, const uint8_t* factory_logical_src, uint8_t* out) {
    memset(out, 0, SEC_BYTES);
    if (ls < 6) {
        memcpy(out, factory_logical_src, SEC_BYTES);
        if (ls == 0) {                       // volume label: CR-terminated text at 0x87
            memset(out + 0x87, 0xFF, 0xA8 - 0x87);           // (factory: "SYSTEMSKIVA ...")
            out[0x87] = 0x0D;                // -> empty label
        }
        return;
    }
    if (ls == 6 || ls == 7) {
        out[0] = out[1] = out[2] = 0xFF;                    // sectors 0-23 in use
        memset(out + 0x50, 0xFF, 0xEF - 0x50);
        memset(out + 0xEF, 0x01, 8);
    } else if (ls >= 8 && ls < 24) {
        memset(out + 16, 0xFF, SEC_BYTES - 16);             // leading null entry + free slots
    }
}

// Seed a drive region: a copy of the embedded factory disk (DR0:) or an EMPTY formatted
// disk (DR2:/DR3:), then its metadata. Boot-time only (before Core 1 starts); streams
// through fscratch, since the factory image is itself in flash and XIP is off while
// programming. One 4 KB flash sector = one 16-sector track, built in PHYSICAL order.
void seed_flash_drive(const FlashDrive& f, uint32_t emb_sum) {
#ifdef HAVE_DISK_IMAGE
    const uint8_t* src = embedded_disk_image.data();
    for (uint32_t o = 0; o < DISK_BYTES; o += FLASH_SECTOR_SIZE) {
        if (f.factory) {
            memcpy(fscratch, src + o, FLASH_SECTOR_SIZE);
        } else {
            unsigned track0 = o / SEC_BYTES;                 // first logical sector of track
            for (unsigned ls = track0; ls < track0 + SEC_PER_FSECTOR; ls++) {
                unsigned ps = phys_sector(ls);
                empty_sector(ls, src + ps * SEC_BYTES, fscratch + (ps - track0) * SEC_BYTES);
            }
        }
        uint32_t save = save_and_disable_interrupts();
        do_flash_scratch(f.meta_off + FLASH_SECTOR_SIZE + o);
        restore_interrupts(save);
    }
    memset(fscratch, 0xFF, FLASH_SECTOR_SIZE);
    const uint32_t hdr[3] = { f.magic, DISK_BYTES, emb_sum };
    memcpy(fscratch, hdr, sizeof hdr);
    uint32_t save = save_and_disable_interrupts();
    do_flash_scratch(f.meta_off); // metadata LAST: a power cut mid-seed re-seeds next boot
    restore_interrupts(save);
#endif
}

// Core 0: park Core 1, disable local IRQs, run a RAM-resident flash op, release.
void run_parked(void (*fn)(uint32_t), uint32_t arg) {
    g_flash_req = true;
    __sync_synchronize();
    while (!g_flash_parked) __asm volatile("" ::: "memory"); // wait: Core 1 off flash
    uint32_t save = save_and_disable_interrupts();
    fn(arg);                                                 // erase + program (RAM/bootrom)
    restore_interrupts(save);
    __sync_synchronize();
    g_flash_req = false;
    while (g_flash_parked) __asm volatile("" ::: "memory");  // wait: Core 1 resumed
}

void do_next_command() {
    unsigned unit = k[1] & 7;
    uint8_t* b    = buf[k[1] >> 6];

    if (k[0] & 0x01) { // READ SECTOR -> buf
        unsigned sec = cur_sector();
        if (present(unit) && sec < MO_SECTORS) memcpy(b, drives[unit].read + phys_sector(sec) * SEC_BYTES, SEC_BYTES);
        else                                   memset(b, 0, SEC_BYTES);
        k[0] &= ~0x01;
    }
    if (k[0] & 0x02) { // SECTOR TO HOST (download)
        in_ptr = 0; state = DOWNLOAD; k[0] &= ~0x02; return;
    }
    if (k[0] & 0x04) { // SECTOR FROM HOST (upload)
        state = UPLOAD; out_ptr = 0; k[0] &= ~0x04; return;
    }
    if (k[0] & 0x08) { // WRITE SECTOR <- buf
        unsigned sec = cur_sector();
        if (present(unit) && drives[unit].flash_img && sec < MO_SECTORS) {
            // Copy the 4 KB flash sector holding psec into scratch (XIP still up here),
            // patch the 256 B, then erase+program it with Core 1 parked. Before the boot
            // phase ends the write is dropped (no park during the ROM's boot scan).
            unsigned psec = phys_sector(sec);
            // Skip an unchanged rewrite (no flash write -> no screen blink). The DOS does
            // this a lot, e.g. the directory on the first LOAD after a SAVE.
            if (persist_enabled && memcmp(drives[unit].read + psec * SEC_BYTES, b, SEC_BYTES) != 0) {
                uint32_t fsec = (psec / SEC_PER_FSECTOR) * FLASH_SECTOR_SIZE;
                memcpy(fscratch, drives[unit].read + fsec, FLASH_SECTOR_SIZE);
                memcpy(fscratch + (psec % SEC_PER_FSECTOR) * SEC_BYTES, b, SEC_BYTES);
                run_parked(do_flash_scratch, drives[unit].flash_img + fsec);
            }
        } else { status = 0x80; aux_status = 0x40; wprot_err = true; } // read-only -> write protect
        k[0] &= ~0x08;
    }
    state = K0;
}

void reset_state() {
    state = K0; status = aux_status = 0; in_ptr = -1; out_ptr = 0; notready_ctr = 4; wprot_err = false;
}

} // namespace

// Mount the disks at boot. Writable drives (DR0:, DR2:, DR3:) are read straight from
// their flash regions; one whose metadata don't match is seeded by disk_flash_boot_init
// (before Core 1 starts). DR1:, if its header is present, is mounted read-only from the
// firmware's own .rodata. A unit with no image stays absent and reports "not ready".
void disk_init_image() {
#ifdef HAVE_DISK_IMAGE
    g_emb_sum = embedded_checksum();
    for (unsigned i = 0; i < N_FLASH_DRIVES; i++) {
        const FlashDrive& f = FLASH_DRIVES[i];
        const uint32_t* m = (const uint32_t*)(XIP_BASE + f.meta_off);
        bool ok = m[0] == f.magic && m[1] == DISK_BYTES && (!f.factory || m[2] == g_emb_sum);
        fdrive_needs_init[i] = !ok;
        uint32_t img = f.meta_off + FLASH_SECTOR_SIZE;
        drives[f.unit] = { (const uint8_t*)(XIP_BASE + img), img };
    }
#endif
#ifdef HAVE_DISK_DR1
    drives[1] = { embedded_disk_dr1.data(), 0 };        // DR1: read-only (e.g. games)
#endif
}

// Call ONCE from main() BEFORE multicore_launch_core1 (no video running yet). Seeds any
// drive region whose metadata were invalid -- directly on Core 0, no park needed since
// Core 1/DVI hasn't started. First boot / factory-disk swap only (a few seconds, once).
void disk_flash_boot_init() {
    for (unsigned i = 0; i < N_FLASH_DRIVES; i++)
        if (fdrive_needs_init[i]) { seed_flash_drive(FLASH_DRIVES[i], g_emb_sum); fdrive_needs_init[i] = false; }
}

// Call from main() AFTER the ROM boot phase. Until then, DR0: writes (incl. the DOS's
// boot-scan writes) modify only the RAM image; after, a SAVE also flushes to flash.
void disk_enable_persist() { persist_enabled = true; }

// Called every iteration of Core 1's video loop (background task). Returns instantly
// unless Core 0 has requested a flash write, in which case Core 1 parks here in this
// RAM-resident spin until Core 0 finishes the erase/program.
//
// A flash erase/program needs a QUIET bus: on RP2350, concurrent DMA traffic during a
// flash op corrupts the write and can fault (the boot-time populate works precisely
// because no DMA/IRQ is running yet). So before parking, Core 1 disables its interrupts
// AND aborts the video DMA (video_output_pause) -- now the write runs under boot-like
// conditions. Core 1 then spins in this RAM-resident loop (no flash, no DMA, no IRQ)
// until Core 0 finishes, and restarts the pipeline from the start of frame
// (video_output_resync). The screen briefly blanks and re-locks: a short blip per SAVE.
void (*disk_park_hook_pause)()  = nullptr;   // e.g. audio DMA stop/start around the park
void (*disk_park_hook_resume)() = nullptr;

void __not_in_flash_func(disk_flash_core1_park)() {
    if (!g_flash_req) return;
    uint32_t save = save_and_disable_interrupts(); // IRQs off (XIP still up here)
    video_output_pause();                          // abort DMA + disable HSTX -> quiet bus
    if (disk_park_hook_pause) disk_park_hook_pause();   // other DMA too (audio)
    g_flash_parked = true;                         // -> Core 0 may now disable XIP and write
    __sync_synchronize();
    while (g_flash_req) __asm volatile("" ::: "memory"); // RAM spin; bus is quiet
    __sync_synchronize();
    g_flash_parked = false;
    video_output_resync();                         // restart DMA + HSTX (XIP restored by now)
    if (disk_park_hook_resume) disk_park_hook_resume();
    restore_interrupts(save);
}

void disk_select(uint8_t sel) { cur_sel = sel & 0x3f; }

void disk_out(uint8_t port, uint8_t value) {
    if (!is_disk_sel(cur_sel)) return;

    switch (port) {
    case 0:
        switch (state) {
        case K0: case K1: case K2:
            status = aux_status = 0;
            k[state - K0] = value;
            state = (State)(state + 1);
            break;
        case K3: {
            status = aux_status = 0;
            k[3] = value;
            state = K0;
            unsigned unit = k[1] & 7;
            if (!present(unit))                  { status = 0x08; aux_status = 0x80; } // not ready
            else if (cur_sector() >= MO_SECTORS) { status = 0x08; aux_status = 0x10; } // seek error
            else                                 do_next_command();
            break;
        }
        case UPLOAD:
            buf[k[1] >> 6][out_ptr++] = value;
            if (out_ptr >= (int)SEC_BYTES) do_next_command();
            break;
        case DOWNLOAD:
            break;
        }
        break;

    case 2: // start / prepare new command
    case 4: // reset
        reset_state();
        break;

    default:
        break;
    }
}

uint8_t disk_in(uint8_t port) {
    if (!is_disk_sel(cur_sel)) return 0xff;

    switch (port) {
    case 0:
        if (in_ptr >= 0) { // download: stream the buffer to the host
            uint8_t v = buf[k[1] >> 6][in_ptr++];
            if (in_ptr >= (int)SEC_BYTES) { in_ptr = -1; do_next_command(); }
            return v;
        }
        return (uint8_t)aux_status; // else the ROM reads aux-status (WP/not-ready/seek)

    case 1: { // controller status (see header for bit semantics)
        if (notready_ctr) { notready_ctr--; return 0x80; }
        // A rejected (read-only) write must report bit3 CLEAR -- the ROM reads it
        // as "transfer NOT OK", then reads aux-status 0x40 (IN 0) -> write protect.
        // (Sticky until OUT 2/4 resets for the next command.)
        if (wprot_err) return (uint8_t)(0x01 | 0x80); // bit7 accepted, bit3 clear
        // bit7 = ready/command-accepted; bit3 = ready/transfer-OK (gates the ROM's
        // bulk read/write loop and signals write-completion). Report both whenever
        // READY (K0/DOWNLOAD/UPLOAD); bit2 stays clear (the ROM also requires that).
        bool ready = (state == K0 || state == DOWNLOAD || state == UPLOAD);
        return (uint8_t)(0x01 | status | (ready ? 0x88 : 0));
    }

    default:
        return 0xff;
    }
}
