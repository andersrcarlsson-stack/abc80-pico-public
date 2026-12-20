// HOT_FUNC(name): put a function in RAM instead of flash (no effect on host builds).
//
// Everything that runs all the time lives in RAM: the Z80 core, the memory bus and Core 1's
// background loop. Both cores share one small cache for flash code. When the hot code was in
// flash, a harmless-looking change could shift it so that the cores kept pushing each other's
// code out (2026-12-20: 76 000 -> 210 000 flash fetches per second at an idle prompt, and the
// monitor lost the picture again and again).
#pragma once
#if __has_include("pico.h")
#include "pico.h"
#define HOT_FUNC(name) __not_in_flash_func(name)
#else
#define HOT_FUNC(name) name
#endif
