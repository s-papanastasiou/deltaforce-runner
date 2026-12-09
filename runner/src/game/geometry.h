// SPDX-License-Identifier: GPL-2.0-or-later
// Fixed-point matrices (geometry.cpp), for the other decompiled files.
#pragma once

#include <cstdint>

namespace df::game {

// FUN_0045cb40: out = a * b (3x4, 10.22), out may be a or b.
void mat_mul(uint32_t a, uint32_t b, uint32_t out);
// FUN_0045d1e0: m = an object's matrix from its position and angles (obj),
// with a 0x48-byte local at `local` (the original's, below its caller).
void object_matrix(uint32_t m, uint32_t obj, uint32_t local);

}  // namespace df::game
