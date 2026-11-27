#ifndef BRICK_API_HPP
#define BRICK_API_HPP

#ifdef __cplusplus
extern "C" {
#endif

#include "../../kernel/core/kernel.h"
#include "../../kernel/core/string.h"
#include "../../kernel/gui/gui.h"
#include "../../kernel/drivers/fat.h"
#include "../../kernel/drivers/display.h"

#ifdef __cplusplus
}

namespace BrickOS {
    constexpr u32 COLOR_WHITE       = 0xFFFFFF;
    constexpr u32 COLOR_BLACK       = 0x000000;
    constexpr u32 COLOR_GRAY        = 0xC0C0C0;
    constexpr u32 COLOR_DARK_GRAY   = 0x808080;
    constexpr u32 COLOR_LIGHT_GRAY  = 0xDFDFDF;
    constexpr u32 COLOR_NAVY        = 0x000080;
    constexpr u32 COLOR_BLUE        = 0x0000FF;
    constexpr u32 COLOR_GREEN       = 0x008000;
    constexpr u32 COLOR_RED         = 0xFF0000;
    constexpr u32 COLOR_YELLOW      = 0xFFFF00;
}
#endif

#endif /* BRICK_API_HPP */
