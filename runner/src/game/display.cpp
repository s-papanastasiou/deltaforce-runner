// SPDX-License-Identifier: GPL-2.0-or-later
// NovaLogic library: the display (DirectDraw surface).
//
// The game draws into its own buffer ([0x50130c]); once a frame it is
// copied into the DirectDraw surface. Display state: [0xd09314] bits per
// pixel, [0xd092c0]/[0xd092c4] the picture's width/height, [0xd092c8]/
// [0xd092cc] the screen's, [0xd0932c]/[0xd09330] the first/end row drawn,
// [0xd092fc] the surface's pitch (set by the lock), [0xd0931a] MMX in use.
#include <algorithm>
#include <cstring>

#include "native.h"

namespace df::game {

namespace {

// FUN_004968c0: copy the drawn rows into the surface, centred. Lock
// (FUN_00496640, emulated) gives the surface's address, unlock
// FUN_00496680. With MMX, rows in 16-byte steps (movq mm0/mm1); without,
// each 32-bit pixel shifted left 8 (another pixel layout). A 32-bit
// picture on a 24-bit surface goes to the original code (FUN_004967b0).
// Called through a pointer as void __cdecl(void).
DF_NATIVE_ABI(0x4968c0, present_frame, CdeclVoid) {
    const uint32_t bpp = ld<uint32_t>(0xd09314);
    if (bpp == 0x20 && ld(0x501314) == 0x18) {
        // The original from its third byte: push ebx; push esi done here.
        r.esp -= 4;
        guest_write<uint32_t>(r.esp, r.ebx);
        r.esp -= 4;
        guest_write<uint32_t>(r.esp, r.esi);
        r.eip = 0x4968c2;
        return;
    }
    const uint32_t row_bytes = (ld<uint32_t>(0xd092c0) * bpp) >> 3;
    uint32_t src = ld<uint32_t>(0x50130c) + ld<uint32_t>(0xd0932c) * row_bytes;
    // Calls go below the original's frame (4 pushes, 0x20 of locals).
    Regs at = r;
    at.esp -= 0x30;
    const uint32_t surface = call_function(at, 0x496640, {}, 0).eax;
    if (!surface) {
        ret_near(r);
        return;
    }
    const uint32_t w = ld<uint32_t>(0xd092c0), sw = ld<uint32_t>(0xd092c8);
    const uint32_t x_off = w == sw ? 0 : ((sw - w) >> 1) * (bpp >> 3);
    const uint32_t h = ld<uint32_t>(0xd092c4), sh = ld<uint32_t>(0xd092cc);
    const uint32_t top = ld<uint32_t>(0xd0932c), bottom = ld<uint32_t>(0xd09330);
    uint32_t y = top, end = bottom;
    if (h != sh) {
        y = ((sh - h) >> 1) + top;
        end = y + (bottom - top);
    }
    FpuState f = cpu_fpu_read();
    const bool mmx = ld<uint8_t>(0xd0931a) != 0;
    for (; y < end; ++y, src += row_bytes) {
        const uint32_t dst = y * ld<uint32_t>(0xd092fc) + surface + x_off;
        if (mmx) {
            // 16 bytes at a time, forward (the buffers may be the same).
            uint64_t q[2];
            for (uint32_t i = 0; i < (row_bytes >> 4); ++i) {
                std::memcpy(q, guest_ptr(src + 16 * i), 16);
                std::memcpy(guest_ptr(dst + 16 * i), q, 16);
            }
            f.mm[0] = q[0];
            f.mm[1] = q[1];
            f.fpsw &= ~0x3800;  // MMX instructions set the stack top to 0
        } else {
            for (uint32_t i = 0; i < (row_bytes >> 2); ++i) st<uint32_t>(dst + 4 * i, ld<uint32_t>(src + 4 * i) << 8);
        }
    }
    f.fptag = 0xFFFF;  // emms
    cpu_fpu_write(f);
    call_function(at, 0x496680, {}, 0);
    ret_near(r);
}

// FUN_004569e0: fill a buffer with a 32-bit value, __cdecl(dst, value,
// bytes) (the depth buffer and others, each frame). With MMX ([0x4f8710])
// and 64 bytes or more: (bytes >> 6) blocks of 64 bytes from all eight MMX
// registers (each value:value), the rest left as it was, then emms, every
// general register as on entry (pushad/popad). Otherwise bytes / 4 dwords,
// leaving EAX the value (or the byte count rounded down to 4 when there
// were none), ECX the end, EDX where it stopped.
DF_NATIVE(0x4569e0, fill32) {
    const uint32_t dst = stack_arg(r, 0), value = stack_arg(r, 1);
    const int32_t bytes = int32_t(stack_arg(r, 2));
    if (guest_read<uint32_t>(0x4f8710) != 0 && bytes >= 0x40) {
        const uint32_t blocks = uint32_t(bytes >> 6);
        uint32_t* p = guest_ptr<uint32_t>(dst);
        std::fill(p, p + 16 * size_t(blocks), value);
        FpuState f = cpu_fpu_read();
        for (int i = 0; i < 8; ++i) {
            f.mm[i] = uint64_t(value) << 32 | value;
            f.exp[i] = 0xffff;
        }
        f.fpsw &= ~0x3800;
        f.fptag = 0xffff;  // emms
        cpu_fpu_write(f);
    } else {
        const uint32_t n = uint32_t((bytes >> 2) << 2);
        const uint32_t end = dst + n;
        r.eax = n;
        r.edx = dst;
        r.ecx = end;
        if (dst < end) {
            uint32_t* p = guest_ptr<uint32_t>(dst);
            std::fill(p, p + n / 4, value);
            r.eax = value;
            r.edx = end;
        }
    }
    ret_near(r);
}

}  // namespace

}  // namespace df::game
