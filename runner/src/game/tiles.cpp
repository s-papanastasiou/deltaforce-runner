// SPDX-License-Identifier: GPL-2.0-or-later
// The terrain tile builders (MMX), called through FUN_0048c210 when the
// voxel renderer (terrain.cpp) reaches a map tile that is not unpacked:
// one 16x16 tile of heights (16-bit) and colours (32-bit) from the map's
// cells, at one of four levels of detail ([0xcb79ac]):
//   FUN_00489ff0  level 0: 1 cell,   16x16 steps across it
//   FUN_0048a9c0  level 1: 2x2 cells, 8x8 steps each
//   FUN_0048b420  level 2: 4x4 cells, 4x4 steps each
//   FUN_0048bd20  level 3: 8x8 cells, 2x2 each (quarter-step averages)
// Panning the rifle scope over distant ground unpacks thousands of tiles a
// second; emulated, that was up to a fifth of the frame time.
//
// Arguments (__cdecl): x, y (map position, cell = bits 22..31, signed),
// slot (tile number in the cache). Map tables: heights [0xbd5284] and
// colour indices [0xbd52ac] (1024x1024 bytes), colours [0xbd63c4] (8-byte
// entries), detail index [0xbd5330], detail tables [0xbd531c + 4 * level]
// (per texel: bits 16..23 height bump, 8..15 shade, 0..7 palette colour
// [0xbd63c8 + 4 * c]), shade tint [0xbd67cc]. Output: heights
// [0xbd52fc + 4 * level] + slot * 0x200, colours [0xbd530c + 4 * level] +
// slot * 0x400, rows of 16.
//
// Working tables (data section), registers and MMX state are left as the
// original leaves them; DF_VERIFY=N checks that.
#include "mmx.h"
#include "native.h"

namespace df::game {

namespace {

using namespace mmx;

constexpr uint32_t kHeights = 0xbd5284, kColourIdx = 0xbd52ac, kColours = 0xbd63c4, kDetailIdx = 0xbd5330,
                   kPalette = 0xbd63c8, kTint = 0xbd67cc;

// Per level: working tables (edges, height grid, colour grid, MMX save) and counter.
struct Level {
    uint32_t edges, grid, cols, save, counter;
};
constexpr Level kLevels[4] = {
    {0xcbf664, 0xcbf6e4, 0xcbfae4, 0xcbfee4, 0xcb89b0},
    {0xcc0154, 0xcc0194, 0xcc0294, 0xcc0394, 0xcb89b4},
    {0xcc0464, 0xcc0484, 0xcc04c4, 0xcc0504, 0xcb89b8},
    {0xcc0564, 0xcc0574, 0xcc0584, 0xcc0594, 0xcb89bc},
};

inline uint8_t rd8(uint32_t a) { return guest_read<uint8_t>(a); }
inline uint32_t sar(uint32_t v, int n) { return uint32_t(int32_t(v) >> n); }
inline uint32_t half(uint32_t c) { return (c & 0xfefefefe) >> 1; }

// N colours from a to b, per byte: 8.8 fixed point stepped in 16-bit words
// (punpcklbw x,x; psrlw n; psubw; paddw; psrlw 8; packuswb).
void colour_run(uint32_t a, uint32_t b, int n, uint32_t dst, uint32_t stride) {
    uint16_t w[4], step[4];
    for (int k = 0; k < 4; ++k) {
        const uint16_t wa = uint16_t(((a >> (8 * k)) & 0xff) * 0x101), wb = uint16_t(((b >> (8 * k)) & 0xff) * 0x101);
        w[k] = wa;
        step[k] = uint16_t((wb >> n) - (wa >> n));
    }
    for (int i = 0; i < (1 << n); ++i) {
        uint32_t c = 0;
        for (int k = 0; k < 4; ++k) {
            c |= uint32_t(w[k] >> 8) << (8 * k);
            w[k] = uint16_t(w[k] + step[k]);
        }
        wr(dst + uint32_t(i) * stride, c);
    }
}

// The detail pass over `count` texels of the grids.
void detail(const Level& L, uint32_t table, int count) {
    for (int t = 0; t < count; ++t) {
        const uint32_t w = rd(table + 4 * uint32_t(t));
        const uint32_t bump = w & 0xff0000, s = (w & 0xff00) >> 8, c = w & 0xff;
        const uint32_t pal = rd(kPalette + 4 * c);
        const uint32_t g = L.grid + 4 * uint32_t(t), k = L.cols + 4 * uint32_t(t);
        const uint32_t col = rd(k);
        if (bump >= 0x800000) wr(g, rd(g) + ((bump - 0x800000) >> 1));
        if (s == 0) {
            if (c != 0) wr(k, pal);
            continue;
        }
        uint32_t f, target;
        if (s < 0x80) {
            f = 0x80 - s;
            target = 0;
        } else {
            f = s - 0x80;
            target = rd(kTint);
        }
        f += f;  // bytes of f, as words << 8: pmulhw by a signed factor
        const int16_t m = int16_t(uint16_t(f << 8));
        uint32_t r = 0;
        for (int b = 0; b < 4; ++b) {
            const int16_t c0 = int16_t((col >> (8 * b)) & 0xff), t0 = int16_t((target >> (8 * b)) & 0xff);
            const int16_t d = int16_t(t0 - c0);
            const int16_t v = int16_t(c0 + int16_t((int32_t(d) * m) >> 16));
            r |= uint32_t(v < 0 ? 0 : v > 255 ? 255 : v) << (8 * b);
        }
        if (c != 0) r = half(r) + half(pal);
        wr(k, r);
    }
}

uint32_t colour_at(uint32_t i) { return rd(rd(kColours) + 8 * uint32_t(rd8(rd(kColourIdx) + i))); }
uint32_t height_at(uint32_t i) { return uint32_t(rd8(rd(kHeights) + i)) << 20; }

// Levels 0-2: bilinear across each cell, 2^n steps a side (n = 4 - level).
template <int Lv>
void build(Regs& r) {
    constexpr int n = 4 - Lv, N = 1 << n, cells = 1 << Lv;
    const Level& L = kLevels[Lv];
    const uint32_t x = stack_arg(r, 0), y = stack_arg(r, 1), slot = stack_arg(r, 2);
    const uint32_t hout = rd(0xbd52fc + 4 * Lv) + slot * 0x200, cout = rd(0xbd530c + 4 * Lv) + slot * 0x400;
    const FpuState f = cpu_fpu_read();
    for (int i = 0; i < 6; ++i) wr64(L.save + 8 * uint32_t(i), f.mm[i]);
    const uint32_t mask = 0x3ff & ~uint32_t(cells - 1);
    const uint32_t x0 = sar(x, 22) & mask, y0 = sar(y, 22) & mask;
    for (int sy = 0; sy < cells; ++sy) {
        for (int sx = 0; sx < cells; ++sx) {
            const uint32_t cy = y0 + uint32_t(sy), cx = x0 + uint32_t(sx);
            const uint32_t r0 = (cy & 0x3ff) << 10, r1 = ((cy + 1) & 0x3ff) << 10;
            const uint32_t i00 = r0 + (cx & 0x3ff), i01 = r0 + ((cx + 1) & 0x3ff);
            const uint32_t i10 = r1 + (cx & 0x3ff), i11 = r1 + ((cx + 1) & 0x3ff);
            const uint32_t c00 = colour_at(i00), c01 = colour_at(i01), c10 = colour_at(i10), c11 = colour_at(i11);
            const uint32_t h00 = height_at(i00), h01 = height_at(i01), h10 = height_at(i10), h11 = height_at(i11);
            // Heights: left and right edges, then the rows between them.
            auto edge = [&](uint32_t a, uint32_t b, uint32_t dst) {
                const uint32_t d = b - a;
                uint32_t v = sar(d, n + 1) + a;
                for (int i = 0; i < N; ++i, v += sar(d, n)) wr(dst + 8 * uint32_t(i), v);
            };
            edge(h00, h10, L.edges);
            edge(h01, h11, L.edges + 4);
            for (int i = 0; i < N; ++i) {
                const uint32_t a = rd(L.edges + 8 * uint32_t(i)), d = rd(L.edges + 4 + 8 * uint32_t(i)) - a;
                uint32_t v = sar(d, n + 1) + a;
                for (int j = 0; j < N; ++j, v += sar(d, n)) wr(L.grid + 4 * uint32_t(i * N + j), v);
            }
            // Colours: the edges (over the height edges), then the rows.
            colour_run(c00, c10, n, L.edges, 8);
            colour_run(c01, c11, n, L.edges + 4, 8);
            for (int i = 0; i < N; ++i)
                colour_run(rd(L.edges + 8 * uint32_t(i)), rd(L.edges + 4 + 8 * uint32_t(i)), n,
                           L.cols + 4 * uint32_t(i * N), 4);
            const uint32_t table = rd(0xbd531c + 4 * Lv) + uint32_t(rd8(rd(kDetailIdx) + i00)) * uint32_t(4 * N * N);
            detail(L, table, N * N);
            for (int i = 0; i < N; ++i)
                for (int j = 0; j < N; ++j) {
                    const uint32_t o = uint32_t((sy * N + i) * 16 + sx * N + j), t = uint32_t(i * N + j);
                    wr16(hout + 2 * o, rd(L.grid + 4 * t) >> 16);
                    wr(cout + 4 * o, rd(L.cols + 4 * t));
                }
        }
    }
    FpuState g = f;  // MM0-MM5 restored from the save area; MM6/MM7 untouched
    g.fpsw &= ~0x3800;
    g.fptag = 0;
    cpu_fpu_write(g);
    wr(L.counter, rd(L.counter) + 1);
    // EBX, ESI, EDI, EBP: saved and restored by the original.
    if constexpr (Lv == 0) {
        r.eax = 0x100;
        r.ecx = cout + 0x400;
        r.edx = hout + 0x200;
    } else {
        r.eax = Lv == 1 ? 0x120 : 0x50;  // the row loop's end offset
        r.ecx = hout + 0x200;
        r.edx = cout + 0x400;
    }
    ret_near(r);
}

}  // namespace

DF_NATIVE(0x489ff0, tile_level0) { build<0>(r); }
DF_NATIVE(0x48a9c0, tile_level1) { build<1>(r); }
DF_NATIVE(0x48b420, tile_level2) { build<2>(r); }

// Level 3: 2x2 per cell, a quarter of the way in from each corner.
DF_NATIVE(0x48bd20, tile_level3) {
    const Level& L = kLevels[3];
    const uint32_t x = stack_arg(r, 0), y = stack_arg(r, 1), slot = stack_arg(r, 2);
    const uint32_t hout = rd(0xbd5308) + slot * 0x200, cout = rd(0xbd5318) + slot * 0x400;
    const FpuState f = cpu_fpu_read();
    for (int i = 0; i < 6; ++i) wr64(L.save + 8 * uint32_t(i), f.mm[i]);
    const uint32_t x0 = sar(x, 22) & 0x3f8, y0 = sar(y, 22) & 0x3f8;
    for (uint32_t sy = 0; sy < 8; ++sy) {
        for (uint32_t sx = 0; sx < 8; ++sx) {
            const uint32_t cy = y0 + sy, cx = x0 + sx;
            const uint32_t r0 = (cy & 0x3ff) << 10, r1 = ((cy + 1) & 0x3ff) << 10;
            const uint32_t i00 = r0 + (cx & 0x3ff), i01 = r0 + ((cx + 1) & 0x3ff);
            const uint32_t i10 = r1 + (cx & 0x3ff), i11 = r1 + ((cx + 1) & 0x3ff);
            const uint32_t c00 = colour_at(i00), c01 = colour_at(i01), c10 = colour_at(i10), c11 = colour_at(i11);
            const uint32_t h00 = height_at(i00), h01 = height_at(i01), h10 = height_at(i10), h11 = height_at(i11);
            uint32_t d = sar(h10 - h00, 2);
            const uint32_t a0 = h00 + d, a1 = h10 - d;  // left column: 0x564, 0x56c
            d = sar(h11 - h01, 2);
            const uint32_t b0 = h01 + d, b1 = h11 - d;  // right column: 0x568, 0x570
            wr(0xcc0564, a0);
            wr(0xcc056c, a1);
            wr(0xcc0570, b1);
            wr(0xcc0568, b0);
            d = sar(b0 - a0, 2);
            wr(0xcc0574, a0 + d);
            wr(0xcc0578, b0 - d);
            d = sar(b1 - a1, 2);
            wr(0xcc057c, a1 + d);
            wr(0xcc0580, b1 - d);
            const uint32_t u = half(c00);
            wr(0xcc0584, c00);
            wr(0xcc0588, u + half(c01));
            wr(0xcc058c, u + half(c10));
            wr(0xcc0590, u + half(c11));
            detail(L, rd(0xbd5328) + uint32_t(rd8(rd(kDetailIdx) + i00)) * 0x10, 4);
            const uint32_t o = sx * 2 + sy * 0x20;
            wr16(hout + 2 * o, rd(0xcc0574) >> 16);
            wr16(hout + 2 * o + 2, rd(0xcc0578) >> 16);
            wr16(hout + 2 * o + 0x20, rd(0xcc057c) >> 16);
            wr16(hout + 2 * o + 0x22, rd(0xcc0580) >> 16);
            wr(cout + 4 * o, rd(0xcc0584));
            wr(cout + 4 * o + 4, rd(0xcc0588));
            wr(cout + 4 * o + 0x40, rd(0xcc058c));
            wr(cout + 4 * o + 0x44, rd(0xcc0590));
        }
    }
    FpuState g = f;
    g.fpsw &= ~0x3800;
    g.fptag = 0;
    cpu_fpu_write(g);
    wr(L.counter, rd(L.counter) + 1);
    r.eax = 8;
    r.ecx = 8;
    r.edx = rd(0xcc0590);
    ret_near(r);
}

// FUN_0048c210: the 32-bit tile unpacker for the detail level [0xcb79ac]
// (0-3: the builders above), __cdecl(x, y, slot), called by the terrain
// renderer for each map tile it needs. EBX kept; the other registers as
// the builder leaves them (EAX, EBX, ECX, EDX: the arguments and the level
// when there is none). Native so that the terrain's call reaches the
// builder without entering the emulator for these few instructions.
DF_NATIVE(0x48c210, tile_unpack32) {
    const uint32_t x = stack_arg(r, 0), y = stack_arg(r, 1), slot = stack_arg(r, 2), lvl = rd(0xcb79ac);
    const uint32_t ebx = r.ebx;
    guest_write<uint32_t>(r.esp - 4, ebx);  // push ebx
    r.eax = x;
    r.ebx = y;
    r.ecx = slot;
    r.edx = lvl;
    if (lvl <= 3) {
        static constexpr uint32_t kBuild[4] = {0x489ff0, 0x48a9c0, 0x48b420, 0x48bd20};
        Regs at = r;
        at.esp = r.esp - 4;
        const Regs after = call_function(at, kBuild[lvl], {x, y, slot}, 0);
        r.eax = after.eax;
        r.ecx = after.ecx;
        r.edx = after.edx;
        r.esi = after.esi;
        r.edi = after.edi;
        r.ebp = after.ebp;
    }
    r.ebx = ebx;
    ret_near(r);
}

}  // namespace df::game
