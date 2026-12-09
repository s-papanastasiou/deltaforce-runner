// SPDX-License-Identifier: GPL-2.0-or-later
// Helpers for native code that follows the game's MMX assembly: operations
// on an MMX register's two 32-bit lanes, and guest memory accesses.
#pragma once
#include <cstdint>

#include "../guest_memory.h"

namespace df::game::mmx {

inline uint32_t lo(uint64_t v) { return uint32_t(v); }
inline uint32_t hi(uint64_t v) { return uint32_t(v >> 32); }
inline uint64_t mk(uint32_t l, uint32_t h) { return uint64_t(l) | uint64_t(h) << 32; }
inline uint64_t paddd(uint64_t a, uint64_t b) { return mk(lo(a) + lo(b), hi(a) + hi(b)); }
inline uint64_t psubd(uint64_t a, uint64_t b) { return mk(lo(a) - lo(b), hi(a) - hi(b)); }
inline uint64_t pslld(uint64_t a, uint8_t n) { return n > 31 ? 0 : mk(lo(a) << n, hi(a) << n); }
inline uint64_t psrld(uint64_t a, uint8_t n) { return n > 31 ? 0 : mk(lo(a) >> n, hi(a) >> n); }
inline uint64_t psrad(uint64_t a, uint8_t n) {
    const uint8_t c = n > 31 ? 31 : n;
    return mk(uint32_t(int32_t(lo(a)) >> c), uint32_t(int32_t(hi(a)) >> c));
}
inline uint64_t psrlq(uint64_t a, uint8_t n) { return n > 63 ? 0 : a >> n; }

inline uint32_t rd(uint32_t a) { return guest_read<uint32_t>(a); }
inline void wr(uint32_t a, uint32_t v) { guest_write<uint32_t>(a, v); }
inline void wr8(uint32_t a, uint32_t v) { guest_write<uint8_t>(a, uint8_t(v)); }
inline void wr16(uint32_t a, uint32_t v) { guest_write<uint16_t>(a, uint16_t(v)); }
inline void wr64(uint32_t a, uint64_t v) { guest_write<uint64_t>(a, v); }

inline uint64_t pand(uint64_t a, uint64_t b) { return a & b; }

// An MMX register kept as its two lanes, for hot loops: the same operations
// without packing and unpacking a 64-bit value at each one (about a quarter
// of the terrain renderer's time). Converts from and to the 64-bit form.
struct Lanes {
    uint32_t l = 0, h = 0;
    Lanes() = default;
    constexpr Lanes(uint64_t v) : l(uint32_t(v)), h(uint32_t(v >> 32)) {}  // NOLINT: implicit on purpose
    constexpr Lanes(uint32_t lo_, uint32_t hi_, int) : l(lo_), h(hi_) {}
    constexpr uint64_t q() const { return uint64_t(l) | uint64_t(h) << 32; }
};
inline uint32_t lo(Lanes v) { return v.l; }
inline uint32_t hi(Lanes v) { return v.h; }
inline Lanes paddd(Lanes a, Lanes b) { return {a.l + b.l, a.h + b.h, 0}; }
inline Lanes psubd(Lanes a, Lanes b) { return {a.l - b.l, a.h - b.h, 0}; }
inline Lanes pslld(Lanes a, uint8_t n) { return n > 31 ? Lanes{} : Lanes{a.l << n, a.h << n, 0}; }
inline Lanes psrld(Lanes a, uint8_t n) { return n > 31 ? Lanes{} : Lanes{a.l >> n, a.h >> n, 0}; }
inline Lanes psrad(Lanes a, uint8_t n) {
    const uint8_t c = n > 31 ? 31 : n;
    return {uint32_t(int32_t(a.l) >> c), uint32_t(int32_t(a.h) >> c), 0};
}
inline Lanes psrlq(Lanes a, uint8_t n) { return n > 63 ? Lanes{} : Lanes{a.q() >> n}; }
inline Lanes pand(Lanes a, Lanes b) { return {a.l & b.l, a.h & b.h, 0}; }
inline Lanes operator&(Lanes a, Lanes b) { return pand(a, b); }
inline void wr64(uint32_t a, Lanes v) { guest_write<uint64_t>(a, v.q()); }

}  // namespace df::game::mmx
