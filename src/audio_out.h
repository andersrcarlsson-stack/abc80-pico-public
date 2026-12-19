// Sound output: SN76477 model streamed by DMA + PIO as I2S to a MAX98357A
// (GP5 BCLK, GP6 LRC, GP7 DIN). See audio_out.cpp.
#pragma once
#include "memory.h"

void audio_out_quiet_pins();                 // first thing in main(): hold the amp's I2S pins low
void audio_out_init(const MemoryBus* bus);   // call from Core 1's background loop
void audio_out_poll();                       // call every background-loop iteration
void audio_out_pause();                      // flash-park hooks (Core 1, IRQs off)
void audio_out_resume();
