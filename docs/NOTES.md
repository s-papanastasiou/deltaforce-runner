# Notes on Df.exe

## Install layout (GOG, via Heroic)

`~/Games/Heroic/Delta Force`: `Df.exe` (the game), `Df.pff` (174 MB) and
`Dfbase.pff` (93 MB) data archives (`PFF3`), `Dfmusic.sbf` (music),
`INTRO.KDV` (intro video), `df.cfg` (settings, plain text), `player*.ply`
(player profiles), `Cmprssh0.dll` (exports `init_compression`,
`compress_buffer`, `expand_buffer`), `netsock.dll` (all 22 exports forward to
`Netsocknl.dll`), `Novawrld.exe` (NovaWorld launcher), `Pack.exe` (console
tool, probably the PFF packer), `Update.exe`/`Revupdat.exe` (updaters).
GOG's play task runs `df.exe` with no arguments.

## Executable

- Win32 PE, GUI, i386, image base `0x400000`, entry `0x4a1258`, built
  1999-07-30. Linker 2.18 = Watcom; runtime string "WATCOM C/C++32 Run-Time
  system ... 1988-1995" (Watcom 10.x). No debug info, no packing.
- Sections: `AUTO` code `0x401000` (`0xc4600` bytes), `.idata` `0x4c6000`,
  `DGROUP` data `0x4c8000` (`0x3a800`), `.bss` `0x503000` (`0x849200`,
  8.3 MB), `.reloc` (23,658 relocations), `.rsrc`.
- **Every section header has VirtualSize 0** and `.bss` has a SizeOfRawData
  with no file data. Windows copes; Ghidra does not (imports, relocations and
  resources unreadable). `tools/pe_fix.py` writes `extracted/Df.exe` with
  sizes filled in; `tools/ghidra/import.sh` imports that copy.
- The code section starts with data (error strings at `0x401010`).

## Imports (253)

KERNEL32 103 (mostly the Watcom runtime: files, heap, TLS, console, critical
sections, `CreateThread`), USER32 46, WINMM 40 (`midiStream*`, `waveOut*`,
mixer, `joyGetPosEx`, `mciSendCommandA`, `timeSetEvent`), netsock 22,
WSOCK32 19 (by ordinal), GDI32 11 (palette, `StretchDIBits`), ADVAPI32 6
(registry), ole32 2 (`CoInitialize`, `CoCreateInstance`), DPLAYX 2 (by
ordinal), DDRAW 1 (`DirectDrawCreate`), DSOUND 1 (`DirectSoundCreate`).
No Direct3D: the voxel engine renders in software.
`DFImports.java` lists them with their callers.

## Calling convention

Most functions use the Watcom register convention (`__watcall`): args EAX, EDX, EBX, ECX, then stack;
result EAX; callee saves everything but EAX; callee pops stack args. Calls
into Windows are `__stdcall`. The Ghidra project uses
`tools/ghidra/x86watcom.cspec` (from the Fantasy General project). The
assembly modules (the terrain renderer, the module at `0x4686d0`) use
`__cdecl` and keep variables between their functions in the code section.

## Known addresses (first pass)

| Address | What |
|---|---|
| `0x4a1258` | entry (`_cstart_`) |
| `0x495de0` | calls `DirectDrawCreate` |
| `0x494620` | calls `DirectSoundCreate` |
| `0x49f4b0` | calls `midiStreamOpen` |
| `0x490750`, `0x494ab0` | call `timeSetEvent` |
| `0x4c39d0` | calls `CreateThread` |
| `0x499ce0` | joystick (`joyGetDevCapsA`) |
| `0x497d20` | mouse look (drain mouse messages, `SetCursorPos` to centre) |
| `0x494b30` -> `0x494b50` | music streaming timer (100 ms) |
| `0x497f60` | heap allocator (linked list; helpers `0x498960..0x498a00`) |
| `0x456f30` | CRC-32 (table `0x4f8720`) |
| `0x456ff4` | sets the renderer's wide flag `[0x456ff0]` (called from `0x485668`) |
| `0x48c270`, `0x48c440` | call the tiled / flat terrain renderers |
| `0x458f14`, `0x45882d`, `0x458bfe`, `0x45851c` | voxel terrain renderers (below) |
| `0x459392`, `0x4592e8` | renderer: coarse ray march, and its set-up |
| `0x48c210`, `0x48c1a0` | unpack a map tile (32-bit / 8-bit), switch on `[0xcb79ac]` |
| `0x459930`, `0x459635` | non-MMX renderers (used when `[0x4f8710] == 0`) |

## Variables

| Address | What |
|---|---|
| `0x67f4e4` | `renderer` from df.cfg (copied from `0x4ced24`): 1 = 32-bit, 0 = 8-bit |
| `0xbd4f94` | colour depth the renderers draw (8 or 32), set by `0x47a7a0` |
| `0x67f518` | wide (half horizontal resolution) terrain: command 0x24 toggles it (`0x478c36`), default from `0x4cf2dc` |
| `0x4f8710` | CPU has MMX |
| `0x456f63..0x456ff4` | renderer working variables (moved to `0xF00000` by the runner) |

## Voxel terrain renderer

Hand-written MMX assembly, `0x456ffe..0x459409`, `__cdecl` with one
argument (a parameter block). Four entry points: tiled map / flat map x
32-bit / 8-bit pixels; each has a "wide" path when `[0x456ff0] == 1` (one ray
fills two screen columns). The flat variant runs every frame next to the
tiled one (probably the distance). Before running, each writes ~25 values
from the parameter block into its own instructions (and `0x4592e8` patches
`0x459392`), so in an emulator it is retranslated on every call. The layout
of the parameter block and column records is in the header of
`runner/src/game/terrain.cpp`. The caller picks the variant from `[0x4f8710]`
(MMX) and `[0xbd4f94]` (8 or 32; any other depth draws no terrain).

## Ghidra coverage (after `tools/ghidra/import.sh`)

2,420 functions; 69.9% of `AUTO` inside functions, 79.8% disassembled.

## Manuals

The game's manual (25 pages, the printed field manual) and its addendum
(5 pages, later changes). NovaLogic's documents, so not in the public
repository. Useful for the port: keys (manual p. 10-13, addendum p. 9),
settings (p. 5-7: resolution "320x240 to 800x600", so 1024x768 was never
offered), game screen and GPS map legend (p. 14-15), multiplayer modes and
scoring (addendum p. 7-8).

## Bugs reported in the original game (to reproduce)

Source: the readme of dfhd (github.com/phpfivesix/dfhd, release
1.00.04.05, 2026-12-03), a closed rebuild of the game from a Ghidra
decompilation (MSVC + SDL3, Windows only; no source, no licence). Its
claims are unchecked here. **Use only the bug descriptions: no code,
data or disassembly from dfhd.exe**, so the port's code stays clean.
Each bug is in the original Df.exe (v1.00.03.03P), so the port has it
too until fixed in `runner/src/game_patches.cpp` (`fix_game_bugs`) or in
the native code. Status column: open / reproduced / fixed.

| # | Bug (as reported) | How to try it here | Status |
|---|---|---|---|
| 1 | Satchel charges and claymores do not work in single player ("broken in stock 3.03") | Mission with satchels/claymores in the loadout; key 6 places, 7 detonates (manual p. 9). Script with `DF_INPUT` (`key:6`, `key:7`), screenshot before/after; watch the ammo count and whether anything explodes. | open |
| 2 | Short taps of the jump key (Space) are dropped, roughly half | `DF_INPUT` with many `down:Space`/`up:Space` pairs 30-50 ms apart (shorter than a frame) vs 200 ms; count jumps (view height in screenshots, or the player's height in memory once known). Likely the key is polled per frame, so a press and release between two frames are missed: fix by latching the press. | open |
| 3 | Distant objects beyond 512 m render white or show through the terrain | Open ground with buildings/vehicles 500+ m away; scope or binoculars (S, B) to look; screenshots. A range/fog or depth table that ends at 512 m? | open |
| 4 | Multiplayer: players with a slow send rate drop shots | Needs two game instances on a LAN (two runners, or runner + Windows). Later. | open |
| 5 | Multiplayer: the host answers port 3568 always, not the port the client sent from (breaks joining from behind a router) | wsock32 trace of sendto/recvfrom in a LAN game. Later. | open |

Fixes already in `fix_game_bugs` for bugs found by us: game_res above 5
in df.cfg set no display mode (now 5); see `docs/STATUS.md`.
