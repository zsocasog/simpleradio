#pragma once

// Forced include for LovyanGFX 1.3.1's lgfx_tjpgd.c only. Its guarded header
// defines JD_BAYER unconditionally, so a compiler -D would be overwritten.
#include "../config/hardware_config.h"
#include <lgfx/utility/lgfx_tjpgd.h>

// The decoder's 4x4 pattern has unequal column means. Sampling that pattern
// at thumbnail size and then enlarging to the player size creates dark bands
// even on a flat JPEG. Keep the source luma through the RGB565 conversion.
#if DISPLAY_DRIVER == DISPLAY_ST7796
#undef JD_BAYER
#define JD_BAYER 0
#endif
