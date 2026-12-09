// SPDX-License-Identifier: GPL-2.0-or-later
// Polygon set-up: from a triangle's vertices to the spans the span fillers
// (spans.cpp) draw.
//
//   FUN_00462df0 draw_triangle  a triangle of an object: by its size on
//                             screen draw_poly, or one or three pixels
//   FUN_00462280 poly_extent  vertex order, view test, size on screen
//   FUN_004614c0 plot3, FUN_004613c0 plot1  the pixel cases
//   FUN_00461fd0 draw_poly    one polygon: gradients, edges, filler, then
//                             the filler's set-up and each span (spans.cpp)
//   FUN_00461690 poly_gradients  the attributes' steps per pixel and row
//   FUN_004683b0 pick_filler  the set-up and span functions for the flags
//   FUN_00461e30 poly_edges   the long edge and the two short ones, row by row
//   FUN_00461b10 edge_setup   one edge
//   FUN_00461cd0 edge_span    step both edges one row, add the span
//
// Vertices: 32 bytes, x and y (16.16 screen), then four attributes at +8,
// +0xc, +0x10, +0x14 (texture u and v, shade..), the screen column and row
// as integers at +0x18/+0x1c (FUN_00462df0 sets them). FUN_00462280 sorts
// the vertex numbers by column ([0x8ee208], [0x8ee20c], [0x8ee210]) and by
// row ([0x8ee214], [0x8ee218], [0x8ee21c]: top to bottom).
// Gradients (FUN_00461690, in draw_poly's frame): flags, then each
// attribute's step per pixel (16.16) and per row at +4/+8, +0xc/+0x10,
// +0x14/+0x18, +0x1c/+0x20.
// An edge: x (16.16), four attributes, the step of each per row.
// The view ([0x8ee1e0]): +0x34/+0x3c left/right clip column, +0x38/+0x40
// top/bottom clip row, +0x50 bits per pixel, +0x68 + 4 * row the address of
// each row. Spans (40 bytes each from 0x8ee220, [0x8ee1f8] of them): start
// (row offset in pixels plus the first column), width, the four attributes
// at the first pixel, their steps per pixel.
//
// The edges of the polygon being drawn and draw_poly's parameter block live
// in guest memory below the caller's stack (Frame), where the emulated
// functions and the span fillers can see them. Within the cluster, calls
// are C++ calls.
#include <utility>

#include "native.h"
#include "poly.h"

namespace df::game {

namespace {

constexpr uint32_t kView = 0x8ee1e0, kSpanCount = 0x8ee1f8, kSpans = 0x8ee220;
constexpr uint32_t kTop = 0x8ee214, kMid = 0x8ee218, kBottom = 0x8ee21c;

// FUN_00461b10: the edge from vertex va down to vb into e. 0 (and e as it
// was) when it is flat or steeper than 32 pixels per row.
int edge_setup(uint32_t e, uint32_t va, uint32_t vb, uint32_t g) {
    const int32_t dx = (ld(vb) - ld(va)) >> 6, dy = (ld(vb + 4) - ld(va + 4)) >> 6;
    if (dy == 0) return 0;
    const int32_t s = int32_t(uint32_t(dx) << 10) / dy;
    const int32_t sign = s >> 31;
    if (((s ^ sign) - sign) > 0x200000) return 0;  // |s| as cdq/xor/sub (INT_MIN stays negative)
    const int32_t y = ld(va + 4);
    // From the vertex to the centre of the row above the first one (the
    // first edge_span steps down to it).
    const int32_t pre = int32_t(uint32_t(((y + 0x8000) >> 16) - 1) << 16) + 0x8000 - y;
    const int32_t slope = int32_t(uint32_t(s) << 6);
    const int32_t px = mulshr(pre, slope, 16);  // x moved by the pre-step
    st(e, ld(va) + px);
    // Attributes at the edge's start: along x by px, along y by pre.
    static constexpr uint32_t kAttr[4] = {0xc, 0x10, 0x8, 0x14};
    for (int i = 0; i < 4; ++i)
        st(e + 4 + 4 * i, ld(va + kAttr[i]) + mulshr(ld(g + 4 + 8 * i), px, 16) + mulshr(ld(g + 8 + 8 * i), pre, 16));
    st(e + 0x14, slope);
    for (int i = 0; i < 4; ++i) st(e + 0x18 + 4 * i, mulshr(slope, ld(g + 4 + 8 * i), 16) + ld(g + 8 + 8 * i));
    return 1;
}

// FUN_00461cd0: step both edges one row down and add the span between them.
void edge_span(int32_t row, uint32_t l, uint32_t r, uint32_t g) {
    const uint32_t view = ld<uint32_t>(kView);
    if (row > ld(view + 0x40)) return;
    const uint32_t span = kSpans + 40 * ld<uint32_t>(kSpanCount);
    for (int i = 0; i < 5; ++i) st(l + 4 * i, ld(l + 4 * i) + ld(l + 0x14 + 4 * i));
    st(r, ld(r) + ld(r + 0x14));
    int32_t last = (ld(r) - 0x8000) >> 16;
    int32_t first = (ld(l) + 0x8000) >> 16;
    if (ld(r) <= ld(l)) return;
    if (row < ld(view + 0x38) || last < ld(view + 0x34) || first > ld(view + 0x3c)) return;
    for (int i = 0; i < 4; ++i) {
        st(span + 8 + 4 * i, ld(l + 4 + 4 * i));
        st(span + 0x18 + 4 * i, ld(g + 4 + 8 * i));
    }
    // Clipped on the left: step the attributes to the first visible column.
    for (; first < ld(ld<uint32_t>(kView) + 0x34); ++first)
        for (int i = 0; i < 4; ++i) st(span + 8 + 4 * i, ld(span + 8 + 4 * i) + ld(g + 4 + 8 * i));
    const uint32_t v = ld<uint32_t>(kView);
    if (last > ld(v + 0x3c)) last = ld(v + 0x3c);
    uint32_t start = ld<uint32_t>(v + 0x68 + 4 * uint32_t(row)) - ld<uint32_t>(v + 0x68);
    if (ld(v + 0x50) == 0x20) start >>= 2;
    st(span, int32_t(start + uint32_t(first)));
    const int32_t width = last - first + 1;
    st(span + 4, width);
    if (width > 0) st(kSpanCount, ld(kSpanCount) + 1);
}

// FUN_00461e30: all spans of the triangle (count reset first). 0 when the
// long edge (top to bottom) is flat or too steep. `edges`: room for two
// edges (0x48 bytes each) in guest memory.
int poly_edges(uint32_t poly, uint32_t g, uint32_t edges) {
    const uint32_t a = edges, b = edges + 0x48;
    auto vertex = [poly](uint32_t which) { return poly + 32 * ld<uint32_t>(which); };
    if (!edge_setup(a, vertex(kTop), vertex(kBottom), g)) return 0;
    // The long edge is on the left when the vertex after the top one (in
    // the polygon's order) is the bottom one.
    int32_t next = ld(kTop) + 1;
    if (next > 2) next = 0;
    const bool long_left = next == ld(kBottom);
    const uint32_t left = long_left ? a : b, right = long_left ? b : a;
    st(kSpanCount, 0);
    int32_t row = (ld(vertex(kTop) + 4) + 0x8000) >> 16;
    int32_t y = int32_t(uint32_t(row) << 16) + 0x8000;
    for (const auto& [from, to] : {std::pair{kTop, kMid}, std::pair{kMid, kBottom}}) {
        if (!edge_setup(b, vertex(from), vertex(to), g)) continue;
        const int32_t end = ld(vertex(to) + 4);
        for (; y < end; y += 0x10000, ++row) edge_span(row, left, right, g);
    }
    return 1;
}

// FUN_00461690: the gradients of the triangle's attributes (the plane
// through its three vertices), __cdecl(poly, g). For each attribute: its
// step per pixel and per row (16.16). g's flags pick them: 2 the attribute
// at +8 (g+0x14/0x18), 4 the one at +0x14 (g+0x1c/0x20, else zero), 1 the
// two at +0xc/+0x10 (g+4/8, g+0xc/0x10, else zero).
void poly_gradients(uint32_t poly, uint32_t g) {
    auto v = [poly](int vertex, uint32_t off) { return ld(poly + 32 * uint32_t(vertex) + off); };
    const int32_t dx1 = (v(1, 0) - v(0, 0)) >> 8, dy1 = (v(1, 4) - v(0, 4)) >> 8;
    const int32_t dx2 = (v(2, 0) - v(0, 0)) >> 8, dy2 = (v(2, 4) - v(0, 4)) >> 8;
    auto gradient = [&](uint32_t off, uint32_t out) {
        const int32_t da1 = (v(1, off) - v(0, off)) >> 8, da2 = (v(2, off) - v(0, off)) >> 8;
        const int32_t det = mulshr(dx1, dy2, 16) - mulshr(dy1, dx2, 16);
        const int32_t sign = det >> 31;
        int32_t inv;
        if (((det ^ sign) - sign) < 3) inv = det < 0 ? 0x40000000 : int32_t(0xc0000000);
        else inv = int32_t(int64_t(0x100000000) / det);
        st(out, -mulshr(mulshr(dy1, da2, 16) - mulshr(da1, dy2, 16), inv, 16));
        st(out + 4, -mulshr(mulshr(da1, dx2, 16) - mulshr(dx1, da2, 16), inv, 16));
    };
    const uint8_t flags = ld<uint8_t>(g);
    if (flags & 2) gradient(8, g + 0x14);
    if (flags & 4) gradient(0x14, g + 0x1c);
    else st(g + 0x1c, 0), st(g + 0x20, 0);
    if (flags & 1) {
        gradient(0xc, g + 4);
        gradient(0x10, g + 0xc);
    } else {
        for (uint32_t i = 4; i < 0x14; i += 4) st(g + i, 0);
    }
}

// FUN_004683b0: the span filler for a polygon's flags, __cdecl(flags,
// &setup, &span). The flags' 0x73c bits are the mode; for a known mode
// the pair of the function table (0xa164f0: set-up, 0xa164f4: span) is
// loaded from the mode's entries; an unknown mode keeps the pair there.
// The mode is remembered in [0xa16538] (the same mode again: no lookup).
struct Filler {
    uint32_t mode, setup, span;
};
constexpr Filler kFillers[] = {
    {0x000, 0xa165a0, 0xa16558}, {0x004, 0xa16588, 0xa16518}, {0x008, 0xa16584, 0xa16514},
    {0x010, 0xa165a4, 0xa16554}, {0x014, 0xa16594, 0xa16510}, {0x018, 0xa16590, 0xa1650c},
    {0x030, 0xa1658c, 0xa16504}, {0x034, 0xa16560, 0xa16540}, {0x038, 0xa1655c, 0xa1653c},
    {0x100, 0xa1659c, 0xa1654c}, {0x104, 0xa16568, 0xa16548}, {0x108, 0xa16564, 0xa16544},
    {0x200, 0xa16598, 0xa16550}, {0x204, 0xa16578, 0xa16520}, {0x208, 0xa16574, 0xa1651c},
    {0x210, 0xa1657c, 0xa16528}, {0x214, 0xa1656c, 0xa16508}, {0x218, 0xa16570, 0xa16500},
    {0x410, 0xa16580, 0xa16524}, {0x414, 0xa16530, 0xa164f8}, {0x418, 0xa1652c, 0xa164fc},
    {0x430, 0xa16580, 0xa16524}, {0x434, 0xa16530, 0xa164f8}, {0x438, 0xa1652c, 0xa164fc},
};

// Returns the registers' values as the original leaves them: EAX the span
// filler, EDX/ECX the two pointers.
void pick_filler(Regs& r, uint32_t flags, uint32_t p_setup, uint32_t p_span) {
    const uint32_t mode = flags & 0x73c;
    if (mode != ld<uint32_t>(0xa16538)) {
        for (const Filler& f : kFillers)
            if (f.mode == mode) {
                st(0xa164f0, ld(f.setup));
                st(0xa164f4, ld(f.span));
                break;
            }
        st<uint32_t>(0xa16538, mode);
    }
    st(p_setup, ld(0xa164f0));
    st(p_span, ld(0xa164f4));
    r.eax = ld<uint32_t>(0xa164f4);
    r.edx = p_setup;
    r.ecx = p_span;
}

}  // namespace

DF_CDECL_VOID(0x461690, poly_gradients_native) { poly_gradients(a[0], a[1]); }
DF_NATIVE(0x4683b0, pick_filler_native) {
    pick_filler(r, stack_arg(r, 0), stack_arg(r, 1), stack_arg(r, 2));
    ret_near(r);
}
DF_CDECL(0x461b10, edge_setup_native) { return uint32_t(edge_setup(a[0], a[1], a[2], a[3])); }
DF_CDECL_VOID(0x461cd0, edge_span_native) { edge_span(a.i(0), a[1], a[2], a[3]); }
DF_CDECL(0x461e30, poly_edges_native) {
    Frame f(a);
    return uint32_t(poly_edges(a[0], a[1], f.scratch(0x90)));
}

// The parts are native for DF_VERIFY's sake (each is checked where an
// emulated caller calls it) but not installed in play (NativeDeferred):
// draw_poly calls them as C++, and for any other caller a crossing per
// call costs more than they do (edge_span alone: +3 s of 36 on the walk).
const NativeDeferred edge_setup_deferred(0x461b10), edge_span_deferred(0x461cd0), poly_edges_deferred(0x461e30),
    gradients_deferred(0x461690), pick_filler_deferred(0x4683b0);

// FUN_00461fd0: draw one triangle, __cdecl(flags, poly, material).
// flags: 0x10 and 8 choose gradient options; the filler (FUN_004683b0)
// is picked from flags. material: +0x10/+0x11 flag bytes, +0x14 colour,
// +0x18 texture number (16.16; textures 0x614 bytes each at 0xbfc100),
// +0x1e..+0x26 texture window (16-bit, high halves), +0x44.
DF_CDECL_VOID(0x461fd0, draw_poly) {
    const uint32_t flags = a[0], poly = a[1], mat = a[2];
    Frame f(a);
    f.alloc(0x10);                         // the original's pushes
    const uint32_t frame = f.alloc(0xb0);  // and locals: calls at its ESP
    const uint32_t g = frame, params = frame + 0x74, setup_fn = frame + 0xa8, span_fn = frame + 0xac;
    const uint32_t edges = f.scratch(0x90);
    uint32_t opts = 2;
    if (flags & 0x10) opts |= 1;
    if (flags & 8) opts |= 4;
    st(g, opts);
    poly_gradients(poly, g);
    if (!poly_edges(poly, g, edges)) return;
    const uint32_t tex = 0xbfc100 + 0x614 * uint32_t(ld(mat + 0x18) >> 16);
    const uint32_t view = ld<uint32_t>(kView);
    st(params + 0x00, ld(mat + 0x14));
    st(params + 0x04, ld(poly + 0x14));
    st(params + 0x08, ld(g + 0x1c));
    st(params + 0x0c, ld(mat + 0x22) >> 16);
    st(params + 0x10, ld(mat + 0x24) >> 16);
    st(params + 0x14, ld(mat + 0x1e) >> 16);
    st(params + 0x18, ld(mat + 0x20) >> 16);
    st(params + 0x24, ld(mat + 0x44));
    st(params + 0x28, ld(tex + 4));
    st(params + 0x2c, ld(tex));
    st(params + 0x30, ld(kSpanCount));
    st(params + 0x1c, ld(view + 0xc68));
    st(params + 0x20, ld(view + 0x68));
    if (ld<uint8_t>(mat + 0x11) & 0x80) st(params + 0x28, ld(tex + 0x10));
    if (ld<uint8_t>(mat + 0x10) & 4) st(params + 0x28, ld(tex + 8));
    {
        Regs sel = f.regs();
        pick_filler(sel, flags, setup_fn, span_fn);
    }
    // The fillers are assembly: the registers as the original has them.
    Regs at = f.regs();
    at.eax = params;
    at.edx = ld<uint32_t>(setup_fn);
    at.edi = ld<uint32_t>(span_fn);
    at.esi = kSpans;
    at.ebx = 0;
    Regs after = f.call_regs(at, at.edx, {params});
    at.ebp = ld<uint32_t>(kSpanCount);
    at.eax = after.eax;
    for (int32_t i = 0; i < ld(kSpanCount); ++i) {
        at.ecx = after.ecx;
        at.edx = after.edx;
        at.esi = kSpans + 40 * uint32_t(i);
        at.ebx = uint32_t(i + 1);
        after = f.call_regs(at, at.edi, {at.esi});
        at.eax = ld<uint32_t>(kSpanCount);
    }
    // Debug outline: the first and last pixel of each span white.
    if (ld<uint8_t>(0x8ee1e8) & 1) {
        for (int32_t i = 0; i < ld(kSpanCount); ++i) {
            const uint32_t s = kSpans + 40 * uint32_t(i);
            if (ld(s + 4) <= 0) continue;
            if (ld(ld<uint32_t>(kView) + 0x50) == 8) {
                st<uint8_t>(ld<uint32_t>(ld<uint32_t>(kView) + 0x68) + ld<uint32_t>(s), 0xff);
                st<uint8_t>(ld<uint32_t>(s) + ld<uint32_t>(ld<uint32_t>(kView) + 0x68) + ld<uint32_t>(s + 4) - 1, 0xff);
            } else {
                st<uint32_t>(ld<uint32_t>(ld<uint32_t>(kView) + 0x68) + 4 * ld<uint32_t>(s), 0xffffffff);
                st<uint32_t>(ld<uint32_t>(ld<uint32_t>(kView) + 0x68) + 4 * ld<uint32_t>(s) - 4 + 4 * ld<uint32_t>(s + 4),
                             0xffffffff);
            }
        }
    }
    st(0x8ee1ec, ld(0x8ee1ec) + 1);
    st(0x8ee1f0, ld(0x8ee1f0) + ld(kSpanCount));
}

namespace {

// FUN_00462280: __cdecl(poly). Sorts the vertex numbers by column and by
// row (only partly: the order of three compare-and-swaps), returns 0 when
// the triangle is outside the view, else sets the clip flags [0x8ee1f4]
// (1 left, 2 right, 4 top, 8 bottom: crosses that edge) and returns its
// size on screen, the larger of width and height in pixels (1 when both
// are 0).
int poly_extent(uint32_t poly) {
    auto col = [poly](uint32_t i) { return ld(poly + 32 * ld<uint32_t>(i) + 0x18); };
    auto row = [poly](uint32_t i) { return ld(poly + 32 * ld<uint32_t>(i) + 0x1c); };
    auto order = [poly](uint32_t a, uint32_t b, uint32_t c, uint32_t off) {
        st<uint32_t>(a, 0), st<uint32_t>(b, 1), st<uint32_t>(c, 2);
        if (ld(poly + off) > ld(poly + 32 + off)) st<uint32_t>(a, 1), st<uint32_t>(b, 0);
        for (uint32_t lo : {a, b}) {
            if (ld(poly + 32 * ld<uint32_t>(lo) + off) > ld(poly + 32 * ld<uint32_t>(c) + off)) {
                const uint32_t t = ld<uint32_t>(c);
                st(c, ld<uint32_t>(lo));
                st(lo, t);
            }
        }
    };
    constexpr uint32_t kLeft = 0x8ee208, kMidCol = 0x8ee20c, kRight = 0x8ee210;
    order(kLeft, kMidCol, kRight, 0);
    order(kTop, kMid, kBottom, 4);
    const uint32_t view = ld<uint32_t>(kView);
    if (col(kRight) < ld(view + 0x34) || ld(view + 0x3c) < col(kLeft) || ld(view + 0x38) > row(kBottom) ||
        ld(view + 0x40) < row(kTop))
        return 0;
    uint32_t clip = 0;
    if (col(kLeft) < ld(view + 0x34)) clip = 1;
    if (ld(view + 0x3c) < col(kRight)) clip |= 2;
    if (ld(view + 0x38) > row(kTop)) clip |= 4;
    if (ld(view + 0x40) < row(kBottom)) clip |= 8;
    st(0x8ee1f4, clip);
    const int32_t w = col(kRight) - col(kLeft) + 1, h = row(kBottom) - row(kTop) + 1;
    if (w == 0 && h == 0) return 1;
    return w > h ? w : h;
}

// FUN_00461490: __cdecl(column, row): 1 when the pixel is in the view.
int in_view(int32_t x, int32_t y) {
    const uint32_t view = ld<uint32_t>(kView);
    return x >= ld(view + 0x34) && x <= ld(view + 0x3c) && y >= ld(view + 0x38) && y <= ld(view + 0x40);
}

// One vertex as a pixel, behind the 16-bit depth buffer (+0xc68 + 4 * row:
// row addresses): the high half of the attribute at +8 is the depth. The
// colour: 8-bit, material +0x14; 32-bit, entry +0x14 of the texture's
// colour table (+8 of texture +0x18 >> 16).
void plot(uint32_t v, uint32_t mat) {
    const uint32_t view = ld<uint32_t>(kView);
    const int32_t x = ld(v + 0x18), y = ld(v + 0x1c);
    const uint32_t z = ld<uint32_t>(view + 0xc68 + 4 * uint32_t(y)) + 2 * uint32_t(x);
    const uint16_t depth = uint16_t(ld(v + 8) >> 16);
    if (depth >= ld<uint16_t>(z)) return;
    st<uint16_t>(z, depth);
    const uint32_t line = ld<uint32_t>(view + 0x68 + 4 * uint32_t(y));
    if (ld(view + 0x50) == 8) {
        st<uint8_t>(line + uint32_t(x), ld<uint8_t>(mat + 0x14));
    } else {
        const uint32_t colours = ld<uint32_t>(0xbfc108 + 0x614 * uint32_t(ld(mat + 0x18) >> 16));
        st<uint32_t>(line + 4 * uint32_t(x), ld<uint32_t>(colours + 4 * ld<uint32_t>(mat + 0x14)));
    }
}

// FUN_004613c0: __cdecl(flags, poly, material), a triangle one pixel in
// size: its first vertex, unless clipped. FUN_004614c0: two pixels: each
// vertex, those in the view when clipped. flags & 0x600: nothing.
void plot1(uint32_t flags, uint32_t poly, uint32_t mat) {
    if (ld<uint8_t>(0x8ee1f4) & 0xf) return;
    if (flags & 0x600) return;
    plot(poly, mat);
}

void plot3(uint32_t flags, uint32_t poly, uint32_t mat) {
    if (flags & 0x600) return;
    const bool clipped = ld<uint8_t>(0x8ee1f4) & 0xf;
    for (uint32_t v = poly; v != poly + 0x60; v += 32)
        if (!clipped || in_view(ld(v + 0x18), ld(v + 0x1c))) plot(v, mat);
}

}  // namespace

DF_CDECL(0x462280, poly_extent_native) { return uint32_t(poly_extent(a[0])); }
DF_CDECL(0x461490, in_view_native) { return uint32_t(in_view(a.i(0), a.i(1))); }
DF_CDECL_VOID(0x4613c0, plot1_native) { plot1(a[0], a[1], a[2]); }
DF_CDECL_VOID(0x4614c0, plot3_native) { plot3(a[0], a[1], a[2]); }
const NativeDeferred extent_deferred(0x462280), in_view_deferred(0x461490), plot1_deferred(0x4613c0),
    plot3_deferred(0x4614c0), draw_poly_deferred(0x461fd0);

// FUN_00462df0: one triangle of an object, __cdecl(flags, poly, material):
// 0 drawn, 1 outside the view. flags & 0x800: FUN_00462520 (MMX, still
// emulated) draws it. Otherwise the attributes at +0xc and +0x10 are
// shifted left by the texture's u and v bits (material +0x1e/+0x20, high
// halves), the screen position goes to +0x18/+0x1c as integers, and its
// size picks draw_poly (3 pixels and more), plot3 (2) or plot1 (1).
// [0x8ee1fc] = flags & 0x2000.
DF_CDECL(0x462df0, draw_triangle) {
    const uint32_t flags = a[0], poly = a[1], mat = a[2];
    Frame f(a);
    f.alloc(0x10);  // the original's pushes
    if (flags & 0x800) {
        f.call(0x462520, {flags, poly, mat});
        return 0;
    }
    for (uint32_t v = poly; v != poly + 0x60; v += 32) {
        st(v + 0xc, ld(v + 0xc) << ((ld(mat + 0x1e) >> 16) & 31));
        st(v + 0x10, ld(v + 0x10) << ((ld(mat + 0x20) >> 16) & 31));
        st(v + 0x18, ld(v) >> 16);
        st(v + 0x1c, ld(v + 4) >> 16);
    }
    const int n = poly_extent(poly);
    if (n <= 0) return 1;
    st<uint32_t>(0x8ee1fc, (flags & 0x2000) ? 1 : 0);
    if (n > 2) {
        const Regs at = f.enter({flags, poly, mat}, 0x462ea5);
        draw_poly(Args{at});
    } else if (n == 2) {
        plot3(flags, poly, mat);
    } else {
        plot1(flags, poly, mat);
    }
    return 0;
}

uint32_t object_triangle(const Regs& at) { return draw_triangle(Args{at}); }
void select_filler(Regs& r, uint32_t flags, uint32_t p_setup, uint32_t p_span) {
    pick_filler(r, flags, p_setup, p_span);
}

}  // namespace df::game
