#pragma once
#include <cstdint>

// ABC80 floppy disk controller (ABC-bus), modelled on abc80sim's disk.c.
// The ABC80 decodes I/O ports 0,1,2,4 (mask 0x17). MemoryBus routes them here:
//   OUT 1        -> disk_select()  (device/drive-type select, low 6 bits)
//   OUT 0,2,4    -> disk_out()     (command bytes / data / reset)
//   IN  0,1      -> disk_in()      (data / aux-status / controller status)
// We emulate the raw-sector block device; the ABCDOS ROM implements the
// ABC-DOS filesystem (directory, allocation) on top of the sectors.

void    disk_init_image();  // load the embedded ABC-DOS system disk into DR0: (call at boot)
void    disk_select(uint8_t sel);
void    disk_out(uint8_t port, uint8_t value);
uint8_t disk_in(uint8_t port);

// Call once per iteration of Core 1's video loop. Returns immediately unless Core 0 is
// doing a floppy flash write (M3 persistence): then Core 1 parks here in RAM until the
// write completes, with IRQs left ON (the per-line DVI IRQ keeps video alive) and only
// the flash-resident vsync callback suspended. RAM-resident -- safe while XIP is off.
void    disk_flash_core1_park();

// M3 flash persistence, both called from main():
void    disk_flash_boot_init(); //  - BEFORE multicore_launch_core1: one-time flash populate
void    disk_enable_persist();  //  - AFTER the ROM boot phase: allow SAVE -> flash

// Optional hooks run inside the Core-1 flash park (IRQs off, RAM-resident callees only):
// stop any other DMA for the quiet-bus window, restart it afterwards.
extern void (*disk_park_hook_pause)();
extern void (*disk_park_hook_resume)();
