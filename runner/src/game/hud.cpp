// SPDX-License-Identifier: GPL-2.0-or-later
// The heads-up display.
#include "native.h"

namespace df::game {

namespace {

// FUN_00428c00: the current weapon's picture in the HUD, __cdecl(surface,
// x, y). The pictures are one sheet of 13 below each other ([0x68d5b8],
// [0x68d5a0] wide, [0x68d5a4] high in all), palette indices; the weapon
// ([0xc239c0 + 4 * [0xc239b8]]) picks one. x, y are scaled to the screen
// in place (FUN_00471af0) and are the right edge and the top. The surface
// has the row addresses at +4 + 4 * row; [0x67f4e4] != 0: 32-bit pixels
// through the palette [0x6b9b60].
DF_CDECL_VOID(0x428c00, hud_weapon_picture) {
    int picture;
    switch (ld(0xc239c0 + 4 * ld<uint32_t>(0xc239b8))) {
    case 1: case 2: picture = 12; break;
    case 4: picture = 7; break;
    case 5: picture = 10; break;
    case 6: case 7: case 10: picture = 4; break;
    case 0xc: case 0xd: case 0xe: picture = 8; break;
    case 0xf: picture = 3; break;
    case 0x14: case 0x15: case 0x16: picture = 11; break;
    case 0x1b: picture = 1; break;
    case 0x1c: picture = 5; break;
    case 0x1d: case 0x1e: picture = 2; break;
    case 0x20: picture = 9; break;
    case 0x21: case 0x22: picture = 0; break;
    case 0x25: case 0x26: picture = 6; break;
    default: return;  // no picture
    }
    const uint32_t surface = a[0];
    const int32_t h = ld(0x68d5a4) / 13;
    uint32_t src = 0x68d5b8 + uint32_t(ld(0x68d5a0) * (picture * h));
    // Scales the arguments x and y where they are on the stack.
    const uint32_t px = a.r.esp + 8, py = a.r.esp + 12;
    call_cdecl(a, 0x471af0, {surface, px, py});
    const int32_t w = ld(0x68d5a0);
    const int32_t x = ld(px) - w, y = ld(py);
    st(px, x);  // the original keeps the left edge there
    uint32_t row = surface + 4 * uint32_t(y);
    for (int32_t i = y; i < y + h; ++i, row += 4) {
        if (ld(0x67f4e4) == 0) {
            uint32_t d = ld<uint32_t>(row + 4) + uint32_t(x);
            for (int32_t j = 0; j < ld(0x68d5a0); ++j) st<uint8_t>(d++, ld<uint8_t>(src++));
        } else {
            uint32_t d = ld<uint32_t>(row + 4) + 4 * uint32_t(x);
            for (int32_t j = 0; j < ld(0x68d5a0); ++j, d += 4) st<uint32_t>(d, ld<uint32_t>(0x6b9b60 + 4 * ld<uint8_t>(src++)));
        }
    }
}

}  // namespace

}  // namespace df::game
