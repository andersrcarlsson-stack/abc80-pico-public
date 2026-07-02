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
// Each unit is a Drive in the table below: DR0: is a writable in-RAM image (M3
// will persist it to flash); a read-only drive (e.g. DR1: games) points straight
// at a flash (.rodata) image -- zero RAM cost -- and write-protects on SAVE. The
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

uint8_t image0[MO_SECTORS * SEC_BYTES];  // DR0: writable system disk, in RAM

// Per-unit backing. `read` is where sector reads come from (RAM or flash);
// `write` is where writes go (RAM) -- nullptr means read-only / write-protected.
struct Drive {
    const uint8_t* read  = nullptr;      // nullptr = no media ("not ready")
    uint8_t*       write = nullptr;      // nullptr = read-only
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

// --- M3: flash persistence (manual Core-1 park) ------------------------------
// DR0:'s 160 KB RAM image is backed by a region of the Pico's 4 MB flash so SAVEs
// survive power-off. Layout at the 2 MB mark (firmware is ~400 KB, well clear):
// [4 KB metadata][160 KB image]. On boot we load from flash if its metadata match
// the current embedded ("factory") disk; otherwise load the embedded disk and
// re-init flash on the first write. Each DR0: sector write flushes its 4 KB flash
// region.
//
// flash_safe_execute is UNUSABLE here: its multicore lockout enables the SIO FIFO
// IRQ on Core 1, which kills the HSTX/DVI pipeline. Instead we PARK Core 1 by hand:
// Core 0 raises g_flash_req and waits until Core 1 (in its video background task,
// disk_flash_core1_park) acknowledges by spinning in a RAM-resident loop; only then
// does Core 0 disable its own IRQs and run the RAM-resident flash erase/program.
// Throughout, Core 1's DVI scanline IRQ keeps running from RAM (now flash-free, see
// display_scanline_callback), so video stays locked -- the write is glitch-free.
constexpr uint32_t FLASH_DISK_OFFSET = 2u * 1024 * 1024;              // 2 MB into flash
constexpr uint32_t FLASH_META_OFFSET = FLASH_DISK_OFFSET;            // 4 KB metadata sector
constexpr uint32_t FLASH_IMG_OFFSET  = FLASH_DISK_OFFSET + FLASH_SECTOR_SIZE;
constexpr uint32_t DISK_MAGIC        = 0x38434243u;                  // metadata tag; bump to
                                       // invalidate a stale/corrupt persisted region (forces re-init)
constexpr unsigned SEC_PER_FSECTOR   = FLASH_SECTOR_SIZE / SEC_BYTES; // 16 sectors / 4 KB

uint32_t g_emb_sum        = 0;     // FNV-1a checksum of the embedded factory image
bool     flash_needs_init = false; // flash has no valid copy of THIS factory disk yet
bool     persist_enabled  = false; // gate: only persist writes AFTER the ROM boot phase
                                   // (the DOS writes DR0: during boot -- must not flash then)

volatile bool g_flash_req    = false; // Core 0 -> Core 1: park (off flash) now
volatile bool g_flash_parked = false; // Core 1 -> Core 0: parked in RAM, flash is yours

uint32_t embedded_checksum() {
    uint32_t s = 2166136261u;
#ifdef HAVE_DISK_IMAGE
    const uint8_t* p = embedded_disk_image.data();
    for (unsigned i = 0; i < sizeof image0; i++) s = (s ^ p[i]) * 16777619u;
#endif
    return s;
}

// These run on Core 0 with its IRQs off AND Core 1 parked, while the bootrom flash
// routines disable XIP -- so they MUST be RAM-resident and touch only RAM globals.
void __not_in_flash_func(do_flash_init)(uint32_t emb_sum) {
    flash_range_erase(FLASH_META_OFFSET, FLASH_SECTOR_SIZE + (uint32_t)sizeof image0);
    flash_range_program(FLASH_IMG_OFFSET, image0, (uint32_t)sizeof image0);
    uint8_t page[FLASH_PAGE_SIZE];
    for (unsigned i = 0; i < FLASH_PAGE_SIZE; i++) page[i] = 0xFF;
    const uint32_t hdr[3] = { DISK_MAGIC, (uint32_t)sizeof image0, emb_sum };
    const uint8_t* h = (const uint8_t*)hdr;
    for (unsigned i = 0; i < sizeof hdr; i++) page[i] = h[i];
    flash_range_program(FLASH_META_OFFSET, page, FLASH_PAGE_SIZE);
}

void __not_in_flash_func(do_flash_flush)(uint32_t byte_off) { // 4 KB-aligned within image
    flash_range_erase(FLASH_IMG_OFFSET + byte_off, FLASH_SECTOR_SIZE);
    flash_range_program(FLASH_IMG_OFFSET + byte_off, image0 + byte_off, FLASH_SECTOR_SIZE);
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

// Persist a just-written DR0: physical sector by flushing its 4 KB flash region.
// Gated to post-boot (the DOS writes DR0: during its boot scan -- persisting then
// would run a flash op mid-boot and hang). The whole-image populate is done once at
// boot by disk_flash_boot_init(), so here we only ever flush a single 4 KB region.
void disk_persist(unsigned phys_sec) {
    if (!persist_enabled) return;
    run_parked(do_flash_flush, (phys_sec / SEC_PER_FSECTOR) * FLASH_SECTOR_SIZE);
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
        if (present(unit) && drives[unit].write && sec < MO_SECTORS) {
            unsigned psec = phys_sector(sec);
            memcpy(drives[unit].write + psec * SEC_BYTES, b, SEC_BYTES);
            if (drives[unit].write == image0) disk_persist(psec); // M3: back DR0: with flash
        } else { status = 0x80; aux_status = 0x40; wprot_err = true; } // read-only -> write protect
        k[0] &= ~0x08;
    }
    state = K0;
}

void reset_state() {
    state = K0; status = aux_status = 0; in_ptr = -1; out_ptr = 0; notready_ctr = 4; wprot_err = false;
}

} // namespace

// Mount the disks at boot. DR0: is copied into RAM (writable; SAVE modifies the
// RAM copy, lost on reset until M3 backs it with flash). DR1:, if its header is
// present, is mounted read-only directly from flash (.rodata) -- no RAM copy.
// A unit with no header stays absent and reports "not ready".
void disk_init_image() {
#ifdef HAVE_DISK_IMAGE
    g_emb_sum = embedded_checksum();
    // Boot from the flash-persisted image only if its metadata match THIS embedded
    // (factory) disk; otherwise (first boot, or the embedded disk was swapped) load
    // the factory image and mark flash for re-init (done in disk_flash_boot_init,
    // before Core 1 starts).
    const uint32_t* meta = (const uint32_t*)(XIP_BASE + FLASH_META_OFFSET);
    if (meta[0] == DISK_MAGIC && meta[1] == (uint32_t)sizeof image0 && meta[2] == g_emb_sum) {
        memcpy(image0, (const uint8_t*)(XIP_BASE + FLASH_IMG_OFFSET), sizeof image0);
    } else {
        memcpy(image0, embedded_disk_image.data(), sizeof image0);
        flash_needs_init = true;
    }
    drives[0] = { image0, image0 };                     // DR0: writable system disk
#endif
#ifdef HAVE_DISK_DR1
    drives[1] = { embedded_disk_dr1.data(), nullptr };  // DR1: read-only (e.g. games)
#endif
}

// Call ONCE from main() BEFORE multicore_launch_core1 (no video running yet). If flash
// has no valid copy of the current factory disk, write the whole RAM image to flash now
// -- directly on Core 0, no park needed since Core 1/DVI hasn't started. Cold boot or
// disk-swap only (~1-2 s, one time); afterwards boot loads straight from flash.
void disk_flash_boot_init() {
    if (!flash_needs_init) return;
    uint32_t save = save_and_disable_interrupts();
    do_flash_init(g_emb_sum);
    restore_interrupts(save);
    flash_needs_init = false;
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
void __not_in_flash_func(disk_flash_core1_park)() {
    if (!g_flash_req) return;
    uint32_t save = save_and_disable_interrupts(); // IRQs off (XIP still up here)
    video_output_pause();                          // abort DMA + disable HSTX -> quiet bus
    g_flash_parked = true;                         // -> Core 0 may now disable XIP and write
    __sync_synchronize();
    while (g_flash_req) __asm volatile("" ::: "memory"); // RAM spin; bus is quiet
    __sync_synchronize();
    g_flash_parked = false;
    video_output_resync();                         // restart DMA + HSTX (XIP restored by now)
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
