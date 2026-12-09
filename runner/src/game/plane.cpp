// SPDX-License-Identifier: GPL-2.0-or-later
// A flat textured plane at a fixed height under the terrain (FUN_0048d040,
// called once a frame by FUN_00485610), drawn row by row from the bottom
// of the view up with perspective, 32 pixels at a time, behind what is
// already in the depth buffer.
//
//   FUN_0048d040 plane          the rows; per 32 pixels one of the spans
//   FUN_0045a110 plane_span32   MMX, 32-bit pixels
//   FUN_00459f01 plane_span8    MMX, 8-bit pixels ([0x4f8704] == 6)
//   FUN_00459d39 plane_span8b   MMX, 8-bit pixels, the colour table on a
//                               64 KiB boundary (other video modes)
//   FUN_0048cd20 / FUN_0048cc20 the same without MMX ([0x4f8710] == 0),
//                               still emulated (not used with MMX)
//
// Span block P (one argument): +0 texture, +4 depth buffer (16-bit),
// +8 pixels, +0xc colour table, +0x10/+0x14 u, v and +0x18/+0x1c their
// steps per pixel (16.16 shifted by the mip level), +0x20 texture size
// bits s (8 - mip level), +0x24 pixel count, +0x28 depth (16 bits: drawn
// where the buffer's is larger). The MMX spans sample the texture once
// per two pixels: u and v in MMX lanes, u scaled to 32 - s fraction bits,
// v to 32 - 2s, so the texel offset is (u >> (32 - s)) + (v >> (32 - 2s)
// masked to the rows). They patch their shift counts and colour table into
// their instructions when they change (cached at 0x456fa8.., moved).
#include <climits>

#include "../game_patches.h"
#include "native.h"

namespace df::game {

namespace {

struct Mm {
    uint64_t r[8] = {};
};

uint32_t ld32(uint32_t a) { return guest_read<uint32_t>(a); }

void patch8(uint32_t at, uint8_t v) { cpu_write_code(at, &v, 1); }
void patch32(uint32_t at, uint32_t v) { cpu_write_code(at, &v, 4); }

// The shift counts' cache and the two psrld count bytes of a variant.
void shifts(uint32_t cache, uint32_t at6, uint32_t at7, uint32_t s) {
    const uint32_t c = moved_addr(cache);
    if (ld32(c) == s) return;
    guest_write<uint32_t>(c, s);
    patch8(at6, uint8_t(0x20 - s));
    patch8(at7, uint8_t(0x20 - 2 * s));
}

uint32_t psrld(uint32_t v, uint32_t n) { return n > 31 ? 0 : v >> n; }

enum class Kind { Span32, Span8, Span8b };

// FUN_0045a110 / FUN_00459f01 / FUN_00459d39: __cdecl(P), returns P+0x28.
template <Kind K>
uint32_t plane_span(uint32_t P, Mm& mm) {
    const uint32_t s = ld32(P + 0x20), c = (16 - s) & 31;
    uint32_t m0 = ld32(P + 0x10) << c, m1 = ld32(P + 0x14) << c;
    const uint32_t m2 = ld32(P + 0x18) << ((c + 1) & 31), m3 = ld32(P + 0x1c) << ((c + 1) & 31);
    const uint32_t m4 = ld32(P), m5 = (0xffffu >> c) << (s & 31);
    const uint32_t table = ld32(P + 0xc);
    if constexpr (K == Kind::Span32) {
        const uint32_t tc = moved_addr(0x456fc4);
        if (ld32(tc) != table) {
            guest_write<uint32_t>(tc, table);
            patch32(0x45a1e5, table);
            patch32(0x45a20c, table);
        }
        shifts(0x456fc0, 0x45a1b9, 0x45a1bd, s);
    } else if constexpr (K == Kind::Span8) {
        guest_write<uint32_t>(moved_addr(0x456fb4), table);
        shifts(0x456fb0, 0x459f94, 0x459f98, s);
    } else {
        shifts(0x456fa8, 0x459dc7, 0x459dcb, s);
    }
    const uint32_t depth = ld32(P + 0x28);
    const uint16_t z = uint16_t(depth);
    uint32_t n = ld32(P + 0x24), zb = ld32(P + 4), dst = ld32(P + 8);
    uint32_t m6 = 0, m7 = 0;
    auto pixel = [&](uint32_t texel) {
        if (z < guest_read<uint16_t>(zb)) {
            const uint32_t t = guest_read<uint8_t>(texel);
            if constexpr (K == Kind::Span32)
                guest_write<uint32_t>(dst, ld32((t << 10) + guest_read<uint8_t>(dst + 3) * 4 + table));
            else if constexpr (K == Kind::Span8)
                guest_write<uint8_t>(dst, guest_read<uint8_t>(guest_read<uint8_t>(dst) + table + (t << 8)));
            else
                guest_write<uint8_t>(dst, guest_read<uint8_t>((table & 0xffff0000u) | (t << 8) | guest_read<uint8_t>(dst)));
        }
        zb += 2;
        dst += K == Kind::Span32 ? 4 : 1;
        return --n != 0;
    };
    for (;;) {
        m6 = psrld(m0, 0x20 - s) + m4;
        m7 = psrld(m1, 0x20 - 2 * s) & m5;
        m0 += m2;
        m6 += m7;
        m1 += m3;
        if (!pixel(m6) || !pixel(m6)) break;
    }
    const uint32_t v[8] = {m0, m1, m2, m3, m4, m5, m6, m7};
    for (int i = 0; i < 8; ++i) mm.r[i] = v[i];
    return depth;
}

// The MMX state a span leaves (all registers written: tags valid, TOP 0).
void put_mm(const Mm& mm, bool emms) {
    FpuState f = cpu_fpu_read();
    for (int i = 0; i < 8; ++i) {
        f.mm[i] = mm.r[i];
        f.exp[i] = 0xffff;
    }
    f.fpsw &= ~0x3800;
    f.fptag = emms ? 0xffff : 0;
    cpu_fpu_write(f);
}

template <Kind K>
uint32_t span_entry(const Args& a) {
    Mm mm;
    const uint32_t v = plane_span<K>(a[0], mm);
    put_mm(mm, false);
    return v;
}

DF_CDECL(0x45a110, plane_span32) { return span_entry<Kind::Span32>(a); }
DF_CDECL(0x459f01, plane_span8) { return span_entry<Kind::Span8>(a); }
DF_CDECL(0x459d39, plane_span8b) { return span_entry<Kind::Span8b>(a); }
const NativeDeferred span32_deferred(0x45a110), span8_deferred(0x459f01), span8b_deferred(0x459d39);

// (u or v) at a column of the row: the 1024-entry table entry for the
// other coordinate (a wave), plus this one, at the mip level's scale.
int32_t wave(uint32_t table, uint32_t other, uint32_t phase, uint32_t self, uint32_t mip) {
    const uint32_t i = ((other << 8) + phase) >> 22 & 0x3ff;
    return int32_t(ld32(table + 4 * i) + self) >> (mip & 31);
}

// FUN_0048d040: __cdecl(), nothing returned. The plane at height
// [0xbd5248] (none when 0 or not below the camera, view +0xc), rows from
// the view's bottom (+0x40) up to [0xc971a4] (at least the top, +0x38);
// each row's ray (0xc94da4.., 12 bytes per row) through the camera's
// orientation (view +0x1868..+0x1874). It stops at the first row whose ray
// is level (|y| <= 0x80) or too far (depth 0x3ff0000), and skips rows
// whose depth is behind the terrain's there (0xc93ea0 + 4 * row).
DF_CDECL_VOID(0x48d040, plane) {
    Frame f(a);
    f.alloc(0x10);                     // the original's pushes
    const uint32_t L = f.alloc(0x8c);  // and locals; the span block at L
    const uint32_t V = ld32(0xc94aa0);
    int32_t top = ld(0xc971a4);
    const int32_t height = ld(0xbd5248), bottom = ld(V + 0x40);
    if (height == 0 || height >= ld(V + 0xc)) return;
    if (top < ld(V + 0x38)) top = ld(V + 0x38);
    if (top > bottom) return;
    const bool mmx = ld(0x4f8710) != 0;
    bool any_mmx = false;
    Mm mm;
    [&] {
        const int32_t c64 = ld(V + 0x1868), c60 = ld(V + 0x186c), c4c = ld(V + 0x1870), c50 = ld(V + 0x1874);
        const int32_t k48 = mulshr(c64, c4c, 22), k44 = mulshr(c64, c50, 22);
        const int32_t k3c = mulshr(c60, c4c, 22), k40 = mulshr(c60, c50, 22);
        const uint32_t phase = ld32(0xcbeddc) << (ld<uint8_t>(0xbd5268) & 31);
        const int32_t width = ld(V + 0x3c) - ld(V + 0x34) + 1;
        st(L + 0xc, ld(0xbf67f8));
        for (int32_t row = bottom; row >= top; --row) {
            const uint32_t ray = 0xc94da4 + 12 * uint32_t(row);
            const int32_t rx = ld(ray), ry = ld(ray + 4), rz = ld(ray + 8);
            const int32_t a58 = mulshr(k48, rx, 22) - mulshr(c60, ry, 22) - mulshr(k44, rz, 22);
            const int32_t a_ebp = mulshr(k3c, rx, 22) + mulshr(c64, ry, 22) - mulshr(k40, rz, 22);
            int32_t d = mulshr(c50, rx, 22) + mulshr(c4c, rz, 22);
            const int32_t sgn = d >> 31;
            d = (d ^ sgn) - sgn;
            if (d <= 0x80) return;
            const int32_t den = d >> 6;
            const int64_t q64 = (int64_t(1) << 32) / den;
            if (q64 > INT32_MAX) cpu_fatal(Regs{}, "FUN_0048d040: divide error (%d)", den);
            const int32_t dist = mulshr(int32_t(q64), ld(V + 0xc) - ld(0xbd5248), 16);
            const int32_t depth = mulshr(dist, rx, 22);
            if (depth >= 0x3ff0000) return;
            if (depth > ld(0xc93ea0 + 4 * uint32_t(row))) continue;
            const int32_t ou = mulshr(a58, dist, 22), ov = mulshr(a_ebp, dist, 22);
            if (ld(V + 0x54) == 0) cpu_fatal(Regs{}, "FUN_0048d040: divide error (view +0x54 is 0)");
            int32_t scale = int32_t(int64_t(depth) / ld(V + 0x54)) << 4;
            const int32_t step_v = mulshr(scale, c60, 22) << 5;
            const int32_t step_u = -mulshr(scale, c64, 22) << 5;
            int32_t pu = (ou + ld(V + 4)) << 4, pv = (ov + ld(V + 8)) << 4;
            uint32_t mip = 0;
            while (scale > 0x10000) {
                scale >>= 1;
                ++mip;
            }
            if (mip >= 8) mip = 7;
            const uint32_t left = ld32(V + 0x34);
            uint32_t px = ld32(V + 4 * uint32_t(row) + 0x68) + left;
            if (ld(0xbd4f94) == 0x20) px += left * 3;
            st(L + 8, px);
            st(L, ld(0xbd545c + 4 * mip));
            st(L + 4, ld32(V + 4 * uint32_t(row) + 0xc68) + left * 2);
            st(L + 0x20, int32_t(8 - mip));
            st(L + 0x2c, int32_t(8 + mip));
            st(L + 0x30, 0xff >> mip);
            st(L + 0x34, (0xff >> mip) << 16);
            const uint32_t t1 = ld32(0x500d58);
            int32_t u0 = wave(t1, uint32_t(pv), phase, uint32_t(pu), mip);
            int32_t v0 = wave(0xc92aa0, uint32_t(pu), phase, uint32_t(pv), mip);
            st(L + 0x28, depth >> 10);
            for (int32_t x = 0; x < width; x += 0x20) {
                st(L + 0x24, x + 0x20 <= width ? 0x20 : width - x);
                pv += step_u;
                pu += step_v;
                const int32_t u1 = wave(t1, uint32_t(pv), phase, uint32_t(pu), mip);
                const int32_t v1 = wave(0xc92aa0, uint32_t(pu), phase, uint32_t(pv), mip);
                st(L + 0x10, u0);
                st(L + 0x18, (u1 - u0) >> 5);
                st(L + 0x14, v0);
                st(L + 0x1c, (v1 - v0) >> 5);
                if (ld(0xbd4f94) == 8) {
                    if (!mmx) f.call(0x48cc20, {L});
                    else if (ld(0x4f8704) == 6) plane_span<Kind::Span8>(L, mm), any_mmx = true;
                    else plane_span<Kind::Span8b>(L, mm), any_mmx = true;
                    st(L + 8, ld(L + 8) + 0x20);
                } else {
                    if (!mmx) f.call(0x48cd20, {L});
                    else plane_span<Kind::Span32>(L, mm), any_mmx = true;
                    st(L + 8, ld(L + 8) + 0x80);
                }
                u0 = u1;
                st(L + 4, ld(L + 4) + 0x40);
                v0 = v1;
            }
        }
    }();
    if (any_mmx) put_mm(mm, mmx);
    else if (mmx) {  // emms
        FpuState fs = cpu_fpu_read();
        fs.fptag = 0xffff;
        cpu_fpu_write(fs);
    }
}

}  // namespace

}  // namespace df::game
