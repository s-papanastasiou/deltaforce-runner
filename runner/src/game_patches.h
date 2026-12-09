// SPDX-License-Identifier: GPL-2.0-or-later
// Changes to the loaded Df.exe that make it run better in the emulator,
// without changing what it does.
#pragma once
#include "pe_image.h"

namespace df {

// Move the game's busiest variables out of its code section.
//
// Some of Df.exe's hand-written assembly keeps variables between its
// functions. The emulator translates code page by page and checks every
// write to a page holding translated code, which is slow; these variables
// are written millions of times a second in a mission. Each block is copied
// to mem::kMovedData and every relocated reference into it is pointed at
// the copy. Blocks come from Ghidra (tools/ghidra/scripts/DFDataGap.java):
// a range with data references only, no code. DF_NO_MOVE=1 turns this off.
void move_code_data(const PeImage& img);

// Where a variable of Df.exe is now: its address in a moved block's copy,
// or `addr` itself. For native replacements of game functions.
uint32_t moved_addr(uint32_t addr);

// Fixes to bugs of the original game (these do change what it does).
//
// game_res above 5 (only from a hand-edited df.cfg, max_res >= 6; the
// options menu stays within max_res): the mission's mode setter (0x403480)
// returned without setting a mode, so the 8-bit renderer drew into the
// menus' 640x480x32 surface (picture a quarter wide). It now takes 5
// (1024x768), the largest mode the game knows.
//
// Also one changed default: without a df.cfg (a new install) the game
// starts at game_res 4, 800x600 (the largest its menu offers, max_res 4),
// instead of 3, 640x480. And the options menu offers every mode up to 5,
// 1024x768 (it stopped at max_res, 3 or 4 by the CPU); the menu already had
// its label.
// It also hides the main menu's "Update to latest version" button (it runs
// update.exe, which the GOG version does not have, for a server long gone):
// hide_update_button.
void fix_game_bugs(const PeImage& img);

// The main menu without its online update button: Dfbase.pff's menu script
// read with that button's line commented out and Exit moved up into its
// place (win32::add_read_edit; another Dfbase.pff is left as it is).
void hide_update_button();

}  // namespace df
