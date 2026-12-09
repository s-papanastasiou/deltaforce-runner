# Native code for speed

Game functions that cost the most under the emulator are rewritten in C++
(`runner/src/game/`) and checked against the original with `DF_VERIFY`.
This file holds what the executable contains, the conventions the native
code follows, and what was learnt converting the hot paths.

## What the executable holds

Measured 2026-12-08 from the Ghidra project (scripts in
`~/ghidra_scripts`: function sizes, strings and imports per function,
coverage of the code section).

The code section (`AUTO`, 0x401000-0x4c5600) is 807 KB: 564 KB inside the
2,420 functions Ghidra knows, 80 KB of instructions outside any function,
7 KB of data, 157 KB undefined (130 KB of it zero bytes: buffers the game
keeps in the code section, e.g. 64 KB at 0x4a4ba4, 43 KB at 0x42f1c7).

| Part | Where | Functions | Instructions | What it is |
|---|---|---|---|---|
| Game, compiled C | 0x401000-0x48fd00, 16-aligned | 1,492 | 137,700 | Delta Force itself |
| Game, assembly | 0x401000-0x48fd00, unaligned, and outside functions | 19 + ~235 pieces | ~3,300 + ~25,000 | renderers (sky, spans, terrain..), and functions Ghidra did not find |
| NovaLogic library | 0x48fd00-0x4a1258, aligned | 309 | 12,400 | window/timers, crash dump, KDV video (ANIMMGR), CD audio, DirectSound/waveOut, DirectDraw and palette, MemMgr, file_*, PFF archives, config parser, SNDTRIG sound triggers, MIDI, mixer, joystick |
| Network layer | 0x4b72b0-0x4b9c00 | 76 | 3,100 | around netsock.dll (sessions, players, messages) |
| Watcom C library | 0x4a1258-, 0x4b9c00-0x4c54ea, and ~65 unaligned in the library area | ~600 | ~20,000 | startup, stdio, strings, maths, threads, console |

Game functions by size (instructions):

| Size | Functions | Instructions |
|---|---|---|
| 1-20 | 312 | 2,800 |
| 21-100 | 783 | 40,600 |
| 101-300 | 308 | 50,400 |
| 301-1000 | 84 | 37,200 |
| over 1000 | 5 | 6,700 (largest 0x46d9f0, 1,892) |

Only 40 game functions use the x87 FPU (9,600 instructions) and 18 use MMX
(the renderers): the game works in fixed point (10.22 and 16.16), so
results are easy to make exact. 373 game functions call nothing.

## Calling conventions found

- Most compiled game functions seen so far are `__cdecl`: stack arguments,
  the caller pops them, EBX/ESI/EDI/EBP kept, EAX/ECX/EDX scratch.
- Some are `__watcall` (arguments in EAX, EDX, EBX, ECX; everything but
  EAX kept).
- The assembly modules are their own (`__cdecl`, but callers may use
  any register they leave).

`DF_VERIFY` compares every register for natives written as exact
replacements (`DF_NATIVE`, the assembly) and leaves out the scratch
registers for native `__cdecl` functions (`DF_CDECL`,
`DF_CDECL_VOID`): reproducing leftover ECX/EDX values would make the
C unreadable for nothing.

## Pilot (2026-12-08)

Four functions from the profile of the walk, ordinary compiled code:

| Function | Size | What | Result |
|---|---|---|---|
| 0x45cb40 `matrix_mul` | 217 | 3x4 fixed-point matrix product | identical first try |
| 0x44acf0 `sphere_in_view` | 162 | sphere against the view's five planes, projection | identical first try |
| 0x461cd0 `edge_span` | 111 | polygon edges to one span | identical first try (5,200 calls) |
| 0x428c00 `hud_weapon_picture` | 119 | HUD weapon picture, calls emulated 0x471af0 | identical first try (both renderers) |

About 10 minutes of work per function once the helpers existed
(`native.h`: `DF_CDECL`, `Args`, `ld`/`st`, `mulshr`, `call_cdecl`).
Lessons:

- **Ghidra's C must be read against the disassembly.** It missed the
  arguments (`in_stack_...`) everywhere, and for 0x428c00 dropped the
  computation of the picture's offset and the arguments of the call. The
  disassembly decides; Ghidra's C is a sketch.
- **Coverage decides what can be checked.** The walk never redraws the
  weapon picture; switching weapons in a script did. Each area of the game
  needs its scripted scenario.
- **Small hot functions alone make the game slower**: `edge_span` runs for
  every row of every polygon and costs more in crossings than it saves
  (36 -> 39 CPU seconds on the walk). Such functions are checked
  (`NativeDeferred`: installed only with `DF_VERIFY`) and go live with
  their callers, when the calls become C++ calls.

## First cluster: polygons (2026-12-08)

`draw_triangle` 0x462df0 (one triangle of an object: by its size on
screen a polygon or one or three pixels; `poly_extent` 0x462280,
`plot3` 0x4614c0, `plot1` 0x4613c0, `in_view` 0x461490) and
`draw_poly` 0x461fd0 (the polygon) with everything it calls: `poly_gradients` 0x461690, `poly_edges` 0x461e30,
`edge_setup` 0x461b10, `edge_span` 0x461cd0, `pick_filler` 0x4683b0, and
the span fillers' set-ups (assembly: 0x468a6c, 0x468e56, 0x469258,
0x4696b3). The spans themselves were native already (`spans.cpp`). Also
`present_frame` 0x4968c0 (the frame copy into the DirectDraw surface).
All identical under `DF_VERIFY` on both renderers; the walk went from
35.5 to 27.8 CPU seconds. Then the object renderer above it, `draw_model`
0x46b1d0 (`objects.cpp`: transform 0x469dc0 with its MMX path, skinned
transform 0x469fc0, matrix times vector 0x45cda0, projection 0x46a040,
lighting 0x46aff0): ~26.5. With only `draw_model` and the lighting native
it was no faster: its five calls per model into emulated code cost what
the native code saved.

- **A cluster is only faster when it is complete.** With `draw_poly`
  native but `poly_gradients`, `pick_filler` and the set-ups still
  emulated, the walk took 44.5 CPU seconds instead of 35.5: each call from
  native code into emulated code starts the emulator again, 3.7 million
  times each on the walk. The parts are checked one by one where emulated
  callers call them, and installed in play only through their caller
  (`NativeDeferred`).
- **Calls into the assembly need the original's exact ESP.** The modules
  keep variables in the moved data, and one of them saves ESP; a native
  caller whose stack was 16 bytes off made `DF_VERIFY` report
  `memory 00f000d0`. `Frame` mirrors the original's stack (`alloc` for
  each `sub esp`/push block, `scratch` for space below it) and its calls
  use no gap.

## How to pick and convert functions

1. Clusters, not single functions: a hot function with all its callees
   (done: the polygon cluster above), so the calls between them are C++
   calls and the game gets faster, not slower. Done since: the text renderer
   0x44c190 (a leaf, 20 callers: 26.4 -> 25.7 CPU s); triangle clipping
   0x46a930/0x46a250/0x46a110 under `draw_model` (-> 25.2). For 0x46a250,
   whose six cases push eight arguments each with ESP-relative reads, a
   short script that tracks the pushes over the disassembly gave the
   arguments; doing that by hand is where mistakes would come from.
   The sorted scanline pass 0x46be50 with its five callees
   (`scanline.cpp`, -> ~24.8). Its set-up 0x46c4c0 is x87 code: it is
   transcribed instruction by instruction onto a model of the x87 stack
   (`X87`), generated by a script from the instructions' bytes, because
   Ghidra's listing prints `D8 CC` (ST0 = ST0 * ST4) and `DC CC` (ST4 =
   ST4 * ST0) both as `FMUL ST4`. The model keeps the physical registers,
   TOP and tags as the original leaves them, since DF_VERIFY compares the
   MMX registers, which are the x87 registers' mantissas; the
   rounding helper 0x49bae6 (frndint, towards zero) leaves the rounded
   value in the register before fistp pops it. The emulator honours
   precision control: at 53 bits each result is computed as a double.
   0x46c7e0 exchanges two arguments through one of their stack slots,
   which the stand-alone check sees.
2. Only what the profile asks for: after the clusters above, every
   remaining game function is under 1% of the walk, and the game runs at
   its cap. A new hot spot (another mission, a scene) is measured first
   (`tools/bench.sh prof`, `instr`).
3. A scripted scenario that reaches the code before converting it, added
   to `tools/bench.sh` or as `DF_INPUT` scripts: `DF_VERIFY` can only
   check what a run executes.
