// SPDX-License-Identifier: GPL-2.0-or-later
// Fixed-point geometry: matrices and the view test of a sphere.
//
// Matrices are 3x4, rows of int32 (rotation 10.22 fixed point, then the
// translation), 48 bytes. Products are (a * b) >> 22 of the 64-bit result
// (imul; shrd eax,edx,22).
#include "geometry.h"

#include <utility>

#include "native.h"

namespace df::game {

// FUN_0045cb40: out = a * b (b applied first), __cdecl(a, b, out). Built in
// a local copy first, so out may be a or b.
void mat_mul(uint32_t pa, uint32_t pb, uint32_t out) {
    int32_t m[12];
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 4; ++j) {
            int32_t v = 0;
            for (int k = 0; k < 3; ++k) v += mulshr(ld(pa + 4 * (4 * i + k)), ld(pb + 4 * (4 * k + j)), 22);
            if (j == 3) v += ld(pa + 4 * (4 * i + 3));
            m[4 * i + j] = v;
        }
    for (int i = 0; i < 12; ++i) st(out + 4 * i, m[i]);
}

namespace {

DF_CDECL_VOID(0x45cb40, matrix_mul) { mat_mul(a[0], a[1], a[2]); }

// FUN_004776c0: __cdecl(angle, &sin, &cos): angles are 32-bit (a full turn
// is 2^32); 2048 steps from the tables at 0xbd0068 (sine) and [0x4fb2f8]
// (cosine), linear in between (10.22). Returns the cosine.
int32_t sin_cos(uint32_t angle, uint32_t p_sin, uint32_t p_cos) {
    const uint32_t i = angle >> 21;
    const int32_t frac = int32_t(angle & 0x1fffff);
    const uint32_t ct = ld<uint32_t>(0x4fb2f8);
    const int32_t s0 = ld(0xbd0068 + 4 * i), c0 = ld(ct + 4 * i);
    const int32_t s = mulshr(frac, ld(0xbd0068 + 4 * (i + 1)) - s0, 21) + s0;
    st(p_sin, s);
    const int32_t c = mulshr(frac, ld(ct + 4 * (i + 1)) - c0, 21) + c0;
    st(p_cos, c);
    return c;
}

// FUN_0045c910: __cdecl(m): the identity (the 3x4 part).
void mat_identity(uint32_t m) {
    for (uint32_t i = 0; i < 12; ++i) st(m + 4 * i, (i % 5 == 0) ? 0x400000 : 0);
}

// FUN_0045c970: __cdecl(m, axis, cos, sin): a rotation about x (0), y (1)
// or z (other), the 3x4 part.
void mat_rotation(uint32_t m, uint32_t axis, int32_t c, int32_t s) {
    int32_t v[12] = {};
    if (axis == 0) {
        v[0] = 0x400000, v[5] = c, v[6] = -s, v[9] = s, v[10] = c;
    } else if (axis == 1) {
        v[5] = 0x400000, v[0] = c, v[2] = -s, v[8] = s, v[10] = c;
    } else {
        v[10] = 0x400000, v[0] = c, v[1] = -s, v[4] = s, v[5] = c;
    }
    for (uint32_t i = 0; i < 12; ++i) st(m + 4 * i, v[i]);
}

// FUN_0045cae0: __cdecl(m, x, y, z): the identity with translation x, y, z.
void mat_translation(uint32_t m, int32_t x, int32_t y, int32_t z) {
    mat_identity(m);
    st(m + 0xc, x);
    st(m + 0x1c, y);
    st(m + 0x2c, z);
}

}  // namespace

// FUN_0045d1e0: __cdecl(m, obj): an object's matrix from its position
// obj+0, +4, +8 and angles about x (+0x14), y (+0x10), z (+0xc), each
// rotation only when its angle is not 0 (the last one applied first):
// m = translation * rz * ry * rx, built in a local matrix at `local`;
// m is used as the scratch for each factor.
void object_matrix(uint32_t m, uint32_t obj, uint32_t local) {
    mat_identity(local);
    static constexpr std::pair<uint32_t, uint32_t> kAngles[] = {{0x14, 0}, {0x10, 1}, {0xc, 2}};
    for (const auto& [off, axis] : kAngles) {
        const uint32_t angle = ld<uint32_t>(obj + off);
        if (!angle) continue;
        const uint32_t sc = local + 0x40;  // its sine at +0x44, cosine at +0x40
        sin_cos(angle, sc + 4, sc);
        mat_rotation(m, axis, ld(sc), ld(sc + 4));
        mat_mul(m, local, local);
    }
    mat_translation(m, ld(obj), ld(obj + 4), ld(obj + 8));
    mat_mul(m, local, m);
}

namespace {

DF_CDECL(0x4776c0, sin_cos_native) { return uint32_t(sin_cos(a[0], a[1], a[2])); }
DF_CDECL(0x45c910, mat_identity_native) {
    mat_identity(a[0]);
    return a[0];
}
DF_CDECL(0x45c970, mat_rotation_native) {
    mat_rotation(a[0], a[1], a.i(2), a.i(3));
    return a[0];
}
DF_CDECL(0x45cae0, mat_translation_native) {
    mat_translation(a[0], a.i(1), a.i(2), a.i(3));
    return a[0];
}
// Leaves with emulated callers (FUN_004776c0 has 22): installed only for
// DF_VERIFY.
const NativeDeferred sin_cos_deferred(0x4776c0), identity_deferred(0x45c910), rotation_deferred(0x45c970),
    translation_deferred(0x45cae0);

// Installed: its 35 callers are emulated, but each call made up to four
// calls into the native matrix product.
DF_CDECL_VOID(0x45d1e0, object_matrix_native) {
    Frame f(a);
    f.alloc(0x10);  // the original's pushes
    object_matrix(a[0], a[1], f.alloc(0x48));
}

// FUN_0044acf0: is a sphere (centre p in the camera's frame, radius rad) in
// view, __cdecl(view, p, rad). Returns 1 when outside one of the five
// planes; else flags of the planes it lies fully inside (2 near, 4/8 the
// two side planes, 0x10/0x20 top and bottom), or 0x3e when nearer than its
// radius. In view it projects p in place to screen x, y (and keeps depth)
// and sets the projected radius; the result also goes to view+0x1960.
DF_CDECL(0x44acf0, sphere_in_view) {
    const uint32_t v = a[0], p = a[1];
    const int32_t rad = a.i(2);
    const int32_t x = ld(p), y = ld(p + 4), z = ld(p + 8);
    uint32_t flags = 0;
    st(v + 0x1960, 1);
    int32_t d = mulshr(x, ld(v + 0x1880), 22) - ld(v + 0x188c);
    if (d < -rad) return 1;
    if (d <= rad) flags = 2;
    if (d + rad > 0x3fc0000) return 1;
    // The four side planes: x and y (or x and z) against each plane's normal.
    struct Plane {
        uint32_t nx, n2;
        bool z;
        uint32_t bit;
    };
    static constexpr Plane kPlanes[] = {
        {0x1890, 0x1894, false, 4}, {0x18a0, 0x18a4, false, 8}, {0x18b0, 0x18b8, true, 0x10}, {0x18c0, 0x18c8, true, 0x20}};
    for (const Plane& pl : kPlanes) {
        d = mulshr(ld(v + pl.nx), x, 22) + mulshr(ld(v + pl.n2), pl.z ? z : y, 22);
        if (d < -rad) return 1;
        if (d <= rad) flags |= pl.bit;
    }
    if (x < rad) {
        st(v + 0x1960, 0x3e);
        st(v + 0x1964, 0x4000000);
        return 0x3e;
    }
    // Perspective scale: (2^32 / x) * (focal << 16) >> 16, all 16.16.
    const int32_t inv = int32_t(int64_t(0x100000000) / x);
    const int32_t k = mulshr(inv, ld(v + 0x54) << 16, 16);
    st(v + 0x1964, mulshr(k, rad, 16));
    st(v + 0x1960, int32_t(flags));
    st(p, ld(v + 0x60) - mulshr(y, k, 16));
    st(p + 8, x);
    st(p + 4, ld(v + 0x64) - mulshr(z, k, 16));
    return flags;
}

}  // namespace

}  // namespace df::game
