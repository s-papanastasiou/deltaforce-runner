// SPDX-License-Identifier: GPL-2.0-or-later
// The object renderer: a model's triangles to triangle records, drawn at
// once (poly.cpp) or queued.
//
// Model M: +0 flags (1: the other transform), +4/+8 for the transform,
// +0xc triangle count, +0x10 triangles (0x48 bytes each), +0x18 normals
// (three int16, 8 bytes each).
// Triangle T: +0 flags (1: a normal per vertex) and the face normal (high
// half), +4..+0x18 two attributes per vertex (texture u, v), +0x1c/+0x1e/
// +0x20 the vertex numbers (int16; -1 at +0x1c: no triangle), +0x22/+0x24
// the normals of vertices 1 and 2 (vertex 0's at +0x20, high half),
// +0x44 the material.
// Projected vertices: 32 bytes each from 0xaaacb0: +0 depth, +0x18/+0x1c
// screen x and y (16.16).
// Records R: 0x68 bytes each from 0xa760f0, [0xad3dc4] in use (at most
// 2000): +0 the mode flags for the fillers, +4 three vertices as
// draw_triangle takes them, +0x64 the material.
// Material: +0x10/+0x11 flag bytes, +0x1f variant (with +0x11 & 0x40: the
// material that follows, 0x4c bytes each), +0x38..+0x40 specular.
#include <climits>
#include <utility>

#include "mmx.h"
#include "native.h"
#include "geometry.h"
#include "poly.h"

namespace df::game {

namespace {

// FUN_0046aff0: the shade of a normal (three int16), __cdecl(normal,
// material, back): 16.16, from 1 to 60 (0x3c0000). Diffuse against the
// light [0xad3d80..] (scaled by [0xad3da4], plus [0xad3da0]; a negative
// value counts a quarter), or with material +0x10 & 0x20 the material's
// +0x3c; then, when material +0x38 is not 0, specular against
// [0xad3d90..], raised to the power 2^(material +0x40) and scaled by
// +0x38 and [0xad3da8]. back: the normal faces away (negated).
int32_t shade(uint32_t n, uint32_t mat, bool back) {
    auto light = [n, back](uint32_t l) {
        int32_t v = mulshr(int32_t(ld<int16_t>(n)), ld(l), 22) + mulshr(ld(n) >> 16, ld(l + 4), 22) +
                    mulshr(ld(n + 2) >> 16, ld(l + 8), 22);
        v <<= 2;
        return back ? -v : v;
    };
    int32_t s;
    if (ld<uint8_t>(mat + 0x10) & 0x20) {
        s = ld(mat + 0x3c);
    } else {
        int32_t d = light(0xad3d80);
        if (d < 0) d = ((d ^ (d >> 31)) - (d >> 31)) >> 2;
        s = ld(0xad3da0) + mulshr(ld(0xad3da4), d, 16);
    }
    if (ld(mat + 0x38) != 0) {
        int32_t sp = light(0xad3d90);
        if (sp > 0) {
            for (uint32_t i = 0; i < ld<uint8_t>(mat + 0x40); ++i) sp = mulshr(sp, sp, 16);
            s += mulshr(ld(0xad3da8), mulshr(sp, ld(mat + 0x38), 16), 16);
        }
    }
    s <<= 5;
    if (s > 0x3c0000) return 0x3c0000;
    return s < 0x10000 ? 0x10000 : s;
}

constexpr uint32_t kProjected = 0xaaacb0, kRecords = 0xa760f0, kRecordCount = 0xad3dc4;
constexpr uint32_t kTriCount = 0xad3db8, kClipped = 0xa1c370;

int32_t iabs(int32_t v) { return (v ^ (v >> 31)) - (v >> 31); }

// FUN_0045cda0: out = m * v, __cdecl(m, v, out): a 3x4 matrix (10.22)
// times a vector, plus the translation. Returns out's z (EAX).
int32_t xform(uint32_t m, const int32_t v[3], uint32_t out) {
    int32_t o[3];
    for (uint32_t i = 0; i < 3; ++i) {
        const uint32_t row = m + 16 * i;
        o[i] = mulshr(ld(row), v[0], 22) + mulshr(ld(row + 4), v[1], 22) + mulshr(ld(row + 8), v[2], 22) +
               ld(row + 0xc);
    }
    st(out, o[0]);
    st(out + 8, o[2]);
    st(out + 4, o[1]);
    return o[2];
}

// A model vertex: three int16 and a fourth (the bone, for FUN_00469fc0).
void vertex(uint32_t v, int32_t out[3]) {
    out[0] = int32_t(ld<int16_t>(v)) << 8;
    out[1] = (ld(v) >> 16) << 8;
    out[2] = (ld(v + 2) >> 16) << 8;
}

// pmaddwd: per 32-bit lane, the sum of the products of its two int16.
uint64_t pmaddwd(uint64_t a, uint64_t b) {
    auto lane = [](uint32_t x, uint32_t y) {
        return uint32_t(int32_t(int16_t(x)) * int32_t(int16_t(y)) + int64_t(int16_t(x >> 16)) * int16_t(y >> 16));
    };
    return mmx::mk(lane(uint32_t(a), uint32_t(b)), lane(uint32_t(a >> 32), uint32_t(b >> 32)));
}

// FUN_00469dc0: the model's n vertices by matrix m to the transformed
// vertices (32 bytes each from 0xaaacb0), __cdecl(m, n, vertices);
// [0xad3db4] = n. With MMX ([0xad3d2c]): the matrix cut to 16 bits (its
// bits 8..23) and pmaddwd, results >> 6; this path also copies the next
// vertex's 8 bytes to +0xc/+0x10. Without: FUN_0045cda0 per vertex.
void transform(uint32_t m, int32_t n, uint32_t v) {
    uint32_t out = kProjected;
    if (ld(0xad3d2c) != 0 && n != 0) {
        auto w = [m](uint32_t i) { return (ld<uint32_t>(m + 4 * i) & 0xffff00) >> 8; };
        const uint64_t m4 = mmx::mk(w(0) | w(1) << 16, w(4) | w(5) << 16), m6 = mmx::mk(w(8) | w(9) << 16, 0);
        const uint64_t m5 = mmx::mk(w(2), w(6)), m7 = mmx::mk(w(10), 0);
        const int32_t tx = ld(m + 0xc), ty = ld(m + 0x1c), tz = ld(m + 0x2c);
        uint64_t mm0 = 0, mm1 = 0, mm2 = 0, mm3 = 0;
        for (int32_t i = n; i != 0; --i, v += 8, out += 0x20) {
            const uint32_t xy = ld<uint32_t>(v), zw = ld<uint32_t>(v + 4);
            mm0 = pmaddwd(mmx::mk(xy, xy), m4);
            mm1 = pmaddwd(mmx::mk(zw, zw), m5);
            mm2 = pmaddwd(mmx::mk(xy, xy), m6);
            mm3 = pmaddwd(mmx::mk(zw, zw), m7);
            mm0 = mmx::psrad(mmx::paddd(mm0, mm1), 6);
            mm2 = mmx::psrad(mmx::paddd(mm2, mm3), 6);
            st<uint32_t>(out, mmx::lo(mm0) + uint32_t(tx));
            st<uint32_t>(out + 8, mmx::lo(mm2) + uint32_t(tz));
            mm0 = mmx::psrlq(mm0, 32);
            st<uint32_t>(out + 4, mmx::lo(mm0) + uint32_t(ty));
            st(out + 0xc, ld(v + 8));
            st(out + 0x10, ld(v + 0xc));
        }
        FpuState f = cpu_fpu_read();
        const uint64_t mm[8] = {mm0, mm1, mm2, mm3, m4, m5, m6, m7};
        for (int i = 0; i < 8; ++i) {
            f.mm[i] = mm[i];
            f.exp[i] = 0xffff;  // an MMX write sets the exponent field
        }
        f.fpsw &= ~0x3800;  // and the stack top to 0
        f.fptag = 0xffff;   // emms
        cpu_fpu_write(f);
    } else {
        for (int32_t i = 0; i < n; ++i, v += 8, out += 0x20) {
            int32_t p[3];
            vertex(v, p);
            xform(m, p, out);
        }
    }
    st(0xad3db4, n);
}

// FUN_00469fc0: the same with a matrix per vertex (64 bytes each from
// mats, numbered by the vertex's fourth int16), __cdecl(mats, n, vertices).
void transform_skinned(uint32_t mats, int32_t n, uint32_t v) {
    uint32_t out = kProjected;
    for (int32_t i = 0; i < n; ++i, v += 8, out += 0x20) {
        int32_t p[3];
        vertex(v, p);
        xform(mats + (uint32_t(ld(v + 4) >> 16) << 6), p, out);
    }
    st(0xad3db4, n);
}

// FUN_0046a040: project the transformed vertices in front of the near
// plane ([0x8d12ac]; depth at +0): +0x18/+0x1c = the centre
// ([0x8cfa78], [0x8cfa7c]) minus +4/+8 times focal ([0x8cfa74]) / depth,
// 16.16. The others keep their old screen position.
void project() {
    const int32_t focal = ld(0x8cfa74) << 16, cx = ld(0x8cfa78) << 16, cy = ld(0x8cfa7c) << 16;
    uint32_t p = kProjected;
    for (int32_t i = 0; i < ld(0xad3db4); ++i, p += 0x20) {
        const int32_t d = ld(p);
        if (d < ld(0x8d12ac)) continue;
        const int32_t k = mulshr(int32_t(int64_t(0x100000000) / d), focal, 16);
        st(p + 0x18, cx - mulshr(ld(p + 4), k, 16));
        st(p + 0x1c, cy - mulshr(ld(p + 8), k, 16));
    }
}

// FUN_0046a110: a new transformed vertex ([0xad3db4], not counted yet)
// where the edge from vertex ia (distance da to the plane) to ib (db)
// crosses the plane, __cdecl(ia, ib, da, db, ua, ub, va, vb): t =
// |da| / (|da| + |db|) in 10.22 (at most 1.0), position and the two
// texture coordinates (to +0xc/+0x10) interpolated from ia's.
void clip_vertex(int32_t ia, int32_t ib, int32_t da, int32_t db, int32_t ua, int32_t ub, int32_t va, int32_t vb) {
    const int32_t a = iabs(da << 6), b = iabs(db << 6);
    int32_t t = int32_t((int64_t(a) << 22) / int32_t(a + b));
    if (t > 0x400000) t = 0x400000;
    const uint32_t pa = kProjected + 32 * uint32_t(ia), pb = kProjected + 32 * uint32_t(ib);
    const uint32_t out = kProjected + 32 * ld<uint32_t>(0xad3db4);
    for (uint32_t k = 0; k < 0xc; k += 4) st(out + k, ld(pa + k) + mulshr(t, ld(pb + k) - ld(pa + k), 22));
    st(out + 0xc, ua + mulshr(t, ub - ua, 22));
    st(out + 0x10, va + mulshr(t, vb - va, 22));
}

// FUN_0046a250: clip the triangles at 0xa1c370 ([0xad3db8] of them)
// against the plane n.p >= d (10.22), __cdecl(nx, ny, nz, d). Corner k of
// a triangle: vertex number at +0x1c + 2k (int16), texture u at +4 + 4k,
// v at +0x10 + 4k. All three behind: removed (-1); one behind: cut to a
// quadrilateral, the second triangle appended; two behind: shortened.
void clip_plane(int32_t nx, int32_t ny, int32_t nz, int32_t dist) {
    int32_t count = ld(kTriCount);
    auto u = [](uint32_t tri, int k) { return ld(tri + 4 + 4 * uint32_t(k)); };
    auto v = [](uint32_t tri, int k) { return ld(tri + 0x10 + 4 * uint32_t(k)); };
    // Corner k of tri becomes the new vertex, which is then counted.
    auto take = [](uint32_t tri, int k) {
        const uint32_t n = ld<uint32_t>(0xad3db4);
        st<uint16_t>(tri + 0x1c + 2 * uint32_t(k), uint16_t(n));
        st(tri + 4 + 4 * uint32_t(k), ld(kProjected + 32 * n + 0xc));
        st(tri + 0x10 + 4 * uint32_t(k), ld(kProjected + 32 * n + 0x10));
    };
    auto next = [] { st(0xad3db4, ld(0xad3db4) + 1); };
    uint32_t tri = kClipped;
    for (int32_t i = 0; i < ld(kTriCount); ++i, tri += 0x48) {
        if (ld<uint16_t>(tri + 0x1c) == 0xffff) continue;
        int32_t idx[3], d[3];
        uint32_t mask = 0;
        for (uint32_t k = 0; k < 3; ++k) {
            idx[k] = ld(tri + 0x1a + 2 * k) >> 16;
            const uint32_t p = kProjected + 32 * uint32_t(idx[k]);
            d[k] = mulshr(ld(p), nx, 22) + mulshr(ld(p + 4), ny, 22) + mulshr(ld(p + 8), nz, 22) - dist;
            if (d[k] < 0) mask |= 1u << k;
        }
        if (mask == 0) continue;
        // A corner that stays, a corner that goes: the vertex between them.
        auto cut = [&](int in, int out) { clip_vertex(idx[in], idx[out], d[in], d[out], u(tri, in), u(tri, out), v(tri, in), v(tri, out)); };
        auto copy = [&] {
            const uint32_t t2 = kClipped + 0x48 * uint32_t(count++);
            for (uint32_t k = 0; k < 0x48; k += 4) st(t2 + k, ld(tri + k));
            return t2;
        };
        switch (mask) {
        case 1: {  // corner 0 behind
            const uint32_t t2 = copy();
            cut(1, 0), take(t2, 0), next();
            cut(2, 0), take(tri, 0), take(t2, 2), next();
            break;
        }
        case 2: {
            const uint32_t t2 = copy();
            cut(2, 1), take(t2, 1), next();
            cut(0, 1), take(tri, 1), take(t2, 0), next();
            break;
        }
        case 4: {
            const uint32_t t2 = copy();
            cut(0, 2), take(t2, 2), next();
            cut(1, 2), take(tri, 2), take(t2, 1), next();
            break;
        }
        case 3: cut(2, 0), take(tri, 0), next(), cut(2, 1), take(tri, 1), next(); break;
        case 5: cut(1, 0), take(tri, 0), next(), cut(1, 2), take(tri, 2), next(); break;
        case 6: cut(0, 1), take(tri, 1), next(), cut(0, 2), take(tri, 2), next(); break;
        default: st<uint16_t>(tri + 0x1c, 0xffff); break;  // all behind
        }
    }
    st(kTriCount, count);
}

// FUN_0046a930: clip against the view's planes the model crosses,
// __cdecl(flags): 2 near (0x8d12a0), 4 (0x8d12b0), 8 (0x8d12c0), 0x20
// (0x8d12e0), 0x10 (0x8d12d0), in that order; each plane nx, ny, nz, d.
void clip(uint32_t flags) {
    static constexpr std::pair<uint32_t, uint32_t> kPlanes[] = {
        {2, 0x8d12a0}, {4, 0x8d12b0}, {8, 0x8d12c0}, {0x20, 0x8d12e0}, {0x10, 0x8d12d0}};
    for (const auto& [bit, plane] : kPlanes)
        if (flags & bit) clip_plane(ld(plane), ld(plane + 4), ld(plane + 8), ld(plane + 0xc));
}

// --- the lights in the model's frame -------------------------------------------
//
// Matrices: three rows of 0x10 bytes (x, y, z in 10.22, then the
// translation), a fourth row at +0x30.. (+0x3c: 1.0 in 16.16). Here as 16
// words (m[i] = the word at +4 * i).
using Mat = int32_t[16];

void load_mat(uint32_t at, Mat m) {
    for (int i = 0; i < 16; ++i) m[i] = ld(at + 4 * uint32_t(i));
}

// FUN_0045cfe0: __cdecl(m), the determinant of the 3x3 part (10.22).
int32_t det3(const Mat m) {
    int32_t s = mulshr(m[0], mulshr(m[5], m[10], 22), 22);
    s += mulshr(m[1], mulshr(m[6], m[8], 22), 22);
    s += mulshr(m[2], mulshr(m[4], m[9], 22), 22);
    s -= mulshr(m[0], mulshr(m[6], m[9], 22), 22);
    s -= mulshr(m[1], mulshr(m[4], m[10], 22), 22);
    s -= mulshr(m[2], mulshr(m[5], m[8], 22), 22);
    return s;
}

// FUN_0045d090: __cdecl(src, dst): the transpose of the 3x3 part divided
// by its determinant, the translation negated (not rotated), +0x3c 1.0.
// Words +0x30..+0x38 of dst are left as they were. Returns the last
// product (EAX).
int32_t invert(const Mat m, uint32_t dst) {
    st(dst + 0xc, -m[3]);
    st(dst + 0x1c, -m[7]);
    st(dst + 0x3c, 0x10000);
    st(dst + 0x2c, -m[11]);
    const int32_t d = det3(m);
    const int64_t q64 = d ? (int64_t(0x400000) << 22) / d : INT64_MAX;
    if (q64 > INT32_MAX || q64 < INT32_MIN) cpu_fatal(Regs{}, "FUN_0045d090: divide error (determinant %08x)", d);
    const int32_t q = int32_t(q64);
    static constexpr int kSrc[9] = {0, 4, 8, 1, 5, 9, 2, 6, 10};
    static constexpr uint32_t kDst[9] = {0, 4, 8, 0x10, 0x14, 0x18, 0x20, 0x24, 0x28};
    int32_t v = 0;
    for (int i = 0; i < 9; ++i) st(dst + kDst[i], v = mulshr(q, m[kSrc[i]], 22));
    return v;
}

// FUN_0045cf30: __cdecl(m, v, out): out = the 3x3 part times v (10.22),
// stored after all three are computed. Returns z.
int32_t rotate(uint32_t m, uint32_t v, uint32_t out) {
    const int32_t vx = ld(v), vy = ld(v + 4), vz = ld(v + 8);
    int32_t r[3];
    for (uint32_t i = 0; i < 3; ++i) {
        const uint32_t row = m + 0x10 * i;
        r[i] = mulshr(ld(row), vx, 22) + mulshr(ld(row + 4), vy, 22) + mulshr(ld(row + 8), vz, 22);
    }
    st(out, r[0]);
    st(out + 8, r[2]);
    st(out + 4, r[1]);
    return r[2];
}

// FUN_0046b140: __cdecl(m, scale): the two light directions 0xad3d40 and
// 0xad3d50 into the model's frame (the inverse of m, in a local at
// `local`) at 0xad3d80 and 0xad3d90, and [0xad3d60..68] times scale
// (16.16) at 0xad3da0..a8. Returns the last.
int32_t model_lights(uint32_t m, int32_t scale, uint32_t local) {
    Mat src;
    load_mat(m, src);
    invert(src, local);
    rotate(local, 0xad3d40, 0xad3d80);
    rotate(local, 0xad3d50, 0xad3d90);
    st(0xad3da0, mulshr(scale, ld(0xad3d60), 16));
    st(0xad3da4, mulshr(scale, ld(0xad3d64), 16));
    const int32_t z = mulshr(scale, ld(0xad3d68), 16);
    st(0xad3da8, z);
    return z;
}

}  // namespace

DF_CDECL_VOID(0x46a110, clip_vertex_native) { clip_vertex(a.i(0), a.i(1), a.i(2), a.i(3), a.i(4), a.i(5), a.i(6), a.i(7)); }
DF_CDECL_VOID(0x46a250, clip_plane_native) { clip_plane(a.i(0), a.i(1), a.i(2), a.i(3)); }
DF_CDECL_VOID(0x46a930, clip_native) { clip(a[0]); }
const NativeDeferred clip_vertex_deferred(0x46a110), clip_plane_deferred(0x46a250), clip_deferred(0x46a930);

DF_CDECL(0x45cda0, xform_native) {
    const int32_t v[3] = {ld(a[1]), ld(a[1] + 4), ld(a[1] + 8)};
    return uint32_t(xform(a[0], v, a[2]));
}
DF_CDECL_VOID(0x469dc0, transform_native) { transform(a[0], a.i(1), a[2]); }
DF_CDECL_VOID(0x469fc0, transform_skinned_native) { transform_skinned(a[0], a.i(1), a[2]); }
DF_CDECL_VOID(0x46a040, project_native) { project(); }
const NativeDeferred xform_deferred(0x45cda0), transform_deferred(0x469dc0), skinned_deferred(0x469fc0),
    project_deferred(0x46a040);

DF_CDECL(0x46aff0, shade_native) { return uint32_t(shade(a[0], a[1], a[2] != 0)); }
const NativeDeferred shade_deferred(0x46aff0);

DF_CDECL(0x45cfe0, det3_native) {
    Mat m;
    load_mat(a[0], m);
    return uint32_t(det3(m));
}
DF_CDECL(0x45d090, invert_native) {
    Mat m;
    load_mat(a[0], m);
    return uint32_t(invert(m, a[1]));
}
DF_CDECL(0x45cf30, rotate_native) { return uint32_t(rotate(a[0], a[1], a[2])); }
DF_CDECL(0x46b140, model_lights_native) {
    Frame f(a);
    f.alloc(4);  // push ebx
    return uint32_t(model_lights(a[0], a.i(1), f.alloc(0x40)));
}
// FUN_0045cf30 has four other callers, all emulated: for them the
// crossing would cost more than its few instructions.
const NativeDeferred det3_deferred(0x45cfe0), invert_deferred(0x45d090), rotate_deferred(0x45cf30),
    lights_deferred(0x46b140);

// FUN_0046b1d0: draw a model, __cdecl(model, matrices, clip, index). The
// lights in the model's frame (FUN_0046b140); then its
// vertices are transformed; with clip set (and not 0x40) the triangles
// are copied to 0xa1c370 and clipped there (FUN_0046a930: new vertices
// after the model's); then all are projected. Each triangle facing the camera (or two-sided: material
// +0x10 & 2, then drawn with vertices 1 and 2 swapped) gets a record; it
// is drawn at once (FUN_00462df0) unless [0xad3d7c] & 1 (counted only),
// [0xad3d28] (queued: [0xad3d20] list 0xa165ac for material +0x11 & 4,
// [0xad3dac] list 0xa184ec for modes 0x700, [0xad3d24] list 0xa1a42c) or
// the mode has 0x700 bits ([0xad3dbc] list 0xaa8d6c). [0xad3d78] counts
// the triangles, [0xad3d74] += the model's.
DF_CDECL_VOID(0x46b1d0, draw_model) {
    const uint32_t model = a[0], mats = a[1], clip_flags = a[2];
    const uint32_t m = mats + (a[3] << 6);
    Frame f(a);
    f.alloc(0x10);  // the original's pushes
    f.alloc(0x40);  // and locals
    {
        Frame l(Args{f.enter({m, 0x10000}, 0x46b1ef)});
        l.alloc(4);                              // its push ebx
        model_lights(m, 0x10000, l.alloc(0x40));  // and its local matrix
    }
    if (ld<uint8_t>(model) & 1) transform_skinned(mats, ld(model + 4), ld<uint32_t>(model + 8));
    else transform(m, ld(model + 4), ld<uint32_t>(model + 8));
    uint32_t tri;
    if (clip_flags == 0 || (clip_flags & 0x40)) {
        tri = ld<uint32_t>(model + 0x10);
        st(kTriCount, ld(model + 0xc));
    } else {
        st(kTriCount, 0);
        for (int32_t i = 0; i < ld(model + 0xc); ++i) {
            const uint32_t from = ld<uint32_t>(model + 0x10) + 0x48 * uint32_t(i), to = kClipped + 0x48 * uint32_t(i);
            for (uint32_t k = 0; k < 0x48; k += 4) st(to + k, ld(from + k));
            st(kTriCount, ld(kTriCount) + 1);
        }
        clip(clip_flags);
        tri = kClipped;
    }
    project();
    const uint32_t normals = ld<uint32_t>(model + 0x18);
    for (int32_t i = 0; i < ld(kTriCount); ++i, tri += 0x48) {
        if (ld<uint16_t>(tri + 0x1c) == 0xffff) continue;
        const int32_t slot = ld(kRecordCount);
        if (slot >= 2000) return;
        const uint32_t rec = kRecords + 0x68 * uint32_t(slot), v = rec + 4;
        uint32_t mat = ld<uint32_t>(tri + 0x44);
        if ((ld<uint8_t>(mat + 0x11) & 0x40) && ld<uint8_t>(mat + 0x1f) <= 10)
            mat += uint32_t(ld(0xad3cf0 + 4 * uint32_t(ld<uint8_t>(mat + 0x1f))) * 0x4c);
        if (ld<uint8_t>(mat + 0x11) & 8) continue;
        const int32_t idx[3] = {ld(tri + 0x1a) >> 16, ld(tri + 0x1c) >> 16, ld(tri + 0x1e) >> 16};
        for (uint32_t k = 0; k < 3; ++k) {
            const uint32_t p = kProjected + 32 * uint32_t(idx[k]), out = v + 0x20 * k;
            st(out, ld(p + 0x18));
            st(out + 4, ld(p + 0x1c));
            st(out + 0xc, ld(tri + 4 + 4 * k));
            st(out + 0x10, ld(tri + 0x10 + 4 * k));
        }
        // Facing: the sign of the screen-space cross product.
        const int32_t dx1 = (ld(v + 0x20) - ld(v)) >> 4, dy1 = (ld(v + 0x24) - ld(v + 4)) >> 4;
        const int32_t dx2 = (ld(v + 0x40) - ld(v)) >> 4, dy2 = (ld(v + 0x44) - ld(v + 4)) >> 4;
        bool back = false;
        if (mulshr(dx1, dy2, 16) - mulshr(dy1, dx2, 16) > 0) {
            if (!(ld<uint8_t>(mat + 0x10) & 2)) continue;
            back = true;
            if ((ld<uint8_t>(mat + 0x11) & 0x40) && ld<uint8_t>(mat + 0x1f) == 0x7f) mat += 0x4c;
        }
        for (uint32_t k = 0; k < 3; ++k) st(v + 0x20 * k + 8, ld(kProjected + 32 * uint32_t(idx[k])) << 6);
        if (ld<uint8_t>(mat + 0x10) & 0x40) {
            // Decals: all three at the nearest depth, a little nearer.
            const int32_t d0 = ld(v + 8), d1 = ld(v + 0x28), d2 = ld(v + 0x48);
            int32_t d;
            if (d0 > d1 || d0 > d2) d = (d1 > d2 || d1 > d0) ? d2 : d1;
            else d = d0;
            d -= 0x10;
            for (uint32_t k = 0; k < 3; ++k) st(v + 0x20 * k + 8, d);
        }
        const uint8_t f10 = ld<uint8_t>(mat + 0x10), f11 = ld<uint8_t>(mat + 0x11);
        uint32_t mode = (f10 & 2) ? 0x40 : 0;
        if (f10 & 1) mode |= 0x10;
        if ((f11 & 2) && !(f11 & 0x80)) mode |= 0x20;
        if (f10 & 8) mode |= 0x100;
        if (f11 & 0x80) mode |= 0x200;
        if (f10 & 0x80) mode |= 0x400;
        if (ld<uint8_t>(tri) & 1) {
            // A normal per vertex: Gouraud, unless the shades are close.
            const int32_t s0 = shade(normals + 8 * uint32_t(ld(tri + 0x20) >> 16), mat, back);
            st(v + 0x14, s0);
            const int32_t s1 = shade(normals + 8 * uint32_t(ld(tri + 0x22) >> 16), mat, back);
            st(v + 0x34, s1);
            const int32_t s2 = shade(normals + 8 * uint32_t(ld(tri + 0x24) >> 16), mat, back);
            st(v + 0x54, s2);
            if (iabs(s0 - s1) < 0x10000 && iabs(s1 - s2) < 0x10000) {
                st(v + 0x34, s0);
                st(v + 0x54, s0);
                mode |= 4;
            } else {
                mode |= 8;
            }
        } else {
            const int32_t s = shade(normals + 8 * uint32_t(ld(tri) >> 16), mat, back);
            st(v + 0x14, s);
            st(v + 0x34, s);
            st(v + 0x54, s);
            mode |= 4;
        }
        if (back)
            for (uint32_t k = 0; k < 0x20; k += 4) {
                const int32_t t = ld(v + 0x20 + k);
                st(v + 0x20 + k, ld(v + 0x40 + k));
                st(v + 0x40 + k, t);
            }
        st(rec, mode);
        st(rec + 0x64, mat);
        if (!(ld<uint8_t>(0xad3d7c) & 1)) {
            auto queue = [rec, slot](uint32_t count, uint32_t list) {
                st(kRecordCount, slot + 1);
                st(count, ld(count) + 1);
                st(list + 4 * ld<uint32_t>(count), rec);
            };
            if (ld(0xad3d28) != 0) {
                if (ld<uint8_t>(mat + 0x11) & 4) queue(0xad3d20, 0xa165ac);
                else if (mode & 0x700) queue(0xad3dac, 0xa184ec);
                else queue(0xad3d24, 0xa1a42c);
            } else if (mode & 0x700) {
                queue(0xad3dbc, 0xaa8d6c);
            } else {
                object_triangle(f.enter({mode, v, mat}, 0x46b765));
            }
        }
        st(0xad3d78, ld(0xad3d78) + 1);
    }
    st(0xad3d74, ld(0xad3d74) + ld(kTriCount));
}

void model_draw(const Regs& at) { draw_model(Args{at}); }

// FUN_0044d5e0: draw an object of several models, __cdecl(object, clip,
// state), reached through a function table. Its matrix: state+0x24 (the
// position and angles, FUN_0045d1e0) in the camera's frame (0x8d1340).
// Which of the object's models (object+0x9c, 0x70 bytes each) are drawn
// depends on state+0xe0: 0 models 0, 1, 2; 1 models 0 and 3; 2 models 0,
// 1, 5. For 0x10, 0x11 and 0x20 some are drawn with that matrix moved by
// minus an offset (object+0xa4: +0 or +0xc): 0x10 models 1, 2, 4;
// 0x11 model 2; 0x20 models 1 and 4. Other states draw nothing.
DF_CDECL_VOID(0x44d5e0, draw_object_parts) {
    const uint32_t obj = a[0], clip = a[1], state = a[2];
    Frame f(a);
    f.alloc(0x10);                     // the original's pushes
    const uint32_t L = f.alloc(0x98);  // and locals
    const uint32_t moved = L, mat = L + 0x40, pos = L + 0x80;
    {
        Frame g(Args{f.enter({mat, state + 0x24}, 0x44d60d)});
        g.alloc(0x10);
        object_matrix(mat, state + 0x24, g.alloc(0x48));
    }
    mat_mul(0x8d1340, mat, mat);
    st(pos + 0xc, 0);
    st(pos + 0x10, 0);
    st(pos + 0x14, 0);
    const uint32_t models = ld<uint32_t>(obj + 0x9c);
    auto draw = [&](uint32_t model, uint32_t m, uint32_t ret) { model_draw(f.enter({model, m, clip, 0}, ret)); };
    auto offset_matrix = [&](uint32_t off, uint32_t ret) {
        const uint32_t o = ld<uint32_t>(obj + 0xa4) + off;
        st(pos, -ld(o));
        st(pos + 4, -ld(o + 4));
        st(pos + 8, -ld(o + 8));
        Frame g(Args{f.enter({moved, pos}, ret)});
        g.alloc(0x10);
        object_matrix(moved, pos, g.alloc(0x48));
        mat_mul(mat, moved, moved);
    };
    switch (ld<uint32_t>(state + 0xe0)) {
    case 0:
        draw(models, mat, 0x44d84d);
        draw(models + 0x70, mat, 0x44d867);
        draw(models + 0xe0, mat, 0x44d883);
        break;
    case 1:
        draw(models, mat, 0x44d667);
        draw(models + 0x150, mat, 0x44d683);
        break;
    case 2:
        draw(models, mat, 0x44d8a4);
        draw(models + 0x70, mat, 0x44d8be);
        draw(models + 0x230, mat, 0x44d8da);
        break;
    case 0x10:
        offset_matrix(0, 0x44d705);
        draw(models + 0x70, moved, 0x44d730);
        draw(models + 0xe0, moved, 0x44d74c);
        draw(models + 0x1c0, moved, 0x44d768);
        break;
    case 0x11:
        offset_matrix(0xc, 0x44d94b);
        draw(models + 0xe0, moved, 0x44d978);
        break;
    case 0x20:
        offset_matrix(0, 0x44d7e5);
        draw(models + 0x70, moved, 0x44d810);
        draw(models + 0x1c0, moved, 0x44d82c);
        break;
    default:
        break;
    }
}

}  // namespace df::game
