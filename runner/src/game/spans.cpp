// SPDX-License-Identifier: GPL-2.0-or-later
// Polygon span fillers of the assembly module at 0x4686d0 (MMX): the
// inner loops that draw buildings, vehicles, people and other objects.
// The module's set-up (FUN_004686d0) puts them in the function table at
// 0xa164f0..; three of them took about a third of the mission time near
// the first mission's base. 32-bit pixels / 8-bit pixels:
//   0x468cda / 0x468b78  textured                       (span_tex[8])
//   0x4690cc / 0x468f62  textured, texel 0 transparent  (span_tex_key[8])
//   0x4694df / 0x469345  textured and shaded            (span_tex_shade[8])
//   0x469945 / 0x4697a0  shaded, texel 0 transparent    (span_tex_shade_key[8]:
//             palm fronds; the 32-bit one's two working variables,
//             0x4696ab/0x4696af, are on its own code page, so in the
//             emulator every pixel pair threw away the loop's translation)
// Each 8-bit one has the same set-up as its 32-bit one; its pixels are
// bytes at [edi + fb], the colour table's byte replaces only the low byte
// of the texel register, and the shaded ones keep the shade (0x3f00 bits)
// in that register instead of adding it from working variables.
//
// Each draws one horizontal span with a 16-bit depth test, two pixels per
// step (both at the same depth): texture u, v in 16.16 in two MMX lanes,
// the texel looked up in a table of 32-bit colours.
// Span record S (one argument, __cdecl):
//   +0x00 first pixel   +0x04 pixel count   +0x08 u   +0x0c v
//   +0x10 depth (16.16) +0x14 shade (shaded)        +0x18 u step
//   +0x1c v step        +0x20 depth step    +0x24 shade step (shaded)
// Texture record T = [0x468a50]: +0x14 u bits, +0x18 v bits, +0x24 texels.
//
// The depth buffer, frame buffer and colour table addresses and three
// shift counts are written into the loops' instructions by other code
// whenever they change (placeholders 0x1234567 and 0x77 in the file),
// which made the emulator translate these loops again and again. Here they
// are read from those instruction bytes at each call, so they are always
// the ones the game wrote last. Working variables (0x468a30.., moved),
// registers and MMX state are left as the original leaves them;
// DF_VERIFY=N checks that against the original.
#include "../game_patches.h"
#include "mmx.h"
#include "native.h"

namespace df::game {

namespace {

using namespace mmx;

enum class Kind { Tex, TexKey, TexShade, TexShadeKey };

// Where a variant's patched constants are: the three shift-count bytes
// (psrld mm6 / psrld mm7 / pslld mm7) and the displacements of the
// depth-buffer reads and writes, colour-table reads and frame-buffer
// writes, for the first and the second pixel of a step.
struct Sites {
    uint32_t sh[3];
    uint32_t zr1, pal1, zw1, fb1, zr2, pal2, zw2, fb2;
    uint32_t shade1 = 0x469250, shade2 = 0x469254;  // shaded: working variables (before moving)
};

constexpr Sites kTex{{0x468da6, 0x468daa, 0x468dae}, 0x468dd8, 0x468de4, 0x468dec, 0x468df3,
                     0x468e05, 0x468e11, 0x468e19, 0x468e20};
constexpr Sites kTexKey{{0x469198, 0x46919c, 0x4691a0}, 0x4691ce, 0x4691da, 0x4691e2, 0x4691e9,
                        0x4691ff, 0x46920b, 0x469213, 0x46921a};
constexpr Sites kTexShade{{0x4695db, 0x4695df, 0x4695e3}, 0x469630, 0x46963c, 0x469644, 0x46964b,
                          0x46965a, 0x469666, 0x46966e, 0x469675};
constexpr Sites kTexShadeKey{{0x469a41, 0x469a45, 0x469a49}, 0x469a9a, 0x469aa6, 0x469aae, 0x469ab5,
                             0x469acb, 0x469ad7, 0x469adf, 0x469ae6, 0x4696ab, 0x4696af};
constexpr Sites kTex8{{0x468c44, 0x468c48, 0x468c4c}, 0x468c74, 0x468c7f, 0x468c87, 0x468c8d,
                      0x468c9f, 0x468caa, 0x468cb2, 0x468cb8};
constexpr Sites kTexKey8{{0x46902e, 0x469032, 0x469036}, 0x469062, 0x46906d, 0x469075, 0x46907b,
                         0x469091, 0x46909c, 0x4690a4, 0x4690aa};
constexpr Sites kTexShade8{{0x469441, 0x469445, 0x469449}, 0x46947c, 0x469487, 0x46948f, 0x469495,
                           0x4694a4, 0x4694af, 0x4694b7, 0x4694bd};
constexpr Sites kTexShadeKey8{{0x46989c, 0x4698a0, 0x4698a4}, 0x4698db, 0x4698e6, 0x4698ee, 0x4698f4,
                              0x46990a, 0x469915, 0x46991d, 0x469923};

struct Vars {
    uint32_t a30 = moved_addr(0x468a30), a34 = moved_addr(0x468a34), a50 = moved_addr(0x468a50),
             a54 = moved_addr(0x468a54);
};

// pslld with an MMX register as the count: all 64 bits count.
inline uint64_t pslld_q(uint64_t a, uint64_t n) { return n > 31 ? 0 : pslld(a, uint8_t(n)); }
inline uint16_t rd16(uint32_t a) { return guest_read<uint16_t>(a); }
inline uint8_t rd8(uint32_t a) { return guest_read<uint8_t>(a); }

template <Kind K, bool B8 = false>
void span(Regs& r, const Sites& s) {
    static const Vars v;
    const uint32_t P = stack_arg(r, 0);
    wr(v.a54, P);
    const uint32_t T = rd(v.a50);
    uint32_t eax = rd(P + 0x4), ebx = 0, ecx = r.ecx, edx = P;
    if (int32_t(eax) <= 0) {  // nothing to draw; no MMX instruction ran
        r.eax = eax;
        r.edx = edx;
        ret_near(r);
        return;
    }
    uint64_t mm[8];
    FpuState f = cpu_fpu_read();  // nothing between here and the end changes it
    for (int i = 0; i < 8; ++i) mm[i] = f.mm[i];
    auto pair = [&](uint32_t a, uint32_t b) {
        wr(v.a30, a);
        wr(v.a34, b);
        return mk(a, b);
    };
    constexpr bool shaded = K == Kind::TexShade || K == Kind::TexShadeKey;
    const uint32_t sv1 = moved_addr(s.shade1), sv2 = moved_addr(s.shade2);
    if constexpr (shaded) {
        ecx = 16 - rd(T + 0x14);
        mm[0] = mm[6] = pair(rd(P + 0x8) << (ecx & 31), (rd(P + 0x8) + rd(P + 0x18)) << (ecx & 31));
        ecx = 16 - rd(T + 0x18);
        mm[2] = mm[7] = pair(rd(P + 0xc) << (ecx & 31), (rd(P + 0xc) + rd(P + 0x1c)) << (ecx & 31));
        mm[4] = pair(rd(P + 0x14), rd(P + 0x10));
        ecx = 16 - rd(T + 0x14);
        eax = (rd(P + 0x18) << 1) << (ecx & 31);
        mm[1] = pair(eax, eax);
        ecx = 16 - rd(T + 0x18);
        eax = (rd(P + 0x1c) << 1) << (ecx & 31);
        mm[3] = pair(eax, eax);
        eax = rd(P + 0x24) << 1;
        ebx = rd(P + 0x20) << 1;
        mm[5] = pair(eax, ebx);
    } else {
        ecx = 16 - rd(T + 0x14);
        eax = rd(P + 0x8);
        mm[0] = pslld_q(pair(eax, eax + rd(P + 0x18)), ecx);
        ecx = 16 - rd(T + 0x18);
        eax = rd(P + 0xc);
        mm[2] = pslld_q(pair(eax, eax + rd(P + 0x1c)), ecx);
        mm[4] = mk(rd(P + 0x10), 0);
        ecx = 16 - rd(T + 0x14);
        eax = (rd(P + 0x18) << 1) << (ecx & 31);
        mm[1] = pair(eax, eax);
        ecx = 16 - rd(T + 0x18);
        eax = (rd(P + 0x1c) << 1) << (ecx & 31);
        mm[3] = pair(eax, eax);
        eax = rd(P + 0x20) << 1;
        mm[5] = mk(eax, 0);
        mm[6] = mm[0];
        mm[7] = mm[2];
    }
    uint32_t edi = rd(P);
    const uint32_t ebp = edi + rd(P + 0x4);
    const uint32_t esi = rd(T + 0x24);
    const uint8_t sh0 = rd8(s.sh[0]), sh1 = rd8(s.sh[1]), sh2 = rd8(s.sh[2]);
    const uint32_t zr1 = rd(s.zr1), pal1 = rd(s.pal1), zw1 = rd(s.zw1), fb1 = rd(s.fb1);
    const uint32_t zr2 = rd(s.zr2), pal2 = rd(s.pal2), zw2 = rd(s.zw2), fb2 = rd(s.fb2);

    // One pixel: depth test against the buffer (BX's low half), then colour.
    auto pixel = [&](uint32_t& c, uint32_t zr, uint32_t pal, uint32_t zw, uint32_t fb) {
        ebx = (ebx & 0xffff0000u) | rd16(edi * 2 + zr);
        if (uint16_t(eax) < uint16_t(ebx)) {
            if constexpr (B8) {  // mov cl,[ecx+pal] / mov [edi+fb],cl
                c = (c & 0xffffff00u) | rd8(c + pal);
                guest_write<uint16_t>(edi * 2 + zw, uint16_t(eax));
                guest_write<uint8_t>(edi + fb, uint8_t(c));
            } else {
                c = rd(c * 4 + pal);
                guest_write<uint16_t>(edi * 2 + zw, uint16_t(eax));
                wr(edi * 4 + fb, c);
            }
        }
    };
    for (;;) {
        mm[6] = psrld(mm[6], sh0);
        mm[7] = psrld(mm[7], sh1);
        mm[7] = pslld(mm[7], sh2);
        mm[6] = paddd(mm[6], mm[7]);
        mm[7] = mm[4];
        eax = lo(mm[6]);
        if constexpr (shaded) {
            mm[7] = psrld(mm[7], 8);
            ecx = lo(mm[7]);
            mm[6] = psrlq(mm[6], 32);
            ecx &= 0x3f00;
            ebx = lo(mm[6]);
            edx = ecx;
            mm[7] = psrlq(mm[7], 0x28);
            eax += esi;
            ebx += esi;
            if constexpr (B8) {  // mov cl,[eax] / mov dl,[ebx]: the shade stays above
                ecx = (ecx & 0xffffff00u) | rd8(eax);
                edx = (edx & 0xffffff00u) | rd8(ebx);
            } else {
                wr(sv1, ecx);
                wr(sv2, edx);
                ecx = rd8(eax) + rd(sv1);
                edx = rd8(ebx) + rd(sv2);
            }
            if constexpr (K == Kind::TexShade) {
                eax = lo(mm[7]);
                pixel(ecx, zr1, pal1, zw1, fb1);
                if (++edi >= ebp) break;
                pixel(edx, zr2, pal2, zw2, fb2);
            } else {  // the texel (low byte) 0 is transparent
                if (uint8_t(ecx) != 0) {
                    eax = lo(mm[7]);
                    pixel(ecx, zr1, pal1, zw1, fb1);
                }
                if (++edi >= ebp) break;
                if (uint8_t(edx) != 0) {
                    eax = lo(mm[7]);
                    pixel(edx, zr2, pal2, zw2, fb2);
                }
            }
        } else {
            mm[7] = psrld(mm[7], 16);
            mm[6] = psrlq(mm[6], 32);
            ebx = lo(mm[6]);
            eax += esi;
            ebx += esi;
            ecx = rd8(eax);
            edx = rd8(ebx);
            if (K == Kind::Tex || ecx != 0) {
                eax = lo(mm[7]);
                pixel(ecx, zr1, pal1, zw1, fb1);
            }
            if (++edi >= ebp) break;
            if (K == Kind::Tex || edx != 0) {
                eax = lo(mm[7]);
                pixel(edx, zr2, pal2, zw2, fb2);
            }
        }
        mm[0] = paddd(mm[0], mm[1]);
        mm[2] = paddd(mm[2], mm[3]);
        mm[6] = mm[0];
        mm[7] = mm[2];
        mm[4] = paddd(mm[4], mm[5]);
        if (++edi >= ebp) break;
    }
    for (int i = 0; i < 8; ++i) f.mm[i] = mm[i];
    f.fpsw &= ~0x3800;  // MMX instructions set the stack top to 0
    f.fptag = 0;        // and mark every register valid (no emms here)
    cpu_fpu_write(f);
    // EBX, ESI, EDI, EBP: saved and restored by the original.
    r.eax = eax;
    r.ecx = ecx;
    r.edx = edx;
    ret_near(r);
}

// The set-up of each variant (called once per polygon with the parameter
// block P, before the spans): P goes to [0x468a50] (the spans read the
// texture record from it), and the values the loops use are patched into
// their instructions, each only when it differs from the variant's cached
// copy (five dwords: frame buffer, depth buffer, colours, u bits, v bits):
//   P+0x20 frame buffer -> fb1/fb2 of both loops
//   P+0x1c depth buffer -> zr1/zw1/zr2/zw2 of both loops
//   colours -> pal1/pal2: textured, P+0x28 plus the shade row
//       ((P+4 & 0x3f0000) >> 8 for 8-bit colours, >> 6 for 32-bit, the
//       latter written only when the former changed); shaded, P+0x28
//   P+0x14 u bits -> psrld mm6 by 32-u, pslld mm7 by u
//   P+0x18 v bits -> psrld mm7 by 32-v
// Returns with EAX = P+0x18 (the last load), the other registers kept.
void patch32(uint32_t at, uint32_t v) { cpu_write_code(at, &v, 4); }
void patch8(uint32_t at, uint8_t v) { cpu_write_code(at, &v, 1); }

template <Kind K>
void setup(Regs& r, uint32_t cache, const Sites& s32, const Sites& s8) {
    constexpr bool shaded = K == Kind::TexShade || K == Kind::TexShadeKey;
    const uint32_t p = guest_read<uint32_t>(r.esp + 4);
    guest_write<uint32_t>(moved_addr(0x468a50), p);
    auto changed = [cache](int i, uint32_t v) {
        const uint32_t at = moved_addr(cache + 4 * uint32_t(i));
        if (guest_read<uint32_t>(at) == v) return false;
        guest_write<uint32_t>(at, v);
        return true;
    };
    if (const uint32_t fb = guest_read<uint32_t>(p + 0x20); changed(0, fb))
        for (uint32_t at : {s8.fb1, s8.fb2, s32.fb1, s32.fb2}) patch32(at, fb);
    if (const uint32_t z = guest_read<uint32_t>(p + 0x1c); changed(1, z))
        for (uint32_t at : {s8.zr1, s8.zw1, s8.zr2, s8.zw2, s32.zr1, s32.zw1, s32.zr2, s32.zw2}) patch32(at, z);
    const uint32_t colours = guest_read<uint32_t>(p + 0x28), shade = guest_read<uint32_t>(p + 4) & 0x3f0000;
    if (shaded) {
        if (changed(2, colours))
            for (uint32_t at : {s8.pal1, s8.pal2, s32.pal1, s32.pal2}) patch32(at, colours);
    } else if (changed(2, colours + (shade >> 8))) {
        patch32(s8.pal1, colours + (shade >> 8));
        patch32(s8.pal2, colours + (shade >> 8));
        patch32(s32.pal1, colours + (shade >> 6));
        patch32(s32.pal2, colours + (shade >> 6));
    }
    if (const uint32_t u = guest_read<uint32_t>(p + 0x14); changed(3, u)) {
        patch8(s8.sh[0], uint8_t(0x20 - u));
        patch8(s8.sh[2], uint8_t(u));
        patch8(s32.sh[0], uint8_t(0x20 - u));
        patch8(s32.sh[2], uint8_t(u));
    }
    const uint32_t v = guest_read<uint32_t>(p + 0x18);
    if (changed(4, v)) {
        patch8(s8.sh[1], uint8_t(0x20 - v));
        patch8(s32.sh[1], uint8_t(0x20 - v));
    }
    r.eax = v;
    ret_near(r);
}

}  // namespace

DF_NATIVE(0x468a6c, setup_tex) { setup<Kind::Tex>(r, 0x468a58, kTex, kTex8); }
DF_NATIVE(0x468e56, setup_tex_key) { setup<Kind::TexKey>(r, 0x468e42, kTexKey, kTexKey8); }
DF_NATIVE(0x469258, setup_tex_shade) { setup<Kind::TexShade>(r, 0x46923c, kTexShade, kTexShade8); }
DF_NATIVE(0x4696b3, setup_tex_shade_key) { setup<Kind::TexShadeKey>(r, 0x469697, kTexShadeKey, kTexShadeKey8); }

DF_NATIVE(0x468cda, span_tex) { span<Kind::Tex>(r, kTex); }
DF_NATIVE(0x4690cc, span_tex_key) { span<Kind::TexKey>(r, kTexKey); }
DF_NATIVE(0x4694df, span_tex_shade) { span<Kind::TexShade>(r, kTexShade); }
DF_NATIVE(0x469945, span_tex_shade_key) { span<Kind::TexShadeKey>(r, kTexShadeKey); }
DF_NATIVE(0x468b78, span_tex8) { span<Kind::Tex, true>(r, kTex8); }
DF_NATIVE(0x468f62, span_tex_key8) { span<Kind::TexKey, true>(r, kTexKey8); }
DF_NATIVE(0x469345, span_tex_shade8) { span<Kind::TexShade, true>(r, kTexShade8); }
DF_NATIVE(0x4697a0, span_tex_shade_key8) { span<Kind::TexShadeKey, true>(r, kTexShadeKey8); }

}  // namespace df::game
