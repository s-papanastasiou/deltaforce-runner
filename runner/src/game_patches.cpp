// SPDX-License-Identifier: GPL-2.0-or-later
#include "game_patches.h"

#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "guest_memory.h"
#include "log.h"
#include "win32/files.h"

namespace df {

namespace {

struct DataBlock {
    uint32_t lo, hi;  // [lo, hi) in Df.exe 1.00.03.03P
    const char* what;
};

// Measured in the first mission (writes per second into the code section).
// Checked: no code runs inside these ranges (block hook, menus and mission).
constexpr DataBlock kBlocks[] = {
    {0x456f63, 0x456ff4, "variables after FUN_00456f30 (~1M writes/s at 0x456fe4)"},
    {0x468a2b, 0x468a6c, "variables of the assembly module at 0x4686d0"},
    {0x46923c, 0x469258, "variables of the assembly module at 0x4686d0 (second block)"},
    {0x4a125d, 0x4a2aec, "sound library state after _cstart_ (~340k writes/s at 0x4a16de..0x4a19ea)"},
    {0x4a35b0, 0x4a35bc, "variables before FUN_004a35bc (sound mixer)"},
};

struct Moved {
    uint32_t lo, hi, to;
};
std::vector<Moved> g_moved;

}  // namespace

uint32_t moved_addr(uint32_t addr) {
    for (const Moved& m : g_moved)
        if (addr >= m.lo && addr < m.hi) return addr - m.lo + m.to;
    return addr;
}

void move_code_data(const PeImage& img) {
    if (std::getenv("DF_NO_MOVE")) return;
    // Only for the executable the table was made from.
    if (img.entry != 0x4a1258 || img.image_size != 0x95a000) {
        DF_LOG("unknown Df.exe build: code-section variables stay where they are");
        return;
    }
    uint32_t next = mem::kMovedData;
    for (const DataBlock& b : kBlocks) {
        // Keep the alignment within 16 bytes, so aligned accesses stay aligned.
        next = (next + 15) & ~15u;
        const uint32_t to = next + (b.lo & 15);
        std::memcpy(guest_ptr(to), guest_ptr(b.lo), b.hi - b.lo);
        int n = 0;
        for (uint32_t site : img.relocations) {
            const uint32_t v = guest_read<uint32_t>(site);
            if (v >= b.lo && v < b.hi) {
                guest_write<uint32_t>(site, v - b.lo + to);
                ++n;
            }
        }
        g_moved.push_back({b.lo, b.hi, to});
        DF_LOG("moved %08x..%08x to %08x (%d references): %s", b.lo, b.hi, to, n, b.what);
        next = to + (b.hi - b.lo);
    }
}

void fix_game_bugs(const PeImage& img) {
    if (img.entry != 0x4a1258 || img.image_size != 0x95a000) return;
    // 0x403497: test eax,eax / jl out / cmp eax,5 / jg out
    //        -> test eax,eax / jl out / cmp eax,5 / jle +3 / push 5 / pop eax / nop
    static const uint8_t kOld[] = {0x85, 0xc0, 0x0f, 0x8c, 0x2a, 0x01, 0x00, 0x00, 0x83,
                                   0xf8, 0x05, 0x0f, 0x8f, 0x21, 0x01, 0x00, 0x00};
    static const uint8_t kNew[] = {0x85, 0xc0, 0x0f, 0x8c, 0x2a, 0x01, 0x00, 0x00, 0x83,
                                   0xf8, 0x05, 0x7e, 0x03, 0x6a, 0x05, 0x58, 0x90};
    static_assert(sizeof kOld == sizeof kNew);
    uint8_t* p = guest_ptr(0x403497);
    if (std::memcmp(p, kOld, sizeof kOld) == 0) {
        std::memcpy(p, kNew, sizeof kNew);
        DF_LOG("fixed: game_res above 5 in df.cfg now means 5 (was: no display mode set)");
    }
    // 0x407144 (the defaults, before df.cfg is read): mov eax,3 -> mov eax,4
    // (game_res: 640x480 -> 800x600).
    uint8_t* d = guest_ptr(0x407144);
    static const uint8_t kRes3[] = {0xb8, 0x03, 0x00, 0x00, 0x00};
    if (std::memcmp(d, kRes3, sizeof kRes3) == 0 && guest_read<uint8_t>(0x407178) == 0xa3) {
        d[1] = 0x04;
        DF_LOG("changed: default game_res (used without a df.cfg) is 4, 800x600 (was 3, 640x480)");
    }
    // The options menu's resolution choice (0x4126ea) wraps at max_res
    // ([0x4ced34]); it now wraps at 5, so 1024x768 (OM1024BY768, already in
    // the menu's labels and Dfbase.pff) can be chosen:
    //   0x412701 cmp eax,[0x4ced34] -> cmp eax,5 / nop x3
    //   0x412720 mov eax,[0x4ced34] -> mov eax,5
    static const uint8_t kCmp[] = {0x3b, 0x05, 0x34, 0xed, 0x4c, 0x00}, kCmp5[] = {0x83, 0xf8, 0x05, 0x90, 0x90, 0x90};
    static const uint8_t kMov[] = {0xa1, 0x34, 0xed, 0x4c, 0x00}, kMov5[] = {0xb8, 0x05, 0x00, 0x00, 0x00};
    uint8_t *c = guest_ptr(0x412701), *m = guest_ptr(0x412720);
    if (std::memcmp(c, kCmp, sizeof kCmp) == 0 && std::memcmp(m, kMov, sizeof kMov) == 0) {
        std::memcpy(c, kCmp5, sizeof kCmp5);
        std::memcpy(m, kMov5, sizeof kMov5);
        DF_LOG("changed: the options menu offers 1024x768 (game_res 5) whatever max_res says");
    }
    // The same for V in a mission (cycle video resolution, 0x4789f9): it
    // wraps after the mission's copy of max_res ([0x67f4f4]), now after 5:
    //   0x4789fe mov ebp,[0x67f4f4] -> mov ebp,5 / nop
    static const uint8_t kMovEbp[] = {0x8b, 0x2d, 0xf4, 0xf4, 0x67, 0x00},
                         kMovEbp5[] = {0xbd, 0x05, 0x00, 0x00, 0x00, 0x90};
    uint8_t* v = guest_ptr(0x4789fe);
    if (std::memcmp(v, kMovEbp, sizeof kMovEbp) == 0) {
        std::memcpy(v, kMovEbp5, sizeof kMovEbp5);
        DF_LOG("changed: V in a mission cycles up to 1024x768 too");
    }
    hide_update_button();
}

void hide_update_button() {
    // The main menu's script in Dfbase.pff (GOG version): the button line
    // of "Update to latest version" becomes a comment, and Exit moves up
    // into its place (y 284 -> 254).
    const char* pff = "C:\\DF\\Dfbase.pff";
    win32::add_read_edit(pff, 3022384, "BUTTON=but_mainup,", ";UTTON=but_mainup,",
                         "main menu without the online update button");
    const std::string exit = "BUTTON=but_mainex,1,1248,mmExitProgram,mnu_main_exit,NULL,NULL,172,";
    win32::add_read_edit(pff, 3022504, exit + "284,", exit + "254,", "main menu: Exit moved up into its place");
}

}  // namespace df
