// SPDX-License-Identifier: GPL-2.0-or-later
// Text.
#include "mmx.h"
#include "native.h"

namespace df::game {

namespace {

// The MMX blend of one antialiased pixel: dst + ((colour - dst) * (a / 2)
// >> 7) per byte, but the sum is a paddd of the 16-bit lanes (carries
// cross lanes) and packuswb clamps each lane to 0..255. Leaves mm0, mm1,
// mm4, mm6 as the original does.
struct Blend {
    uint64_t mm0 = 0, mm1 = 0, mm4 = 0, mm6 = 0;
    uint32_t operator()(uint32_t colour, uint32_t dst, uint32_t a) {
        auto bytes_to_words = [](uint32_t v) {
            uint64_t r = 0;
            for (int i = 0; i < 4; ++i) r |= uint64_t((v >> (8 * i)) & 0xff) << (16 * i);
            return r;
        };
        mm6 = 0;
        const uint64_t c = bytes_to_words(colour), d = bytes_to_words(dst);
        const uint16_t f = uint16_t(a >> 1);
        mm0 = uint64_t(f) * 0x0001000100010001ull;
        uint64_t m4 = 0;
        for (int i = 0; i < 4; ++i) {
            const int16_t diff = int16_t(uint16_t(c >> (16 * i)) - uint16_t(d >> (16 * i)));
            const int16_t prod = int16_t(uint16_t(int32_t(diff) * int16_t(f)));
            m4 |= uint64_t(uint16_t(int16_t(prod >> 7))) << (16 * i);
        }
        mm4 = m4;
        const uint64_t sum = mmx::paddd(d, m4);
        uint32_t packed = 0;
        for (int i = 0; i < 4; ++i) {
            const int16_t w = int16_t(sum >> (16 * i));
            packed |= uint32_t(w < 0 ? 0 : w > 255 ? 255 : w) << (8 * i);
        }
        mm1 = mmx::mk(packed, packed);
        return packed;
    }
};

}  // namespace

// FUN_0044c190: draw a string, __cdecl(font, x, y, colour16, string,
// rows32, rows16, -, colour32). Font F: +0 bitmap (a byte per pixel, 0
// clear), +4 its alpha table (3 bytes per entry), +8 glyphs (8 bytes per
// character: +0 column in the bitmap, +2 width, +4 height, +5 present
// (else glyph 0 is drawn), +6 row), +0xc bitmap stride, +0x1c flags (1:
// antialiased, blended with MMX). rows32/rows16: row address tables;
// 32-bit pixels get colour32 (or the blend), then without antialiasing
// 16-bit pixels colour16 when rows16 is given. Glyphs are 1 pixel apart.
// x and the string pointer advance in their argument slots.
DF_CDECL_VOID(0x44c190, draw_text) {
    const uint32_t font = a[0], rows32 = a[5], rows16 = a[6];
    const int32_t y = a.i(2);
    const uint32_t colour16 = a[3], colour32 = a[8];
    if (font == 0 || rows32 == 0 || ld(font) == 0 || ld(font + 8) == 0) return;
    const uint32_t px = a.r.esp + 8, ps = a.r.esp + 0x14;
    const bool aa = ld<uint8_t>(font + 0x1c) & 1;
    Blend blend;
    bool blended = false;
    for (uint32_t s = ld<uint32_t>(ps); ld<uint8_t>(s) != 0; st(ps, ++s)) {
        uint32_t g = ld<uint32_t>(font + 8) + 8 * uint32_t(ld<uint8_t>(s));
        if (ld<uint8_t>(g + 5) == 0) g = ld<uint32_t>(font + 8);
        const int32_t x = ld(px);
        const uint32_t width = ld<uint16_t>(g + 2);
        uint32_t src = ld<uint32_t>(font) + ld<uint32_t>(font + 0xc) * ld<uint16_t>(g + 6) + ld<uint16_t>(g);
        uint32_t r32 = rows32 + 4 * uint32_t(y), r16 = rows16 + 4 * uint32_t(y);
        for (int32_t row = 0; row < int32_t(ld<uint8_t>(g + 4)); ++row) {
            uint32_t d = ld<uint32_t>(r32) + 4 * uint32_t(x);
            const uint32_t end = d + 4 * width;
            uint32_t t = src;
            if (aa) {
                for (; d < end; d += 4, ++t)
                    if (const uint8_t v = ld<uint8_t>(t)) {
                        const uint32_t alpha = ld<uint8_t>(ld<uint32_t>(font + 4) + 3 * uint32_t(v));
                        st<uint32_t>(d, blend(colour32, ld<uint32_t>(d), alpha));
                        blended = true;
                    }
            } else {
                for (; d < end; d += 4, ++t)
                    if (ld<uint8_t>(t)) st<uint32_t>(d, colour32);
                if (rows16 != 0) {
                    uint32_t p = ld<uint32_t>(r16) + 2 * uint32_t(x);
                    const uint32_t end16 = p + 2 * width;
                    for (t = src; p < end16; p += 2, ++t)
                        if (ld<uint8_t>(t)) st<uint16_t>(p, uint16_t(colour16));
                }
            }
            r32 += 4;
            r16 += 4;
            src += ld<uint32_t>(font + 0xc);
        }
        st(px, x + int32_t(width) + 1);
    }
    if (aa) {
        FpuState f = cpu_fpu_read();
        if (blended) {
            const int regs[4] = {0, 1, 4, 6};
            const uint64_t v[4] = {blend.mm0, blend.mm1, blend.mm4, blend.mm6};
            for (int i = 0; i < 4; ++i) {
                f.mm[regs[i]] = v[i];
                f.exp[regs[i]] = 0xffff;
            }
            f.fpsw &= ~0x3800;
        }
        f.fptag = 0xffff;  // emms
        cpu_fpu_write(f);
    }
}

}  // namespace df::game
