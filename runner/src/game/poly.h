// SPDX-License-Identifier: GPL-2.0-or-later
// Calls between the decompiled renderer files.
#pragma once

#include "native.h"

namespace df::game {

// FUN_00462df0 (poly.cpp), entered with the stack as the original's call
// leaves it (Frame::enter).
uint32_t object_triangle(const Regs& at);

// FUN_0046b1d0 (objects.cpp), entered like object_triangle.
void model_draw(const Regs& at);

// FUN_004683b0 (poly.cpp): the set-up and span functions for the flags,
// stored at p_setup and p_span; `r` gets the registers it leaves.
void select_filler(Regs& r, uint32_t flags, uint32_t p_setup, uint32_t p_span);

}  // namespace df::game
