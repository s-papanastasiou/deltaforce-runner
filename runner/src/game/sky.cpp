// SPDX-License-Identifier: GPL-2.0-or-later
// The sky's row renderers (hand-written MMX assembly): FUN_00459532 for
// 32-bit pixels, FUN_0045940a for 8-bit ones (below; 39% of mission time
// with the 8-bit renderer, emulated).
//
// FUN_0048c650 draws the cloud layer row by row; each row far enough above
// the horizon goes through here: a perspective-correct step through the
// cloud texture, 16.16 fixed point in two MMX lanes (one per pixel of a
// pair), each texel looked up in a table of 8-byte entries (two 32-bit
// pixels, or eight 8-bit ones) that are written straight to the row.
// It took about a quarter of all mission time in the emulator.
//
// Parameter block P (one argument, __cdecl):
//   +0x00 texture (bytes)   +0x08 destination      +0x0c entry table
//   +0x10 u   +0x14 v       +0x18 u step   +0x1c v step  (16.16)
//   +0x20 texture size shift (v uses 16 - shift)   +0x24 pixels (pairs: /2)
//
// The second lane's shift count lives in the instruction at 0x4595f7
// (byte 0x4595fa): the original rewrites it when the shift differs from
// [0x456fe0] (never written by it), and otherwise uses whatever it wrote
// last. Here the byte is read and written the same way. Working variables
// 0x456f70..0x456f7c, registers and MMX state are left as the original
// leaves them; DF_VERIFY=N checks that.
#include "../game_patches.h"
#include "mmx.h"
#include "native.h"

namespace df::game {

namespace {

using namespace mmx;

constexpr uint32_t kShiftByte = 0x4595fa;
// 8-bit: the same shift count in two instructions (0x4594d4, 0x459516),
// both rewritten together by the original.
constexpr uint32_t kShiftByte8a = 0x4594d7, kShiftByte8b = 0x459519;

struct Vars {
    uint32_t f70 = moved_addr(0x456f70), f74 = moved_addr(0x456f74), f78 = moved_addr(0x456f78),
             f7c = moved_addr(0x456f7c), fe0 = moved_addr(0x456fe0);
};

}  // namespace

DF_NATIVE(0x459532, sky_row) {
    static const Vars v;
    const uint32_t P = stack_arg(r, 0);
    uint64_t mm[8];
    FpuState f = cpu_fpu_read();  // nothing between here and the end changes it
    for (int i = 0; i < 8; ++i) mm[i] = f.mm[i];
    // Lane set-up through the working variables, as the original.
    uint32_t a = rd(P + 0x10), b = rd(P + 0x18);
    wr(v.f70, a);
    wr(v.f74, a + b);
    wr(v.f78, b << 1);
    wr(v.f7c, b << 1);
    mm[0] = mk(a, a + b);
    mm[1] = mk(b << 1, b << 1);
    a = rd(P + 0x14), b = rd(P + 0x1c);
    wr(v.f70, a);
    wr(v.f74, a + b);
    wr(v.f78, b << 1);
    wr(v.f7c, b << 1);
    mm[2] = mk(a, a + b);
    mm[3] = mk(b << 1, b << 1);
    const uint32_t shift = rd(P + 0x20);
    const uint32_t mask = uint32_t(int32_t(0xffff) >> ((16 - shift) & 31)) << 16;
    wr(v.f70, mask);
    wr(v.f74, mask);
    mm[6] = mm[7] = mk(mask, mask);
    if (rd(v.fe0) != shift) wr8(kShiftByte, 16 - shift);
    const uint8_t vshift = guest_read<uint8_t>(kShiftByte);

    uint32_t ecx = uint32_t(int32_t(rd(P + 0x24)) >> 1);
    const uint32_t tex = rd(P);
    uint32_t edi = rd(P + 0x8);
    const uint32_t table = rd(P + 0xc);
    uint32_t eax = 0;
    for (;;) {
        mm[5] = pand(mm[2], mm[7]);
        mm[4] = pand(mm[0], mm[6]);
        mm[4] = psrad(mm[4], 16);
        mm[5] = psrad(mm[5], vshift);
        mm[4] = paddd(mm[4], mm[5]);
        mm[0] = paddd(mm[0], mm[1]);
        mm[2] = paddd(mm[2], mm[3]);
        eax = guest_read<uint8_t>(lo(mm[4]) + tex);
        const uint32_t ebx = guest_read<uint8_t>(hi(mm[4]) + tex);
        mm[4] = guest_read<uint64_t>(table + eax * 8);
        wr64(edi, mm[4]);
        edi += 8;
        mm[5] = guest_read<uint64_t>(table + ebx * 8);
        if (--ecx == 0) break;
        wr64(edi, mm[5]);
        edi += 8;
        if (--ecx == 0) break;
    }
    // psrlq mm4, 32 happened before the load that replaced mm4: nothing left of it.
    for (int i = 0; i < 8; ++i) f.mm[i] = mm[i];
    f.fpsw &= ~0x3800;  // MMX instructions set the stack top to 0
    f.fptag = 0;        // and mark every register valid (no emms here)
    cpu_fpu_write(f);
    // EBX, ESI, EDI, EBP: saved and restored by the original.
    r.eax = eax;
    r.ecx = 0;
    r.edx = table;
    ret_near(r);
}

// The 8-bit row: same parameter block and lane set-up; table entries are
// 2 bytes (two 8-bit pixels), written one per texel.
DF_NATIVE(0x45940a, sky_row8) {
    static const Vars v;
    const uint32_t P = stack_arg(r, 0);
    uint64_t mm[8];
    FpuState f = cpu_fpu_read();  // nothing between here and the end changes it
    for (int i = 0; i < 8; ++i) mm[i] = f.mm[i];
    uint32_t a = rd(P + 0x10), b = rd(P + 0x18);
    wr(v.f70, a);
    wr(v.f74, a + b);
    wr(v.f78, b << 1);
    wr(v.f7c, b << 1);
    mm[0] = mk(a, a + b);
    mm[1] = mk(b << 1, b << 1);
    a = rd(P + 0x14), b = rd(P + 0x1c);
    wr(v.f70, a);
    wr(v.f74, a + b);
    wr(v.f78, b << 1);
    wr(v.f7c, b << 1);
    mm[2] = mk(a, a + b);
    mm[3] = mk(b << 1, b << 1);
    const uint32_t shift = rd(P + 0x20);
    const uint32_t mask = uint32_t(int32_t(0xffff) >> ((16 - shift) & 31)) << 16;
    wr(v.f70, mask);
    wr(v.f74, mask);
    mm[6] = mm[7] = mk(mask, mask);
    if (rd(v.fe0) != shift) {
        wr8(kShiftByte8a, 16 - shift);
        wr8(kShiftByte8b, 16 - shift);
    }
    const uint8_t sha = guest_read<uint8_t>(kShiftByte8a), shb = guest_read<uint8_t>(kShiftByte8b);

    uint32_t ecx = uint32_t(int32_t(rd(P + 0x24)) >> 1);
    const uint32_t tex = rd(P);
    uint32_t edi = rd(P + 0x8);
    const uint32_t table = rd(P + 0xc);
    mm[4] = psrad(pand(mm[0], mm[6]), 16);
    mm[5] = psrad(pand(mm[2], mm[7]), sha);
    mm[4] = paddd(mm[4], mm[5]);
    uint32_t eax = 0;
    for (;;) {
        eax = lo(mm[4]);
        mm[0] = paddd(mm[0], mm[1]);
        mm[4] = psrlq(mm[4], 32);
        mm[2] = paddd(mm[2], mm[3]);
        uint32_t ebx = lo(mm[4]);
        eax = guest_read<uint8_t>(eax + tex);
        ebx = guest_read<uint8_t>(ebx + tex);
        mm[4] = pand(mm[0], mm[6]);
        mm[5] = pand(mm[2], mm[7]);
        eax = guest_read<uint16_t>(table + eax * 2);
        guest_write<uint16_t>(edi, uint16_t(eax));
        mm[4] = psrad(mm[4], 16);
        edi += 2;
        mm[5] = psrad(mm[5], shb);
        if (--ecx == 0) break;
        ebx = guest_read<uint16_t>(table + ebx * 2);
        mm[4] = paddd(mm[4], mm[5]);
        guest_write<uint16_t>(edi, uint16_t(ebx));
        edi += 2;
        if (--ecx == 0) break;
    }
    for (int i = 0; i < 8; ++i) f.mm[i] = mm[i];
    f.fpsw &= ~0x3800;  // MMX instructions set the stack top to 0
    f.fptag = 0;        // and mark every register valid (no emms here)
    cpu_fpu_write(f);
    // EBX, ESI, EDI, EBP: saved and restored by the original.
    r.eax = eax;
    r.ecx = 0;
    r.edx = table;
    ret_near(r);
}

}  // namespace df::game
