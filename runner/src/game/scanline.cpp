// SPDX-License-Identifier: GPL-2.0-or-later
// The sorted pass of the object renderer: triangles that draw_model
// (objects.cpp) queued instead of drawing are drawn after the others, by
// scanlines, front to back without overdraw.
//
//   FUN_0046be50 draw_queued   the frame's queued triangles: the plain list
//                              first, then the sorted pass, then the ones
//                              flagged 0x20
//   FUN_0046cac0 sorted_add    one triangle: a polygon record, its
//                              gradients, its edges into the row lists
//   FUN_0046c4c0 sorted_setup  1/z per vertex and the attributes' steps
//                              per pixel (x87)
//   FUN_0046c7e0 sorted_edge   one edge: start row, end row, x and the
//                              attributes at the first row, steps per row
//   FUN_0046cc30 sorted_scan   row by row: new edges into the active edge
//                              list, polygons in or out of the depth list
//                              at each edge, a span for the front one, then
//                              every edge one row on
//   FUN_0046d190 sorted_spans  each polygon's spans through its filler
//                              (spans.cpp), perspective correct every 32
//                              pixels
//
// Polygon records (0x54 bytes, from 0xbb11b0 to [0xbc5c64], at most up to
// 0xbc59d0, which is the background polygon): +0 flags (4 always, 2 and 8
// for the gradients wanted), +4 the triangle's flags, +8/+0xc next/previous
// in the depth list, +0x10 its spans, +0x14 material, +0x18 depth, +0x1c
// (16 bits) edges crossed, +0x1e (16 bits) where its current span starts,
// +0x20 x and +0x24.. the attributes at its left edge on this row, +0x34..
// +0x50 four attributes' steps per pixel (1/z, u/z, v/z, shade), each with
// its 16.16 value at x = 0 (+0x38, +0x40, +0x48, +0x50).
// Edges (0x40 bytes, from [0xbc5c60], at most up to 0xbb1170): +0 left
// edge, +4 polygon, +8/+0xc next/previous, +0x10 next ending on the same
// row, +0x18 x (16.16), +0x1c.. four attributes, +0x2c.. their steps per
// row. Row lists of new edges at 0xad3ef0 + 0x40 * row (sorted by x, ending
// at 0xb82330), of ending edges at 0xb81330 + 4 * row. The active edge list
// runs from 0xbb1170 (x -100) to 0xae3ef0 (x 2148).
// Spans (0x20 bytes from 0xae3f30, at most up to 0xb80330): +0 next of the
// polygon, +4 width, +8 first column, +0xc row, +0x10.. the four
// attributes at the first pixel.
#include <cmath>
#include <cstring>

#include "native.h"
#include "poly.h"

namespace df::game {

namespace {

// --- the x87 ------------------------------------------------------------------
//
// sorted_setup is compiled x87 code. The model keeps the physical
// registers, TOP and the tags as the original leaves them (DF_VERIFY
// compares the registers' contents, which the MMX code shares) and
// computes as the emulator does: with precision control at 53 bits each
// result is rounded to a double (all values here are doubles then), at 64
// bits it is the host's long double.
class X87 {
public:
    void load() {
        f_ = cpu_fpu_read();
        top_ = (f_.fpsw >> 11) & 7;
        const unsigned pc = (f_.fpcw >> 8) & 3, rc = (f_.fpcw >> 10) & 3;
        if (rc != 0 || pc < 2) cpu_fatal(Regs{}, "x87 control word %04x: not round to nearest at 53 or 64 bits", f_.fpcw);
        pc53_ = pc == 2;
    }
    void store() {
        f_.fpsw = uint16_t((f_.fpsw & ~0x3800) | (top_ << 11));
        cpu_fpu_write(f_);
    }

    void fild(int32_t v) { push(v); }
    void fld(long double v) { push(v); }
    void fld_st(int i) { push(get(i)); }
    void fxch(int i) {
        const int a = top_, b = (top_ + i) & 7;
        std::swap(f_.mm[a], f_.mm[b]);
        std::swap(f_.exp[a], f_.exp[b]);
    }
    void fchs() { set(0, -get(0)); }
    void fabs() { set(0, std::fabs(get(0))); }
    // st(d) = st(d) op st(s), and the reversed forms.
    void mul(int d, int s) { set(d, round(get(d) * get(s), double(get(d)) * double(get(s)))); }
    void sub(int d, int s) { set(d, round(get(d) - get(s), double(get(d)) - double(get(s)))); }
    void subr(int d, int s) { set(d, round(get(s) - get(d), double(get(s)) - double(get(d)))); }
    void divr(int d, int s) { set(d, round(get(s) / get(d), double(get(s)) / double(get(d)))); }
    void mul_m(double m) { set(0, round(get(0) * m, double(get(0)) * m)); }
    void sub_m(double m) { set(0, round(get(0) - m, double(get(0)) - m)); }
    void div_m(double m) { set(0, round(get(0) / m, double(get(0)) / m)); }
    void pop() {
        f_.fptag = uint16_t(f_.fptag | (3u << (2 * top_)));
        top_ = (top_ + 1) & 7;
    }
    void fstp_st(int i) {
        set(i, get(0));
        pop();
    }
    double fst_d() const { return double(get(0)); }
    double fstp_d() {
        const double v = double(get(0));
        pop();
        return v;
    }
    // fcomp m64, then the JC: below or unordered.
    bool fcomp_below(double m) {
        const bool below = !(get(0) >= m);
        pop();
        return below;
    }
    // FUN_0049bae6 (frndint with rounding towards zero), then fistp m32.
    int32_t trunc_fistp() {
        const long double v = std::trunc(get(0));
        set(0, v);  // frndint rounds the register itself
        pop();
        if (!(v >= -2147483648.0L && v <= 2147483647.0L)) return int32_t(0x80000000u);
        return int32_t(v);
    }

private:
    long double get(int i) const {
        const int p = (top_ + i) & 7;
        long double v = 0;
        std::memcpy(&v, &f_.mm[p], 8);
        std::memcpy(reinterpret_cast<char*>(&v) + 8, &f_.exp[p], 2);
        return v;
    }
    void set(int i, long double v) {
        const int p = (top_ + i) & 7;
        std::memcpy(&f_.mm[p], &v, 8);
        std::memcpy(&f_.exp[p], reinterpret_cast<const char*>(&v) + 8, 2);
    }
    void push(long double v) {
        top_ = (top_ - 1) & 7;
        f_.fptag = uint16_t(f_.fptag & ~(3u << (2 * top_)));
        set(0, v);
    }
    long double round(long double ext, double dbl) const { return pc53_ ? dbl : ext; }

    FpuState f_;
    int top_ = 0;
    bool pc53_ = true;
};

constexpr double kUnit = 1.0 / 65536;  // [0x4ccc90]
constexpr double kMinArea = 0.001;     // [0x4ccc98]

constexpr uint32_t kPolyNext = 0xbc5c64, kPolyFirst = 0xbb11b0, kPolyEnd = 0xbc59d0;  // kPolyEnd: the background
constexpr uint32_t kEdgeNext = 0xbc5c60, kEdgeEnd = 0xbb1170;
constexpr uint32_t kRowNew = 0xad3ef0, kRowEnding = 0xb81330, kNewEnd = 0xb82330;
constexpr uint32_t kActiveHead = 0xbb1170, kActiveTail = 0xae3ef0;
constexpr uint32_t kSpanFirst = 0xae3f30, kSpanLimit = 0xb80330;
constexpr uint32_t kTopRow = 0xbc5a30, kBottomRow = 0xbc5a38, kLeftCol = 0xbc5a2c;
constexpr uint32_t kView = 0xbc5c44;

int32_t abs32(int32_t v) {  // cdq; xor; sub (0x80000000 stays)
    const int32_t m = v >> 31;
    return (v ^ m) - m;
}

// 2^44 / v (div), or for v up to 0x2000 0x80000000 (sorted_spans).
uint32_t recip(int32_t v) { return v > 0x2000 ? uint32_t((uint64_t(1) << 44) / uint32_t(v)) : 0x80000000u; }

// FUN_0046c4c0: __cdecl(vertices, record), 0 when the triangle has no
// area. Each vertex's +8 (z) becomes 2^44 / z and +0xc, +0x10, +0x14 are
// multiplied by it (>> 22); then from the screen positions (16.16) the
// steps of the attributes per pixel in x and y, as the record's wants
// (flags 4: 1/z, 2: u/z and v/z, 8: shade; zero otherwise).
bool sorted_setup(X87& x, uint32_t verts, uint32_t rec) {
    for (uint32_t v = verts; v != verts + 0x60; v += 0x20) {
        const uint32_t z = ld<uint32_t>(v + 8);
        if (z <= 0x1000) cpu_fatal(Regs{}, "FUN_0046c4c0: divide error (z %08x)", z);  // div overflows
        const uint32_t q = uint32_t((uint64_t(1) << 44) / z);
        st(v + 8, q);
        st(v + 0xc, mulshr(int32_t(q), ld(v + 0xc), 22));
        st(v + 0x10, mulshr(int32_t(q), ld(v + 0x10), 22));
        st(v + 0x14, mulshr(int32_t(q), ld(v + 0x14), 22));
    }
    const uint32_t v = verts;
    double d20, d30, d38, d40, d48, d50, d58, d68;
    int32_t i70, i74;
    // Generated from the instructions' bytes (the listing prints D8 CC and
    // DC CC alike), 0x46c51a..
    x.fild(ld(v + 0x20));                        // FILD dword ptr [EDI + 0x20]
    x.mul_m(kUnit);                              // FMUL double ptr [0x004ccc90]
    x.fild(ld(v + 0x0));                         // FILD dword ptr [EDI]
    x.mul_m(kUnit);                              // FMUL double ptr [0x004ccc90]
    x.fxch(1);                                   // FXCH
    x.sub(0, 1);                                 // FSUB ST0,ST1
    d50 = x.fstp_d();                            // FSTP double ptr [ESP + 0x50]
    x.fild(ld(v + 0x24));                        // FILD dword ptr [EDI + 0x24]
    x.mul_m(kUnit);                              // FMUL double ptr [0x004ccc90]
    x.fild(ld(v + 0x4));                         // FILD dword ptr [EDI + 0x4]
    x.mul_m(kUnit);                              // FMUL double ptr [0x004ccc90]
    x.fxch(1);                                   // FXCH
    x.sub(0, 1);                                 // FSUB ST0,ST1
    d68 = x.fstp_d();                            // FSTP double ptr [ESP + 0x68]
    x.fild(ld(v + 0x40));                        // FILD dword ptr [EDI + 0x40]
    x.mul_m(kUnit);                              // FMUL double ptr [0x004ccc90]
    x.subr(2, 0); x.pop();                       // FSUBRP ST2,ST0
    x.fxch(1);                                   // FXCH
    d40 = x.fstp_d();                            // FSTP double ptr [ESP + 0x40]
    x.fild(ld(v + 0x44));                        // FILD dword ptr [EDI + 0x44]
    x.mul_m(kUnit);                              // FMUL double ptr [0x004ccc90]
    x.subr(1, 0); x.pop();                       // FSUBRP
    d58 = x.fstp_d();                            // FSTP double ptr [ESP + 0x58]
    x.fld(d50);                                  // FLD double ptr [ESP + 0x50]
    x.mul_m(d58);                                // FMUL double ptr [ESP + 0x58]
    d30 = x.fstp_d();                            // FSTP double ptr [ESP + 0x30]
    x.fld(d68);                                  // FLD double ptr [ESP + 0x68]
    x.mul_m(d40);                                // FMUL double ptr [ESP + 0x40]
    d38 = x.fstp_d();                            // FSTP double ptr [ESP + 0x38]
    x.fld(d30);                                  // FLD double ptr [ESP + 0x30]
    x.sub_m(d38);                                // FSUB double ptr [ESP + 0x38]
    d48 = x.fst_d();                             // FST double ptr [ESP + 0x48]
    x.fabs();                                    // FABS
    const bool below = x.fcomp_below(kMinArea);  // FCOMP double ptr [0x004ccc98]
    if (below) return false;

    if (ld<uint8_t>(rec) & 4) {  // 1/z: 0x46c73b..
        i74 = ld(v + 0x28) - ld(v + 0x8);
        i70 = ld(v + 0x48) - ld(v + 0x8);
        x.fild(i74);                                 // FILD dword ptr [ESP + 0x74]
        x.fild(i70);                                 // FILD dword ptr [ESP + 0x70]
        x.fld(d68);                                  // FLD double ptr [ESP + 0x68]
        x.mul(0, 1);                                 // FMUL ST1
        x.fld_st(2);                                 // FLD ST2
        x.mul_m(d58);                                // FMUL double ptr [ESP + 0x58]
        x.sub(1, 0); x.pop();                        // FSUBP
        x.fxch(2);                                   // FXCH ST2
        x.mul_m(d40);                                // FMUL double ptr [ESP + 0x40]
        x.fld(d50);                                  // FLD double ptr [ESP + 0x50]
        x.mul(2, 0); x.pop();                        // FMULP ST2
        x.subr(1, 0); x.pop();                       // FSUBRP
        x.fld(1.0L);                                 // FLD1
        x.div_m(d48);                                // FDIV double ptr [ESP + 0x48]
        x.fxch(2);                                   // FXCH ST2
        x.fchs();                                    // FCHS
        x.mul(0, 2);                                 // FMUL ST2
        st(rec + 0x34, x.trunc_fistp());             // FISTP dword ptr [EAX + 0x34]
        x.fchs();                                    // FCHS
        x.mul(1, 0); x.pop();                        // FMULP
        st(rec + 0x38, x.trunc_fistp());             // FISTP dword ptr [EAX + 0x38]
    }
    if (ld<uint8_t>(rec) & 8) {  // shade: 0x46c5c2.. (its terms as the original has them)
        i74 = ld(v + 0x34) - ld(v + 0x14);
        i70 = ld(v + 0x54) - ld(v + 0x14);
        x.fild(i74);                                 // FILD dword ptr [ESP + 0x74]
        x.fild(i70);                                 // FILD dword ptr [ESP + 0x70]
        x.fld(d68);                                  // FLD double ptr [ESP + 0x68]
        x.mul(0, 1);                                 // FMUL ST1
        x.fld(d58);                                  // FLD double ptr [ESP + 0x58]
        x.fld_st(3);                                 // FLD ST3
        x.mul(0, 1);                                 // FMUL ST1
        x.sub(2, 0); x.pop();                        // FSUBP ST2,ST0
        x.fxch(3);                                   // FXCH ST3
        x.fld(d40);                                  // FLD double ptr [ESP + 0x40]
        x.fxch(1);                                   // FXCH
        x.mul(0, 1);                                 // FMUL ST1
        x.fld(d50);                                  // FLD double ptr [ESP + 0x50]
        x.mul(4, 0);                                 // FMUL ST4
        x.fxch(4);                                   // FXCH ST4
        x.sub(1, 0); x.pop();                        // FSUBP
        x.fxch(3);                                   // FXCH ST3
        x.mul(4, 0); x.pop();                        // FMULP ST4
        x.mul_m(d68);                                // FMUL double ptr [ESP + 0x68]
        x.sub(3, 0); x.pop();                        // FSUBP ST3,ST0
        x.fld(1.0L);                                 // FLD1
        x.divr(3, 0); x.pop();                       // FDIVRP ST3,ST0
        x.fchs();                                    // FCHS
        x.mul(0, 2);                                 // FMUL ST2
        st(rec + 0x4c, x.trunc_fistp());             // FISTP dword ptr [EAX + 0x4c]
        x.fchs();                                    // FCHS
        x.mul(1, 0); x.pop();                        // FMULP
        st(rec + 0x50, x.trunc_fistp());             // FISTP dword ptr [EAX + 0x50]
    } else {
        st(rec + 0x4c, 0);
        st(rec + 0x50, 0);
    }
    if (!(ld<uint8_t>(rec) & 2)) {
        st(rec + 0x3c, 0);
        st(rec + 0x40, 0);
        st(rec + 0x44, 0);
        st(rec + 0x48, 0);
        return true;
    }
    // u/z and v/z: 0x46c640..
    i70 = ld(v + 0x2c) - ld(v + 0xc);
    i74 = ld(v + 0x4c) - ld(v + 0xc);
    x.fild(i70);                                 // FILD dword ptr [ESP + 0x70]
    x.fild(i74);                                 // FILD dword ptr [ESP + 0x74]
    x.fld(d68);                                  // FLD double ptr [ESP + 0x68]
    x.fld_st(0);                                 // FLD ST0
    x.mul(0, 2);                                 // FMUL ST2
    x.fld_st(3);                                 // FLD ST3
    x.mul_m(d58);                                // FMUL double ptr [ESP + 0x58]
    x.sub(1, 0); x.pop();                        // FSUBP
    x.fld_st(3);                                 // FLD ST3
    x.mul_m(d40);                                // FMUL double ptr [ESP + 0x40]
    x.fld(d50);                                  // FLD double ptr [ESP + 0x50]
    x.mul(0, 4);                                 // FMUL ST4
    x.sub(1, 0); x.pop();                        // FSUBP
    x.fld(d50);                                  // FLD double ptr [ESP + 0x50]
    x.mul_m(d58);                                // FMUL double ptr [ESP + 0x58]
    x.fld_st(3);                                 // FLD ST3
    x.mul_m(d40);                                // FMUL double ptr [ESP + 0x40]
    x.sub(1, 0); x.pop();                        // FSUBP
    d20 = x.fstp_d();                            // FSTP double ptr [ESP + 0x20]
    x.fld(1.0L);                                 // FLD1
    x.div_m(d20);                                // FDIV double ptr [ESP + 0x20]
    x.fld_st(2);                                 // FLD ST2
    x.fchs();                                    // FCHS
    x.mul(0, 1);                                 // FMUL ST1
    st(rec + 0x3c, x.trunc_fistp());             // FISTP dword ptr [EAX + 0x3c]
    x.fld_st(1);                                 // FLD ST1
    x.fchs();                                    // FCHS
    x.mul(0, 1);                                 // FMUL ST1
    st(rec + 0x40, x.trunc_fistp());             // FISTP dword ptr [EAX + 0x40]
    i74 = ld(v + 0x30) - ld(v + 0x10);
    x.fild(i74);                                 // FILD dword ptr [ESP + 0x74]
    i74 = ld(v + 0x50) - ld(v + 0x10);
    x.fstp_st(6);                                // FSTP ST6
    x.fild(i74);                                 // FILD dword ptr [ESP + 0x74]
    x.fstp_st(5);                                // FSTP ST5
    x.fxch(3);                                   // FXCH ST3
    x.mul(0, 4);                                 // FMUL ST4
    x.fld_st(5);                                 // FLD ST5
    x.mul_m(d58);                                // FMUL double ptr [ESP + 0x58]
    x.sub(1, 0); x.pop();                        // FSUBP
    x.fstp_st(2);                                // FSTP ST2
    x.fxch(4);                                   // FXCH ST4
    x.mul_m(d40);                                // FMUL double ptr [ESP + 0x40]
    x.fld(d50);                                  // FLD double ptr [ESP + 0x50]
    x.mul(4, 0); x.pop();                        // FMULP ST4
    x.subr(3, 0); x.pop();                       // FSUBRP ST3,ST0
    x.fxch(2);                                   // FXCH ST2
    x.fstp_st(3);                                // FSTP ST3
    x.fld(1.0L);                                 // FLD1
    x.div_m(d20);                                // FDIV double ptr [ESP + 0x20]
    x.fstp_st(1);                                // FSTP ST1
    x.fxch(1);                                   // FXCH
    x.fchs();                                    // FCHS
    x.mul(0, 1);                                 // FMUL ST1
    st(rec + 0x44, x.trunc_fistp());             // FISTP dword ptr [EAX + 0x44]
    x.fxch(1);                                   // FXCH
    x.fchs();                                    // FCHS
    x.mul(1, 0); x.pop();                        // FMULP
    st(rec + 0x48, x.trunc_fistp());             // FISTP dword ptr [EAX + 0x48]
    return true;
}

// FUN_0046c7e0: __cdecl(&first_row, &end_row, vertices, i, j, record):
// the edge from vertex i to j into the next free edge [0xbc5c60] (not yet
// taken): 1 with its rows (end_row not included, from the clip row on)
// when it covers any, else 0.
bool sorted_edge(uint32_t verts, uint32_t i, uint32_t j, uint32_t rec, int32_t& first, int32_t& end) {
    const uint32_t e = ld<uint32_t>(kEdgeNext);
    uint32_t lo, up;  // the lower vertex (larger y) and the upper one
    if (ld(verts + 32 * j + 4) > ld(verts + 32 * i + 4)) {
        st(e, 1);
        lo = j, up = i;
    } else {
        st(e, 0);
        lo = i, up = j;
    }
    st(e + 4, rec);
    const uint32_t a = verts + 32 * lo, b = verts + 32 * up;
    const int32_t row_end = (ld(a + 4) + 0x7fff) >> 16;
    int32_t row = (ld(b + 4) + 0x7fff) >> 16;
    if (row == row_end) return false;
    const int32_t dx = ld(a) - ld(b), dy = ld(a + 4) - ld(b + 4);
    int32_t slope;
    if ((abs32(dx) >> 15) < dy)
        slope = int32_t((int64_t(dx) << 16) / dy);
    else
        slope = int32_t((int64_t(dx >> 10) << 16) / dy) << 10;
    st(e + 0x2c, slope);
    const int32_t sub = (row << 16) + 0x7fff - ld(b + 4);
    if (sub > 0x100) {
        const int32_t d = mulshr(sub, slope, 16);
        st(e + 0x18, ld(b) + d);
        st(e + 0x1c, ld(b + 8) + mulshr(ld(rec + 0x34), d, 16) + mulshr(ld(rec + 0x38), sub, 16));
        st(e + 0x20, ld(b + 0xc) + mulshr(ld(rec + 0x3c), d, 16) + mulshr(ld(rec + 0x40), sub, 16));
        st(e + 0x24, ld(b + 0x10) + mulshr(ld(rec + 0x44), d, 16) + mulshr(ld(rec + 0x48), sub, 16));
        st(e + 0x28, ld(b + 0x14) + mulshr(ld(rec + 0x4c), d, 16) + mulshr(ld(rec + 0x50), sub, 16));
    } else {
        st(e + 0x18, ld(b));
        st(e + 0x1c, ld(b + 8));
        st(e + 0x20, ld(b + 0xc));
        st(e + 0x24, ld(b + 0x10));
        st(e + 0x28, ld(b + 0x14));
    }
    st(e + 0x30, mulshr(slope, ld(rec + 0x34), 16) + ld(rec + 0x38));
    st(e + 0x34, mulshr(slope, ld(rec + 0x3c), 16) + ld(rec + 0x40));
    st(e + 0x38, mulshr(slope, ld(rec + 0x44), 16) + ld(rec + 0x48));
    st(e + 0x3c, mulshr(slope, ld(rec + 0x4c), 16) + ld(rec + 0x50));
    for (; row < ld(kTopRow); ++row) {
        st(e + 0x18, ld(e + 0x18) + ld(e + 0x2c));
        st(e + 0x1c, ld(e + 0x1c) + ld(e + 0x30));
        st(e + 0x20, ld(e + 0x20) + ld(e + 0x34));
        st(e + 0x24, ld(e + 0x24) + ld(e + 0x38));
        st(e + 0x28, ld(e + 0x28) + ld(e + 0x3c));
    }
    if (row >= row_end) return false;
    first = row;
    end = row_end;
    return true;
}

// FUN_0046cac0: __cdecl(flags, vertices, material), nothing returned.
void sorted_add(X87& x, uint32_t flags, uint32_t verts, uint32_t mat) {
    const uint32_t rec = ld<uint32_t>(kPolyNext);
    if (rec == kPolyEnd) return;
    st(kPolyNext, rec + 0x54);
    const uint8_t b = ld<uint8_t>(rec) | 4;
    st<uint8_t>(rec, b);
    if (flags & 0x10) st<uint8_t>(rec, b | 2);
    if (flags & 8) st<uint8_t>(rec, ld<uint8_t>(rec) | 8);
    st(rec + 0x10, 0);
    st(rec + 0x14, mat);
    st(rec + 4, flags);
    st(rec + 0x18, ld(verts + 0x14));
    for (uint32_t v = verts; v != verts + 0x60; v += 0x20) {
        st(v + 0xc, ld(v + 0xc) << ((ld<uint32_t>(mat + 0x1e) >> 16) & 31));
        st(v + 0x10, ld(v + 0x10) << ((ld<uint32_t>(mat + 0x20) >> 16) & 31));
    }
    if (!sorted_setup(x, verts, rec)) return;
    for (uint32_t i = 0; i < 3; ++i) {
        const uint32_t j = i + 1 < 3 ? i + 1 : 0;
        int32_t first, end;
        if (!sorted_edge(verts, i, j, rec, first, end) || first > ld(kBottomRow)) continue;
        const uint32_t e = ld<uint32_t>(kEdgeNext);
        uint32_t p = kRowNew + 0x40 * uint32_t(first);
        while (ld(ld<uint32_t>(p + 8) + 0x18) < ld(e + 0x18)) p = ld<uint32_t>(p + 8);
        st(e + 8, ld(p + 8));
        st(p + 8, e);
        if (ld(kBottomRow) + 1 >= end) {
            const uint32_t slot = 0xb8132c + 4 * uint32_t(end);
            st(e + 0x10, ld(slot));
            st(slot, e);
        }
        if (e >= kEdgeEnd) continue;
        st(kEdgeNext, e + 0x40);
    }
}

// A span of polygon q on `row` from its start (+0x1e) to column x, at
// `span` (advanced when written). The two callers check the end of the
// span area differently (above / at).
void emit_span(uint32_t q, int32_t x, int32_t row, uint32_t& span, bool at_limit) {
    const int32_t col = ld(q + 0x1c) >> 16;
    const int32_t width = x - col;
    st(span + 4, width);
    if (width <= 0 || (at_limit ? span >= kSpanLimit : span > kSpanLimit)) return;
    const int32_t t = (col << 16) + 0x7fff - ld(q + 0x20);
    st(span, ld(q + 0x10));
    st(q + 0x10, span);
    st(span + 8, col);
    st(span + 0xc, row);
    st(span + 0x10, ld(q + 0x24) + mulshr(t, ld(q + 0x34), 16));
    st(span + 0x14, ld(q + 0x28) + mulshr(t, ld(q + 0x3c), 16));
    st(span + 0x18, ld(q + 0x2c) + mulshr(t, ld(q + 0x44), 16));
    st(span + 0x1c, ld(q + 0x30) + mulshr(t, ld(q + 0x4c), 16));
    span += 0x20;
}

// A polygon's depth (16.16) at the column of edge e.
int32_t depth_at(uint32_t q, uint32_t e) { return ld(q + 0x24) + mulshr(ld(e + 0x18) - ld(q + 0x20), ld(q + 0x34), 16); }

// FUN_0046cc30: __cdecl(), returns the end of the spans (a span with
// column -1 there ends them).
uint32_t sorted_scan() {
    uint32_t span = kSpanFirst;
    st(kActiveHead + 8, kActiveTail);
    st(kActiveHead + 0xc, 0);
    st(kActiveHead + 0x18, int32_t(0xff9c0000));
    st(kActiveHead, 1);
    st(kActiveHead + 4, kPolyEnd);
    st(kActiveTail + 8, 0);
    st(kActiveTail, 0);
    st(kActiveTail + 4, kPolyEnd);
    st(kActiveTail + 0xc, kActiveHead);
    st(kActiveTail + 0x18, 0x8640000);
    std::memset(guest_ptr(kPolyEnd), 0, 0x54);  // FUN_0049a620 (memset)
    st(kPolyEnd + 0xc, kPolyEnd);
    st(kPolyEnd + 8, kPolyEnd);
    for (int32_t row = ld(kTopRow); row <= ld(kBottomRow); ++row) {
        // The row's new edges (sorted) into the active list.
        uint32_t prev = kActiveHead;
        for (uint32_t e = ld<uint32_t>(kRowNew + 0x40 * uint32_t(row) + 8); e != kNewEnd;) {
            uint32_t at;
            for (;;) {
                at = ld<uint32_t>(prev + 8);
                if (ld(e + 0x18) <= ld(at + 0x18)) break;
                prev = at;
            }
            st(e + 0xc, prev);
            const uint32_t next_new = ld<uint32_t>(e + 8);
            st(e + 8, at);
            st(ld<uint32_t>(prev + 8) + 0xc, e);
            st(prev + 8, e);
            prev = e;
            if (ld(e)) {
                const uint32_t q = ld<uint32_t>(e + 4);
                for (uint32_t k = 0; k < 0x14; k += 4) st(q + 0x20 + k, ld(e + 0x18 + k));
            }
            e = next_new;
        }
        // Across the row: polygons in and out of the depth list.
        st<uint16_t>(kPolyEnd + 0x1c, 1);
        st<uint16_t>(kPolyEnd + 0x1e, 0xff9c);
        st(kPolyEnd + 0x24, int32_t(0xc0000001));
        st(kPolyEnd + 0x34, 0);
        for (uint32_t e = ld<uint32_t>(kActiveHead + 8); e; e = ld<uint32_t>(e + 8)) {
            const uint32_t p = ld<uint32_t>(e + 4);
            if (ld(e)) {
                const uint16_t n = uint16_t(ld<uint16_t>(p + 0x1c) + 1);
                st<uint16_t>(p + 0x1c, n);
                if (n != 1) continue;
                const uint32_t top = ld<uint32_t>(kPolyEnd + 8);
                const int32_t z = ld(p + 0x24);
                const int32_t zt = depth_at(top, e);
                const bool front = abs32(z - zt) >= (z >> 8) ? z >= zt : ld(p + 0x34) > ld(top + 0x34);
                if (front) {
                    const int32_t x = (ld(e + 0x18) + 0x7fff) >> 16;
                    emit_span(top, x, row, span, false);
                    st(p + 8, top);
                    st<uint16_t>(p + 0x1e, uint16_t(x));
                    st(top + 0xc, p);
                    st(kPolyEnd + 8, p);
                    st(p + 0xc, kPolyEnd);
                } else {
                    const int32_t thr = z >> 8;
                    uint32_t q = top;
                    for (;;) {
                        q = ld<uint32_t>(q + 8);
                        const int32_t zq = depth_at(q, e);
                        const bool behind = abs32(z - zq) >= thr ? z < zq : ld(p + 0x34) <= ld(q + 0x34);
                        if (!behind) break;
                    }
                    st(p + 8, q);
                    const uint32_t qp = ld<uint32_t>(q + 0xc);
                    st(p + 0xc, qp);
                    st(qp + 8, p);
                    st(q + 0xc, p);
                }
            } else {
                const uint16_t n = uint16_t(ld<uint16_t>(p + 0x1c) - 1);
                st<uint16_t>(p + 0x1c, n);
                if (n != 0) continue;
                if (p == ld<uint32_t>(kPolyEnd + 8)) {
                    const int32_t x = (ld(e + 0x18) + 0x7fff) >> 16;
                    emit_span(p, x, row, span, true);
                    st<uint16_t>(ld<uint32_t>(p + 8) + 0x1e, uint16_t(x));
                }
                st(ld<uint32_t>(p + 8) + 0xc, ld(p + 0xc));
                st(ld<uint32_t>(p + 0xc) + 8, ld(p + 8));
            }
        }
        // Edges ending on this row out of the active list.
        for (uint32_t e = ld<uint32_t>(kRowEnding + 4 * uint32_t(row)); e; e = ld<uint32_t>(e + 0x10)) {
            st(ld<uint32_t>(e + 0xc) + 8, ld(e + 8));
            st(ld<uint32_t>(e + 8) + 0xc, ld(e + 0xc));
        }
        // Every edge one row on, kept sorted by x.
        for (uint32_t e = ld<uint32_t>(kActiveHead + 8); e != kActiveTail;) {
            st(e + 0x18, ld(e + 0x18) + ld(e + 0x2c));
            const uint32_t next = ld<uint32_t>(e + 8);
            if (ld(e)) {
                for (uint32_t k = 0; k < 0x10; k += 4) st(e + 0x1c + k, ld(e + 0x1c + k) + ld(e + 0x30 + k));
                const uint32_t q = ld<uint32_t>(e + 4);
                for (uint32_t k = 0; k < 0x14; k += 4) st(q + 0x20 + k, ld(e + 0x18 + k));
            }
            for (;;) {
                const uint32_t p = ld<uint32_t>(e + 0xc);
                if (ld(e + 0x18) >= ld(p + 0x18)) break;
                const uint32_t n = ld<uint32_t>(e + 8);
                st(p + 8, n);
                st(n + 0xc, p);
                st(ld<uint32_t>(p + 0xc) + 8, e);
                st(e + 0xc, ld(p + 0xc));
                st(e + 8, p);
                st(p + 0xc, e);
            }
            e = next;
        }
    }
    st(span + 8, -1);
    return span;
}

// FUN_0046d190: __cdecl(), nothing returned. For each polygon with spans:
// its filler (FUN_004683b0), the filler's set-up with a parameter block
// like draw_poly's, then each span from the left clip column, 32 pixels
// at a time with u, v and the shade divided by 1/z at both ends, the rest
// with the steps from the reciprocal table at 0xbc5a40. Then emms.
// Counters: [0xbc5c50] polygons, [0xbc5c54] with spans, [0xbc5c58] spans,
// [0xbc5c5c] pixels.
void sorted_spans(const Args& a) {
    Frame f(a);
    f.alloc(0x10);                         // the original's pushes
    const uint32_t L = f.alloc(0xb8);      // and locals: calls at its ESP
    const uint32_t params = L, sb = L + 0x34, p_setup = L + 0x5c, p_span = L + 0x60, span_fn = L + 0x88;
    for (uint32_t p = kPolyFirst; p != ld<uint32_t>(kPolyNext); p += 0x54) {
        st(0xbc5c50, ld(0xbc5c50) + 1);
        if (ld(p + 0x10) == 0) continue;
        {
            Regs sel = f.regs();
            select_filler(sel, ld<uint32_t>(p + 4), p_setup, p_span);
        }
        st(span_fn, ld(p_span));
        const uint32_t mat = ld<uint32_t>(p + 0x14);
        const uint32_t tex = 0xbfc100 + 0x614 * uint32_t(ld(mat + 0x18) >> 16);
        const uint32_t view = ld<uint32_t>(kView);
        st(params + 0x00, ld(mat + 0x14));
        st(params + 0x04, ld(p + 0x18));
        st(params + 0x0c, ld(mat + 0x22) >> 16);
        st(params + 0x10, ld(mat + 0x24) >> 16);
        st(params + 0x14, ld(mat + 0x1e) >> 16);
        st(params + 0x18, ld(mat + 0x20) >> 16);
        st(params + 0x24, ld(mat + 0x44));
        st(params + 0x28, ld(tex + 4));
        st(params + 0x2c, ld(tex));
        st(params + 0x1c, ld(view + 0xc68));
        st(params + 0x20, ld(view + 0x68));
        {
            Regs at = f.regs();
            at.eax = params;
            at.ebx = view;
            at.esi = ld<uint32_t>(p_setup);
            f.call_regs(at, at.esi, {params});
        }
        const int32_t g0 = ld(p + 0x34), g1 = ld(p + 0x3c), g2 = ld(p + 0x44), g3 = ld(p + 0x4c);
        for (uint32_t s = ld<uint32_t>(p + 0x10); s; s = ld<uint32_t>(s)) {
            int32_t w = ld(s + 0x10), u = ld(s + 0x14), v = ld(s + 0x18), c = ld(s + 0x1c);
            for (int32_t x = ld(s + 8); x < ld(kLeftCol); ++x) {
                w += g0, u += g1, v += g2, c += g3;
                st(s + 4, ld(s + 4) - 1);
            }
            if (ld(s + 4) <= 0) continue;
            int32_t r = int32_t(recip(w));
            int32_t ru = mulshr(u, r, 22), rv = mulshr(v, r, 22), rc = mulshr(c, r, 22);
            const uint32_t vw = ld<uint32_t>(kView);
            uint32_t start = ld<uint32_t>(vw + 4 * ld<uint32_t>(s + 0xc) + 0x68) - ld<uint32_t>(vw + 0x68);
            if (ld(vw + 0x50) == 0x20) start >>= 2;
            st(sb, start + ld<uint32_t>(s + 8));
            for (int32_t done = 0;; done += 0x20) {
                const int32_t n = ld(s + 4);
                if (done + 0x20 < n) {
                    st(sb + 4, 0x20);
                    w += int32_t(uint32_t(g0) << 5), u += int32_t(uint32_t(g1) << 5);
                    v += int32_t(uint32_t(g2) << 5), c += int32_t(uint32_t(g3) << 5);
                    const int32_t r2 = int32_t(recip(w));
                    const int32_t ru2 = mulshr(u, r2, 22), rv2 = mulshr(v, r2, 22), rc2 = mulshr(c, r2, 22);
                    st(sb + 0x10, r);
                    st(sb + 0x08, ru);
                    st(sb + 0x0c, rv);
                    st(sb + 0x14, rc);
                    st(sb + 0x20, (r2 - r) >> 5);
                    st(sb + 0x18, (ru2 - ru) >> 5);
                    st(sb + 0x1c, (rv2 - rv) >> 5);
                    st(sb + 0x24, (rc2 - rc) >> 5);
                    f.call(ld<uint32_t>(span_fn), {sb});
                    r = r2, ru = ru2, rv = rv2, rc = rc2;
                    st(sb, ld(sb) + 0x20);
                    continue;
                }
                const int32_t rest = n - done;
                st(sb + 4, rest);
                st(sb + 0x10, r);
                st(sb + 0x08, ru);
                st(sb + 0x0c, rv);
                st(sb + 0x14, rc);
                if (rest > 1) {
                    w += g0 * rest, u += g1 * rest, v += g2 * rest, c += g3 * rest;
                    const int32_t r2 = int32_t(recip(w));
                    const int32_t ru2 = mulshr(u, r2, 22), rv2 = mulshr(v, r2, 22), rc2 = mulshr(c, r2, 22);
                    const int32_t k = ld(0xbc5a40 + 4 * uint32_t(rest));
                    st(sb + 0x20, mulshr(r2 - r, k, 16));
                    st(sb + 0x18, mulshr(ru2 - ru, k, 16));
                    st(sb + 0x1c, mulshr(rv2 - rv, k, 16));
                    st(sb + 0x24, mulshr(rc2 - rc, k, 16));
                }
                f.call(ld<uint32_t>(span_fn), {sb});
                st(0xbc5c58, ld(0xbc5c58) + 1);
                st(0xbc5c5c, ld(0xbc5c5c) + ld(s + 4));
                break;
            }
        }
        st(0xbc5c54, ld(0xbc5c54) + 1);
    }
    FpuState fs = cpu_fpu_read();  // emms
    fs.fptag = 0xffff;
    cpu_fpu_write(fs);
}

}  // namespace

// The parts, checked by DF_VERIFY where the emulated draw_queued calls
// them, not installed in play: draw_queued calls them as C++.
DF_CDECL(0x46c4c0, sorted_setup_native) {
    X87 x;
    x.load();
    const bool ok = sorted_setup(x, a[0], a[1]);
    x.store();
    return ok ? 1 : 0;
}
DF_CDECL(0x46c7e0, sorted_edge_native) {
    // Its exchange of i and j goes through i's argument slot: j is left there.
    const uint32_t out_first = a[0], out_end = a[1], verts = a[2], i = a[3], j = a[4], rec = a[5];
    if (!(ld(verts + 32 * j + 4) > ld(verts + 32 * i + 4))) st(a.r.esp + 16, j);
    int32_t first, end;
    if (!sorted_edge(verts, i, j, rec, first, end)) return 0;
    st(out_first, first);
    st(out_end, end);
    return 1;
}
DF_CDECL_VOID(0x46cac0, sorted_add_native) {
    X87 x;
    x.load();
    sorted_add(x, a[0], a[1], a[2]);
    x.store();
}
DF_CDECL(0x46cc30, sorted_scan_native) { return sorted_scan(); }
DF_CDECL_VOID(0x46d190, sorted_spans_native) { sorted_spans(a); }
const NativeDeferred sorted_setup_deferred(0x46c4c0), sorted_edge_deferred(0x46c7e0), sorted_add_deferred(0x46cac0),
    sorted_scan_deferred(0x46cc30), sorted_spans_deferred(0x46d190);

// FUN_0046be50: __cdecl(), nothing returned. The frame's queued
// triangles: [0xad3d20] at 0xa165b0 drawn as they come, then of the
// [0xad3d24] at 0xa1a430 those without flag 0x20 by the sorted pass, then
// those with it. Each queued triangle: +0 flags, +4 three vertices, +0x64
// material.
DF_CDECL_VOID(0x46be50, draw_queued) {
    Frame f(a);
    f.alloc(0x10);  // the original's pushes
    for (int32_t i = 0; i < ld(0xad3d20); ++i) {
        const uint32_t q = ld<uint32_t>(0xa165b0 + 4 * uint32_t(i));
        object_triangle(f.enter({ld<uint32_t>(q), q + 4, ld<uint32_t>(q + 0x64)}, 0x46be7c));
    }
    {
        X87 x;
        x.load();
        for (int32_t i = 0; i < ld(0xad3d24); ++i) {
            const uint32_t q = ld<uint32_t>(0xa1a430 + 4 * uint32_t(i));
            if (!(ld<uint8_t>(q) & 0x20)) sorted_add(x, ld<uint32_t>(q), q + 4, ld<uint32_t>(q + 0x64));
        }
        x.store();
    }
    sorted_scan();
    sorted_spans(Args{f.enter({}, 0x46becc)});
    for (int32_t i = 0; i < ld(0xad3d24); ++i) {
        const uint32_t q = ld<uint32_t>(0xa1a430 + 4 * uint32_t(i));
        if (ld<uint8_t>(q) & 0x20) object_triangle(f.enter({ld<uint32_t>(q), q + 4, ld<uint32_t>(q + 0x64)}, 0x46bf07));
    }
}

}  // namespace df::game
