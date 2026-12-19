// FW1: the ABC80 key matrix on the single PCB (4 rows x 14 columns, 55 keys).
// See keyboard_matrix.cpp. Works alongside the serial (UART) keyboard.
#pragma once
#include "memory.h"

void keyboard_matrix_init();                      // Core 0, before Core 1 starts
void keyboard_matrix_scan(MemoryBus& bus);        // Core 1, once per video frame
