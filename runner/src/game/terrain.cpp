// SPDX-License-Identifier: GPL-2.0-or-later
// The voxel terrain renderer (hand-written MMX assembly, 0x456ffe..0x459409).
//
// It casts one ray per screen column across the terrain's height map and
// draws the column bottom to top. Four entry points, each with a second
// path taken when [0x456ff0] == 1 ("wide": one ray fills two screen
// columns, records are taken two at a time):
//   FUN_00458f14  tiled map, 32-bit pixels   wide path 0x457a26
//   FUN_0045882d  tiled map,  8-bit pixels   wide path 0x45731b
//   FUN_00458bfe  flat map,  32-bit pixels   wide path 0x4576f8
//   FUN_0045851c  flat map,   8-bit pixels   wide path 0x456ffe
// The tiled versions keep the map in tiles that a cache table points to
// and call game code to unpack a tile that is not there (FUN_0048c210,
// 8-bit: FUN_0048c1a0). The flat versions read one height map of bytes and
// count steps in MM7.
//
// The caller passes a parameter block P:
//   +0x00 detail shift      +0x04 end of the step table   +0x08 height map
//   +0x0c colour map        +0x10 frame buffer            +0x14 depth buffer
//   +0x18 pitch (pixels)    +0x1c top row limit           +0x20 tile cache
//   +0x24 coarse height map +0x28 coarse step shift       +0x2c coarse map shift
//   +0x30 columns           +0x34 column count            +0x38 palette (flat 32-bit)
//   +0x3c out: all done     +0x40/+0x44 ray step increment (MMX)
//   +0x48 height step       +0x4c slope scale (16.16)
// Each column is 0x30 bytes: +0x00 step table position, +0x04 done,
// +0x08 buffer offset, +0x0c/+0x10 ray position (MMX), +0x14 ray height,
// +0x18/+0x1c ray step (MMX), +0x20 height slope, +0x24/+0x28 second ray
// (MMX), +0x2c height step.
//
// The original writes P's values into its own instructions on every call
// (about 25 constants), which made the emulator retranslate the loop each
// time. Here they are variables. The code follows the original instruction
// by instruction: registers are variables of the same names, memory
// accesses are the same accesses in the same order, and the state left
// behind (working variables at 0x456f70.., MMX registers, x87 tags) is the
// original's. DF_VERIFY=N checks that against the original.
//
// For speed (2026-12-08): three working variables written at every step
// (0x456fcc tile, 0x456fe4 steps since the coarse march, 0x456fd0 buffer
// offset) are kept in locals and stored before the tile unpacker runs and
// at the end, which leaves the same memory; and the registers never have
// their address taken (the tile call gets a copy), so that guest memory
// stores (bytes, which may alias anything) do not force them to memory.
#include "../game_patches.h"
#include "../log.h"
#include "mmx.h"
#include "native.h"

namespace df::game {

namespace {

using namespace mmx;

// The renderer's variables (in the code section originally, moved).
struct Vars {
    uint32_t f70, f74, f78, f7c, f80, f84, f88, f8c, fcc, fd0, fd4, fd8, fdc, fe4, fe8, fec, ff0;
    Vars()
        : f70(moved_addr(0x456f70)), f74(moved_addr(0x456f74)), f78(moved_addr(0x456f78)),
          f7c(moved_addr(0x456f7c)), f80(moved_addr(0x456f80)), f84(moved_addr(0x456f84)),
          f88(moved_addr(0x456f88)), f8c(moved_addr(0x456f8c)), fcc(moved_addr(0x456fcc)),
          fd0(moved_addr(0x456fd0)), fd4(moved_addr(0x456fd4)), fd8(moved_addr(0x456fd8)),
          fdc(moved_addr(0x456fdc)), fe4(moved_addr(0x456fe4)), fe8(moved_addr(0x456fe8)),
          fec(moved_addr(0x456fec)), ff0(moved_addr(0x456ff0)) {}
};

const Vars& vars() {
    static const Vars v;
    return v;
}

struct Cpu {
    uint32_t eax = 0, ebx = 0, ecx = 0, edx = 0, esi = 0, edi = 0, ebp = 0;
    Lanes mm[8] = {};  // MMX registers as lanes (mmx.h)
};

// The constants the original patches into its code.
struct Consts {
    uint32_t k48, hmap, cmap, pal, pitch, fb, zb, top, tiles, end;
    uint8_t s1, s2, s5;  // tiled: shift counts of the main loop (the other two are 0x1c)
    uint8_t f1, f2;      // flat: shift counts of the map index
    // FUN_00459392 (coarse march), set by FUN_004592e8
    uint8_t k8;
    uint32_t step_ebp, step_ebx, lmap, lend;
    uint8_t c_psrld, c_psrlq, c_pslld;
    uint32_t limit;  // steps before the next coarse march
};

// FUN_00459392: march in big steps (2^k8 fine steps) until the ray is below
// the coarse height map or past the step table, then back one step.
// EDX, ESI, EDI are saved and restored by the original.
[[gnu::always_inline]] inline void coarse(uint32_t& eax, uint32_t& ebx, uint32_t& ecx, uint32_t& ebp, Lanes& m0,
                                          Lanes& m1, Lanes& m2, Lanes& m3, Lanes& m4, Lanes& m5,
                                          const Consts& k) {
    m1 = pslld(m1, k.k8);
    eax <<= (k.k8 & 31);
    m3 = pslld(m3, k.k8);
    for (;;) {
        m0 = paddd(m0, m1);
        ebp += k.step_ebp;
        m4 = m0;
        ecx += eax;
        m2 = paddd(m2, m3);
        m5 = m0;
        m4 = psrld(m4, k.c_psrld);
        m5 = psrlq(m5, k.c_psrlq);
        m5 = pslld(m5, k.c_pslld);
        ebx += k.step_ebx;
        m4 = paddd(m4, m5);
        const uint32_t esi = lo(m4);
        const uint32_t edx = uint32_t(guest_read<uint8_t>(esi + k.lmap)) << 20;
        if (int32_t(ecx) < int32_t(edx)) break;
        if (ebp > k.lend) break;
    }
    ebp -= k.step_ebp;
    m0 = psubd(m0, m1);
    ecx -= eax;
    m2 = psubd(m2, m3);
    ebx -= k.step_ebx;
    m1 = psrad(m1, k.k8);
    eax = uint32_t(int32_t(eax) >> (k.k8 & 31));
    m3 = psrad(m3, k.k8);
}

// The call to the tile unpacker as the original makes it: push eax, ebx,
// ecx; push edi, [0x456f74], [0x456f70]; call; add esp, 0xc; pop ecx, ebx,
// eax. The callee sees the registers and MMX state the original has there;
// EDX and ESI are loaded again after it; EDI, EBP and the MMX registers are
// what the callee leaves.
void tile_callback(const Regs& r, Cpu& c, uint32_t fn, uint32_t f70, uint32_t f74) {
    static uint64_t calls = 0;
    if (++calls == 1 || calls % 10000 == 0) DF_LOG("terrain: %llu map tiles unpacked", (unsigned long long)calls);
    FpuState f = cpu_fpu_read();
#pragma GCC unroll 8
    for (int i = 0; i < 8; ++i) f.mm[i] = c.mm[i].q();
    f.fpsw &= ~0x3800;
    f.fptag = 0;  // after MMX instructions: all valid
    cpu_fpu_write(f);
    Regs at = r;
    at.eax = c.eax;
    at.ebx = c.ebx;
    at.ecx = c.ecx;
    at.edx = c.edx;
    at.esi = c.esi;
    at.edi = c.edi;
    at.ebp = c.ebp;
    at.esp = r.esp - 4 * 4;  // the original's pushes before the arguments
    const Regs after = call_function(at, fn, {f70, f74, c.edi}, 0);
    c.edx = after.edx;
    c.esi = after.esi;
    c.edi = after.edi;
    c.ebp = after.ebp;
    const FpuState g = cpu_fpu_read();
#pragma GCC unroll 8
    for (int i = 0; i < 8; ++i) c.mm[i] = g.mm[i];
}

// Tiled: map tiles + tile unpacker. Bpp: 4 (32-bit) or 1 (8-bit palette).
// Wide: the [0x456ff0] == 1 path.
template <bool Tiled, int Bpp, bool Wide>
void render(Regs& r) {
    static bool logged = false;
    if (!logged) {
        logged = true;
        DF_LOG("terrain: first frame drawn natively with the %s map, %d-bit pixels%s", Tiled ? "tiled" : "flat",
               Bpp * 8, Wide ? ", wide" : "");
    }
    const Vars& v = vars();
    // The emulated registers as plain locals (never in memory: guest stores
    // through byte pointers would otherwise force them there).
    uint32_t eax = 0, ebx = 0, ecx = 0, edx = 0, esi = 0, edi = 0, ebp = 0;
    Lanes m0, m1, m2, m3, m4, m5, m6, m7;
    // Working variables kept in locals (see the top); in memory at the end
    // and around the tile unpacker.
    uint32_t fcc = rd(v.fcc), fe4 = rd(v.fe4), fd0 = rd(v.fd0);
    {
        const FpuState f = cpu_fpu_read();  // what the original leaves untouched stays
        m0 = f.mm[0], m1 = f.mm[1], m2 = f.mm[2], m3 = f.mm[3];
        m4 = f.mm[4], m5 = f.mm[5], m6 = f.mm[6], m7 = f.mm[7];
    }
    eax = r.eax;
    ecx = r.ecx;
    const uint32_t P = stack_arg(r, 0);
    edx = P;

    wr(v.fd8, P);
    wr(v.fec, 1);
    wr(v.fdc, rd(P + 0x30));
    wr(v.fe8, rd(P + 0x34));
    eax = rd(P + 0x40);
    ebx = rd(P + 0x44);
    wr(v.f88, eax);
    wr(v.f8c, ebx);
    m3 = mk(eax, ebx);

    Consts k{};
    k.k48 = rd(P + 0x48);
    k.hmap = rd(P + 0x8);
    k.cmap = rd(P + 0xc);
    k.pitch = rd(P + 0x18);
    k.fb = rd(P + 0x10);
    if constexpr (!Tiled && Bpp == 4) k.pal = rd(P + 0x38);
    k.top = rd(P + 0x1c);
    k.zb = rd(P + 0x14);
    if constexpr (Tiled) k.tiles = rd(P + 0x20);
    k.end = rd(P + 0x4);
    ebx = rd(P);
    if constexpr (Tiled) {
        eax = 0x1a + ebx;
        k.s1 = uint8_t(6 - ebx);
        k.s2 = uint8_t(10 - ebx);
        k.s5 = uint8_t(eax);
    } else {
        k.f1 = uint8_t(0x16 + ebx);
        k.f2 = uint8_t(0x2c + 2 * ebx);
        ecx = ebx;
        eax = 0x3ffu >> (ecx & 31);
        ecx += 0x16;
        eax <<= (ecx & 31);
        wr(v.f88, eax);
        wr(v.f8c, eax);
        m6 = mk(eax, eax);
    }
    // FUN_004592e8 (EDX = P): constants of FUN_00459392.
    {
        const uint32_t p28 = rd(P + 0x28);
        k.k8 = uint8_t(p28);
        k.step_ebp = 4u << (p28 & 31);
        k.step_ebx = rd(P + 0x48) << (p28 & 31);
        k.c_psrld = uint8_t(0x20 - rd(P + 0x2c));
        k.c_psrlq = uint8_t(0x40 - rd(P + 0x2c));
        k.c_pslld = uint8_t(rd(P + 0x2c));
        k.lmap = rd(P + 0x24);
        k.lend = rd(P + 0x4);
        ecx = 1u << (p28 & 31);
        eax = 1u << (ecx & 31);
        k.limit = eax;
    }
    constexpr uint32_t kTileFn = Bpp == 4 ? 0x48c210 : 0x48c1a0;

    eax = rd(v.fe8);
    if (eax != 0) {
        for (;;) {  // one column (record)
            edx = rd(v.fdc);
            eax = rd(edx + 4);
            if (eax != 0) goto next;
            wr(v.fec, 0);
            eax = rd(edx + 0x14);
            if (int32_t(eax) > 0x10000000) {
                eax = rd(edx + 0x20);
                if (int32_t(eax) >= 0) {
                    wr(edx + 4, 1);
                    goto next;
                }
            }
            eax = rd(edx + 0xc);
            ebx = rd(edx + 0x10);
            wr(v.f70, eax);
            wr(v.f74, ebx);
            eax = rd(edx + 0x18);
            ebx = rd(edx + 0x1c);
            wr(v.f78, eax);
            wr(v.f7c, ebx);
            eax = rd(edx + 0x24);
            ebx = rd(edx + 0x28);
            wr(v.f80, eax);
            wr(v.f84, ebx);
            m0 = mk(rd(v.f70), rd(v.f74));
            m1 = mk(rd(v.f78), rd(v.f7c));
            m2 = mk(rd(v.f80), rd(v.f84));
            eax = rd(edx + 8);
            fd0 = eax;
            if constexpr (Tiled) fcc = 0xffffff;
            ebp = rd(edx);
            eax = rd(edx + 0x20);
            ebx = rd(edx + 0x2c);
            ecx = rd(edx + 0x14);
            coarse(eax, ebx, ecx, ebp, m0, m1, m2, m3, m4, m5, k);
            if constexpr (Tiled) {
                fe4 = 0;
            } else {
                m7 = psrld(m7, 0x1e);
                edi = fd0;
            }
        step:
            ebp += 4;
            m0 = paddd(m0, m1);
            ecx += eax;
            m2 = paddd(m2, m3);
            ebx += k.k48;
        sample:
            if constexpr (Tiled) {
                m4 = m0;
                m6 = m0;
                m4 = pslld(m4, k.s1);
                m6 = pslld(m6, k.s2);
                m4 = psrld(m4, 0x1c);
                m6 = psrld(m6, 0x1c);
                m5 = m4;
                m7 = m6;
                m5 = psrlq(m5, 0x1c);
                m7 = psrlq(m7, 0x1c);
                m4 = paddd(m4, m5);
                m6 = paddd(m6, m7);
                esi = lo(m4);
                edi = fcc;
                if (esi != edi) {
                    edi = esi;
                    fcc = esi;
                    m4 = m0;
                    m4 = psrld(m4, k.s5);
                    m5 = m4;
                    m4 = psrlq(m4, 0x1c);
                    m4 = paddd(m4, m5);
                    esi = lo(m4);
                    edx = rd(k.tiles + edi * 4);
                    if (edx != esi) {
                        edx = k.tiles;
                        wr(edx + edi * 4, esi);
                        wr(v.f70, lo(m0));
                        wr(v.f74, hi(m0));
                        wr(v.fcc, fcc);
                        wr(v.fe4, fe4);
                        wr(v.fd0, fd0);
                        Cpu t{eax, ebx, ecx, edx, esi, edi, ebp, {m0, m1, m2, m3, m4, m5, m6, m7}};
                        tile_callback(r, t, kTileFn, rd(v.f70), rd(v.f74));
                        eax = t.eax, ebx = t.ebx, ecx = t.ecx, edx = t.edx, esi = t.esi, edi = t.edi, ebp = t.ebp;
                        m0 = t.mm[0], m1 = t.mm[1], m2 = t.mm[2], m3 = t.mm[3];
                        m4 = t.mm[4], m5 = t.mm[5], m6 = t.mm[6], m7 = t.mm[7];
                        fcc = rd(v.fcc);
                        fe4 = rd(v.fe4);
                        fd0 = rd(v.fd0);
                    }
                }
                esi = lo(m6);
                edi = (edi << 8) + esi;
                esi = fe4;
                edx = uint32_t(guest_read<uint16_t>(edi * 2 + k.hmap)) << 16;
                esi += 1;
                fe4 = esi;
                if (int32_t(ecx) >= int32_t(edx)) goto below;
                // Under the terrain: draw.
                if constexpr (Bpp == 4)
                    edx = rd(edi * 4 + k.cmap);
                else
                    edx = (edx & ~0xffu) | guest_read<uint8_t>(edi + k.cmap);
                esi = rd(ebp);
                if constexpr (Bpp == 1 && Wide) edx = (edx & ~0xff00u) | (edx & 0xff) << 8;
                edi = fd0;
            } else {
                m4 = m0 & m6;
                m5 = m4;
                m4 = psrld(m4, k.f1);
                m5 = psrlq(m5, k.f2);
                m4 = paddd(m4, m5);
                esi = lo(m4);
                edx = uint32_t(guest_read<uint8_t>(esi + k.hmap)) << 20;
                m7 = pslld(m7, 1);
                if (int32_t(ecx) >= int32_t(edx)) goto below;
                // Under the terrain: draw.
                if constexpr (Bpp == 4) {
                    edx = guest_read<uint8_t>(esi + k.cmap);
                    esi = rd(ebp);
                    m5 = guest_read<uint64_t>(edx * 8 + k.pal);
                } else {
                    edx = (edx & ~0xffu) | guest_read<uint8_t>(esi + k.cmap);
                    esi = rd(ebp);
                    if constexpr (Wide) edx = (edx & ~0xff00u) | (edx & 0xff) << 8;
                }
            }
            m0 = psubd(m0, m2);
            ecx -= ebx;
            m1 = psubd(m1, m3);
            eax -= k.k48;
            if constexpr (Tiled && Bpp == 4 && !Wide) {
                wr(edi * 4 + k.fb, edx);
                wr(edi * 2 + k.zb, esi);
                wr(edi * 4 + k.fb + 4, edx);
            } else if constexpr (Tiled && Bpp == 4 && Wide) {
                wr(edi * 4 + k.fb, edx);
                wr(edi * 4 + k.fb + 4, edx);
                wr(edi * 4 + k.fb + 8, edx);
                wr(edi * 4 + k.fb + 12, edx);
                wr(edi * 2 + k.zb, esi);
                wr(edi * 2 + k.zb + 4, esi);
            } else if constexpr (!Tiled && Bpp == 4 && !Wide) {
                wr64(edi * 4 + k.fb, m5);
                wr(edi * 2 + k.zb, esi);
            } else if constexpr (!Tiled && Bpp == 4 && Wide) {
                wr64(edi * 4 + k.fb, m5);
                wr(edi * 2 + k.zb, esi);
                wr64(edi * 4 + k.fb + 8, m5);
                wr(edi * 2 + k.zb + 4, esi);
            } else if constexpr (Bpp == 1 && !Wide) {
                wr8(edi + k.fb, edx);
                wr(edi * 2 + k.zb, esi);
                wr8(edi + k.fb + 1, edx);
            } else {  // 8-bit, wide
                wr16(edi + k.fb, edx);
                wr(edi * 2 + k.zb, esi);
                wr16(edi + k.fb + 2, edx);
                wr(edi * 2 + k.zb + 4, esi);
            }
            edi -= k.pitch;
            m0 = psubd(m0, m1);
            ecx -= eax;
            m2 = psubd(m2, m3);
            ebx -= k.k48;
            ebp -= 4;
            if constexpr (Tiled) {
                fe4 = 0;
                fd0 = edi;
            }
            if (int32_t(edi) >= int32_t(k.top)) {
                if constexpr (!Tiled) m7 = psrld(m7, 0x1e);
                goto sample;
            }
            wr(v.fd4, 1);
            goto store;
        below:
            if (ebp > k.end) {
                wr(v.fd4, 0);
                goto store;
            }
            if constexpr (Tiled)
                edx = fe4;
            else
                edx = lo(m7);
            if (edx < k.limit) goto step;
            coarse(eax, ebx, ecx, ebp, m0, m1, m2, m3, m4, m5, k);
            if constexpr (Tiled)
                fe4 = 0;
            else
                m7 = psrld(m7, 0x1e);
            goto step;
        store: {  // save the column's state
            esi = rd(v.fdc);
            wr(esi, ebp);
            wr(esi + 0x20, eax);
            wr(esi + 0x2c, ebx);
            wr(esi + 0x14, ecx);
            if constexpr (Tiled) {
                eax = fd0;
                wr(esi + 8, eax);
            } else {
                wr(esi + 8, edi);
            }
            eax = lo(m0);
            ebx = lo(m1);
            wr(esi + 0xc, eax);
            wr(esi + 0x18, ebx);
            m0 = psrlq(m0, 0x20);
            m1 = psrlq(m1, 0x20);
            eax = lo(m0);
            ebx = lo(m1);
            wr(esi + 0x10, eax);
            wr(esi + 0x1c, ebx);
            eax = lo(m2);
            m2 = psrlq(m2, 0x20);
            ebx = lo(m2);
            wr(esi + 0x24, eax);
            wr(esi + 0x28, ebx);
            eax = rd(v.fd4);
            wr(esi + 4, eax);
            edx = rd(v.fd8);
            ebx = rd(edx + 0x4c);
            for (uint32_t off : {0x18u, 0x1cu, 0x20u}) {  // imul ecx; shrd eax, edx, 16
                eax = rd(esi + off);
                ecx = ebx;
                const int64_t p = int64_t(int32_t(eax)) * int64_t(int32_t(ecx));
                edx = uint32_t(uint64_t(p) >> 32);
                eax = uint32_t(uint64_t(p) >> 16);
                wr(esi + off, eax);
            }
        }
        next:
            edx = rd(v.fdc);
            eax = rd(v.fe8);
            edx += 0x30;
            eax -= 1;
            if constexpr (Wide) {
                edx += 0x30;
                eax -= 1;
            }
            wr(v.fdc, edx);
            wr(v.fe8, eax);
            if (eax <= (Wide ? 1u : 0u)) break;
        }
    }
    wr(v.fcc, fcc);
    wr(v.fe4, fe4);
    wr(v.fd0, fd0);
    // emms; P+0x3c = all done.
    edx = rd(v.fd8);
    eax = rd(v.fec);
    wr(edx + 0x3c, eax);
    FpuState f = cpu_fpu_read();
    const Lanes out[8] = {m0, m1, m2, m3, m4, m5, m6, m7};
    for (int i = 0; i < 8; ++i) f.mm[i] = out[i].q();
    f.fpsw &= ~0x3800;  // MMX instructions set the stack top to 0
    f.fptag = 0xFFFF;   // emms: all empty
    cpu_fpu_write(f);
    // EBX, ESI, EDI, EBP: saved and restored by the original.
    r.eax = eax;
    r.ecx = ecx;
    r.edx = edx;
    ret_near(r);
}

template <bool Tiled, int Bpp>
void entry(Regs& r) {
    if (rd(vars().ff0) == 1)
        render<Tiled, Bpp, true>(r);
    else
        render<Tiled, Bpp, false>(r);
}

}  // namespace

DF_NATIVE(0x458f14, terrain_tiled32) { entry<true, 4>(r); }
DF_NATIVE(0x45882d, terrain_tiled8) { entry<true, 1>(r); }
DF_NATIVE(0x458bfe, terrain_flat32) { entry<false, 4>(r); }
DF_NATIVE(0x45851c, terrain_flat8) { entry<false, 1>(r); }

}  // namespace df::game
