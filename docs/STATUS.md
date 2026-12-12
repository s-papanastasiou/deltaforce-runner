# Project status and how to pick it up

Last updated 2026-12-06 (end of session).

## Where things stand

- **Single-player missions are playable** (2026-12-06, played by hand):
  `tools/run.sh` builds `build/df-runner`, which loads the installed
  `Df.exe` into Unicorn and runs it. Menus, full screen DirectDraw (32-bit),
  mouse look, keyboard, sound and music work, with either renderer
  (`renderer` = 1 32-bit, 0 8-bit; the 8-bit one checked at every
  `game_res`, 0-5). No intro video in the GOG copy (see Lessons). Not
  tried: multiplayer/network,
  joystick.
- **Speed**: with the native terrain renderer the user finds the game
  smooth (2026-12-06; before it was choppier than under Wine), but slower
  than Wine near buildings. 2026-12-07: native sky and polygon spans; the
  first mission's walk to the base (headless) now stays at the game's cap
  of 62.5 frames/s (was 28-38 in view of the base, 42 standing at the
  start). The user confirmed it smooth (base, palms, scope; 2026-12-07).
- **Launcher** (2026-12-06, from the Fantasy General runner): shown
  without options or with `--launcher`; finds the game or installs it from
  GOG's installer (built-in unpacker since 2026-12-12, `src/inno.cpp`
  from the DF2 runner, no innoextract; `app/` only, ~4 s, into
  `~/.local/share/df-runner/game`); runner settings in
  `~/.local/share/df-runner/settings.ini`, each a command-line option
  (`settings.*`). **CRT filter** (`crt.*`, `shaders/`): DOSBox Staging's
  VGA monitor shaders as in FG (vga-1080p at 2x, crt-hyllian vga-1440p /
  vga-4k at 3x/4x); needs SDL's GPU renderer on Vulkan, which the runner
  now prefers (same walk headless: within ~2 frames/s of OpenGL;
  `SDL_RENDER_DRIVER=opengl` picks the old one). Defaults changed with it: full
  screen, integer scaling.
  2026-12-07 (user request): window size (`--scale`, default 2) counts
  800x600, the game's largest menu mode, not 640x480. Without a df.cfg the
  game starts at `game_res` 4, 800x600 (its own default was 3, 640x480;
  `fix_game_bugs`, 0x407144). Mode 5, 1024x768: in the game's mode table
  and its menu labels (`OM1024BY768`, in Dfbase.pff), but the options menu
  stopped at `max_res` (3 or 4 by CPU). The menu now goes up to 5 (0x412701,
  0x412720; on the user's request). Checked headless, 32-bit: menu shows
  "1024 BY 768", the mission runs at 1024x768 and draws correctly (also
  with `max_res = 4` left in df.cfg). Speed: 62.5 frames/s on open ground,
  47-49 walking toward the base (800x600: 62.5 throughout).
  2026-12-08 (user request): the main menu's "Update to latest version"
  button is hidden (it ran update.exe, not in the GOG version, for a
  NovaWorld server long gone). The menu is a script in Dfbase.pff; the
  file layer now changes bytes as they are read (`win32::add_read_edit`,
  checked against the file at open, install untouched), and
  `hide_update_button` comments out its BUTTON line and moves Exit up into
  its place (y 284 -> 254). Checked headless: six buttons, no gap; U does
  nothing; Exit in its new place quits.
  2026-12-08 (user request): frame rates above the game's 62.5 (`--fps N`,
  63-240; launcher Display tab, "120 (experimental)"; `game/frames.cpp`).
  The main loop 0x461270 ticks every 16 ms and draws once per tick; in a
  mission more frames are drawn after its Sleep(0), and every frame's
  camera (0x6ba3f4: x, y, z, three angles, computed by 0x42a6e0) is blended
  between the last two ticks', so the picture is one tick (16 ms) behind.
  Snaps on a change of viewed object or camera mode or a jump over 16 m.
  The camera and the frame counter 0x67dbcc are put back after each draw
  (the tick reads the camera, 0x45e050). Objects still move per tick.
  Hooks inside functions (`DF_HOOK`), installed only with the option, not
  checked by DF_VERIFY. Walk at 120: 113-115 frames/s on average (dips to
  ~104 with the machine in use), camera steps proportional to frame time
  (DF_FPS_LOG), the game's pace unchanged (waypoint at 70 s 91/94 m, as
  without). Not yet tried on a screen. With vsync on, the display paces
  the frames (one whenever the game is idle, each waiting for its refresh;
  at most 240/s if the driver does not wait): headless, where nothing
  waits, 106-140 frames/s, pace unchanged.
  Fixed (user report): a doubled gun at 120. Objects are drawn at their
  own position, so the player's gun (at the viewed object) was a fraction
  of a tick off the blended camera, alternately per frame (DF_FRAMES dump
  while turning: gun centre x 114/161 alternating). The viewed object's
  position and angles (+0x24..+0x38) are now blended and put back with the
  camera: gun centre 208.4-208.9 over 30 frames, as at 62.5 (208.2-208.8);
  scenery moves an even 2 px a frame while turning; pace unchanged.
  `DF_FRAMES=secs:count:PREFIX` dumps consecutive presented frames.
  Faster scripted runs (user observation: a click ends the splash): the
  walk clicks the splash away at 2.5 s and takes each screen a second or
  so after it is up (they come within a second), Up 15-45 s, exit 46 s
  (was 76; verify 85, was 115). Same mission, same walk. Not comparable
  with earlier numbers: new baseline 319.3-319.4 G instructions (instr),
  62.5 frames/s; verify of plane 500 checks (800 on the 115 s run).
  Native code re-examined (user request), profile of the walk: 71% native
  code (terrain 31%), 18% Unicorn runtime, 8% emulated game code. DF_PERF
  now counts crossings both ways (65,000/s into native code, ~200/s back)
  and lists the natives entered from emulated code and their callers at
  exit. Most of Unicorn's share was not the general registers but the
  FPU/MMX state: the span fillers, called directly from native polygon
  code ~950,000 times a second, each read and wrote all eight MMX
  registers through Unicorn's per-register path. Now cpu_fpu_read/write
  keep that state on the host while native code runs and write it back
  before any emulated code runs (cpu_unicorn.cpp; DF_VERIFY syncs before
  comparing). Also uc_x86_regs32_read/_write_intr in the Unicorn patch
  (the ten registers per crossing in one call). Walk 319.9 -> 276.4 G
  instructions (-13.6%), CPU 16.9 -> 15.2 s; verified identical: the
  natives entered from emulated code (sphere_in_view, sky_row,
  tile_unpack32, terrain, draw_model, draw_queued, draw_object_parts,
  draw_text, matrices, plane, sky_row8, fill32), renderers 1 and 0.
  Then: natives found by a hash table instead of two std::map walks per
  direct call (276.4 -> 272.6 G), and the game's 32-bit DirectDraw surface
  goes to the texture without the copy into g_rgb (XRGB texture: the top
  byte is ignored; screenshots and DF_FRAMES read what is shown): 272.6 ->
  265.2 G. In all 319.9 -> 265.2 G (-17%). Screenshots checked in menus
  and the mission on both renderers.
  Left: the terrain renderer (~35% of the time, the work itself), and the
  two callers behind 60% of the remaining crossings, 0x485040
  (sphere_in_view, 158 instructions) and the sky 0x48c650 (sky_row, 251),
  now worth ~1% (crossings are cheaper).
- Build: Release (-O3 -g, LTO) is now the default; RelWithDebInfo keeps
  the old -O2 build. Walk 266 -> 257 G instructions; natives verified
  identical with it (terrain tiled/flat 400 calls each, sky_row 700,
  draw_model 100, spans, sphere_in_view). -march=x86-64-v3 would save ~2%
  more but drops pre-AVX2 CPUs: not done. Left after this (without
  converting more functions): call_function's Regs copies (~1M calls/s, 2-4%), and
  the terrain loop, whose time is height-map reads (memory), not math.
- Compared with Wine 11.22 (README): same frames at 800x600 (Xvfb, pixel
  diff: only the clouds), both 62 fps. Wine's windowed mode is 320x240
  stretched (0x403480 turns modes 4/5 into 0 when windowed); Wine burns a
  core (the game's Sleep(0) loop), the runner 13% at 320x240. Test script:
  drives Wine or the runner (RUNNER=) on Xvfb or the desktop with XTest,
  reads the game's per-second frame count at 0x67dbd0 from Wine's process.
  Launcher size: the desktop's scale, but at least 1x per 1920x1080 of the
  screen's pixels (2x on a 4K screen at 100%; user request), within the
  usable area. Logged as `launcher: screen WxH, desktop scale ...`.
  CRT filter at every game resolution (user request; was 640x480 only, a
  limit carried over from FG): the look still follows screen rows per game
  line, so on 4K 800x600 gets vga-1440p (3 rows), 1024x768 vga-1080p (2);
  fewer than 2 rows (800x600 on 1080p) draws plainly. Checked with
  DF_CRT_SHOTS in a mission at both; colour balance neutral (the mask's
  tint seen 1:1 is the same as at 640x480).
  Whole scales checked (DF_CRT_SHOTS, rows per game line in flat sky):
  every line the same pattern at 2x/3x/4x; filling 4K at 3.6x drifts
  (uneven, banded scanlines). So with the filter selected the launcher
  greys out Fit and uses Integer (user request); in the game Alt+S is
  logged but the picture stays integer while the filter is on.
  Full screen sizes itself (SDL's logical presentation: largest whole
  scale that fits, or the full height with Fit), so the launcher greys out
  Window size then; the saved size is the window's after Alt+Enter.
- **First native code**: the voxel terrain renderer (`game/terrain.cpp`),
  checked against the original with `DF_VERIFY` (README, point 2).
- Writes go to `~/.local/share/df-runner/drive-c/DF` (overlay over the
  install, which is never changed).
- Ghidra: `Df.exe` open in the GUI with GhidraMCP (2,673 functions);
  `tools/ghidra/run.py DFDecompile.java <hex address>` decompiles through it.
  While the GUI is open the headless scripts fail ("Unable to lock
  project"); `objdump -d -M intel Df.exe` works on the original file.
- Licence GPL-2.0-or-later, as Fantasy General. Public on GitHub as
  `s-papanastasiou/deltaforce-runner` (2026-12-09). It started from one
  commit of the code; the earlier local history (75 commits) was deleted
  on the user's request and the working copy is now a clone. The game's
  manual and addendum (NovaLogic's PDFs, mentioned in docs/NOTES.md) are
  not in the repository. Changes go on a branch with a pull request, never
  straight to main (user's rule); PRs are squash-merged.

## Runner layout (`runner/src`)

- `main.cpp`, `pe_image.*` (loader), `cpu_unicorn.cpp` (CPU, callbacks via
  nested `uc_emu_start`, async delivery between blocks), `guest_memory.*`
  (layout), `guest_heap.*`, `video.*` (SDL3 window), `audio.*` (mixer),
  `png.*`.
- `win32/`: the Windows replacement (object library `df_win32`, no emulator
  calls except `cpu_call` for callbacks). `api.*` thunks and the typed
  handler adapter (`DF_API`, `DF_API_AS`), `com.*`, `kernel32*.cpp`,
  `files.*` (paths and overlay), `handles.*`, `window.cpp` (USER32
  windows/messages/input), `user32.cpp`, `gdi32.cpp`, `winmm.cpp`,
  `async.*` (timeSetEvent), `ddraw.cpp`, `dsound.cpp`, `wsock32.cpp`.
- `game_patches.*`: changes to the loaded image (variables moved out of the
  code section; `moved_addr()` gives their new address) and fixes to bugs
  of the original (`fix_game_bugs`).
- `game/`: native replacements of game functions. `native.*` (registry,
  `DF_NATIVE(addr, name)`, `int 0xFD` patched at the function, `DF_VERIFY`),
  `terrain.cpp` (voxel renderer), `sky.cpp` (cloud rows), `spans.cpp`
  (polygon span fillers), `tiles.cpp` (terrain tiles), `mmx.h` (MMX lane
  helpers). Decompiled C (`DF_CDECL`/`DF_CDECL_VOID`: __cdecl functions
  as C++ with `Args`, `ld`/`st`, `call_cdecl`; DF_VERIFY leaves out the
  scratch registers): `geometry.cpp` (matrix product, sphere in view),
  `hud.cpp` (weapon picture), `poly.cpp` (object triangles: 0x462df0 and
  everything below it down to the span fillers; the parts with one caller
  are `NativeDeferred`, installed only with DF_VERIFY), `display.cpp`
  (frame copy into the DirectDraw surface), `objects.cpp` (the object
  renderer 0x46b1d0: transform, projection, lighting, triangle records),
  `text.cpp` (strings, antialiased with the MMX blend), `scanline.cpp`
  (the queued triangles' sorted scanline pass 0x46be50, with a model of
  the x87 for its one floating-point function), `plane.cpp` (the plane
  under the terrain). `Frame` keeps the original's
  stack for calls into the assembly (`enter` for C++ calls between
  decompiled functions). See docs/NATIVE.md.
- `perf.*`: `DF_PERF=1` frame rate and time split every 2 s.
- `profile.*`: `DF_PROFILE` samples where the game code runs (below).
- `settings.*` (options, settings.ini), `launcher*.cpp` (launcher window,
  stb_truetype text), `game_locate.*` (finding/installing the game),
  `crt.*` (CRT filter).
- CPU helpers for native code (`cpu.h`): `cpu_call_regs` (call game code
  with given registers), `cpu_run_guest`, `cpu_fpu_read/write` (MMX
  registers = mantissas of FP0..FP7 in Unicorn), `cpu_write_code`.
- A call to an import without a handler stops with its name and caller.

## Testing without a person at the keyboard

```sh
SDL_VIDEO_DRIVER=offscreen SDL_AUDIO_DRIVER=dummy DF_SHOTS="8:/tmp/a.png;15:/tmp/b.png" \
    DF_EXIT_AFTER=16 timeout -s KILL 60 build/df-runner
```
Title screen by 8 s, Choose Soldier by 15 s. `DF_TRACE=1` logs every
Windows call (large: the game polls `PeekMessage`/`Sleep(0)`).

Into the first mission (Peru, Insurrection) by about 45 s, with frame rate
reports every 2 s:
```sh
SDL_VIDEO_DRIVER=offscreen SDL_AUDIO_DRIVER=dummy DF_PERF=1 \
    DF_INPUT="16:click:318,439;18:click:320,142;20:click:318,439;25:click:318,439" \
    DF_SHOTS="55:/tmp/m.png" DF_EXIT_AFTER=60 timeout -s KILL 120 build/df-runner
```
`DF_INPUT` items: `secs:click:x,y`, `secs:key:Name`, `secs:down:Name`,
`secs:up:Name` (SDL key names, e.g. `45:down:Up;70:up:Up` walks forward),
`secs:poke:addr=value` (hex, writes game memory: a setting without a key).
`secs:rel:dx,dy[,n]` moves the mouse by dx,dy (n times; mouse look: send
one per frame through DF_CONTROL to turn). Scope: `S` (W is next waypoint
with the default keys).
In a mission the arrow keys strafe; turning is `Keypad 4`/`Keypad 6`
(about 90 degrees/s). To the first mission's base (buildings in view from
~85 s; the soldier is usually shot around 95-130 s):
`DF_INPUT="16:click:318,439;18:click:320,142;20:click:318,439;25:click:318,439;45:down:Keypad 4;45.52:up:Keypad 4;46:down:Up"`.
Other switches: `DF_NO_NATIVE=1` (all game code emulated; `1` or empty;
a list of names, e.g. `sky_row,span_tex`, keeps only those emulated), `DF_VERIFY=N` (see Speed), `DF_DEPTHS=8,16,32` (display
depths offered), `DF_DEBUG_MEM=1` (address of a bad access, slow).
**Steering a run step by step** (timed scripts drift between runs: the
game's speed follows the frame rate): `mkfifo ctl`, start with
`DF_CONTROL=ctl` (in the background), then write DF_INPUT items without
the time, one per line: `echo click:320,240 > ctl`, `down:Keypad 6`,
`shot:/tmp/now.png`, `profile:on` / `profile:off:p.txt` (with
`DF_PROFILE=manual`), `exit`. In a mission a click at 320,240 (the
640x480 window's centre, whatever the game resolution) fires without
moving the view; Ctrl fires (fixed 2026-12-08: key messages now carry
VK_CONTROL/VK_SHIFT/VK_MENU as on Windows, not the left/right codes). The first mission now (2026-12-07,
after the user's progress) is "Insurrection", by day, palms at the start.
Scripted runs (`DF_INPUT`, `DF_SHOTS`, `DF_EXIT_AFTER`, `DF_CONTROL`) skip the launcher;
`DF_LAUNCHER_SHOTS=prefix` draws its tabs into PNGs, `DF_CRT_SHOTS` the
frame through the CRT filter. GOG's installer has no df.cfg; the game runs
on its defaults without one.
The game's settings live in `~/.local/share/df-runner/drive-c/DF/df.cfg`; back it up
before a test changes it (the game rewrites it).
- **Release packages** (2026-12-09, Linux only, as Fantasy General's):
  `tools/build_release.sh [VERSION]` builds
  `dist/deltaforce-runner-VERSION-linux-x86_64.tar.gz` in an Ubuntu 22.04
  container (`tools/release/linux-build.sh`: SDL3 3.4.20 built and bundled
  in `lib/`, Unicorn 2.1.4 with the speed patch linked in statically, C++
  runtime static, `DF_PORTABLE`; glibc 2.35+). The GitHub workflow
  (`.github/workflows/release.yml`) builds it for pull requests (artifact)
  and publishes a Release for a pushed `v*` tag. Runner: `--version`
  (`DF_VERSION`, also in the launcher's title), log file
  `~/.local/share/df-runner/df-runner.log`, errors (game not found, a
  fatal stop) in a message box, Wayland app id `deltaforce-runner` matching
  the desktop entry (`runner/linux/`: icon, `install-desktop-entry.sh`,
  `README-linux.txt`). Checked: the package runs the bench walk into the
  mission in bare Ubuntu 22.04 and Debian 12 containers (offscreen; frames
  as on the host but for the scripted runs' usual drift); at the 62.5 cap
  with the same CPU time as the dev build, but 272.6 G instructions against
  257.5 G (GCC 12 in Ubuntu 22.04 vs Fedora's). The user tried the
  package by hand ("works and looks good"). Released: **v0.8.0**
  (2026-12-09, PR #1, the version the user chose).

## Speed

- **Use the patched Unicorn** (`tools/setup_tooling.sh` builds it into
  `tools/vendor/unicorn`, CMake picks it up and warns when it does not).
  Unicorn 2.1.4 sends a write down its slow path whenever the page is
  executable in the TLB, which on x86 without paging is every page;
  `tools/patches/unicorn-2.1.4-speed.patch` lets pages without
  translated code take the fast path, as QEMU does (12.6 -> 33 frames/s).
  Unicorn's development branch (2026-11) has the same code. The patch also
  sets the MMX state inline instead of calling `helper_enter_mmx` before
  every MMX instruction, and drops Unicorn's exit check after every load
  and store while no memory hooks exist (33 -> 41 frames/s).
- **No memory hooks** in normal runs: any `UC_HOOK_MEM_*` hook (even
  `UC_HOOK_MEM_INVALID`) keeps every write on the slow path. The
  invalid-access hook is only installed with `DF_DEBUG_MEM=1`.
- **Variables inside the code section** are moved to `0xF00000` at load
  (`game_patches.cpp`, relocation table, ranges from
  `tools/ghidra/scripts/DFDataGap.java`): writes to pages with code always
  take the slow path.
- **Idle CPU**: the game's fixed-step loop (0x461270: run a tick per
  16 ms, else `Sleep(0)`) polled GetTickCount/Sleep(0) millions of times a
  second in the menus and at the mission frame cap. `Sleep(0)` right after
  a `GetTickCount` that saw the current millisecond now sleeps until the
  next one (kernel32.cpp). Start-up + menus, 40 s: 100% -> 22% of a core,
  same 62 frames/s; mission speed unchanged.
- No vsync by default (`DF_VSYNC=1` turns it on): waiting for the display
  stalls the emulated game and paces ~30-40 frames/s unevenly on 60 Hz.
- What was left before the MMX/exit-check patch (perf): the game's
  translated code ~42%, retranslation after the voxel renderer patches its
  own code ~16%, MMX entry helper ~9%, exit checks + per-block timer hook
  ~12%. Replacing the block hook by a cross-thread `uc_emu_stop` would save
  only ~6% (the exit check at block start stays) and crashed once.
- **Profile of the game code**: `DF_PROFILE=80:96 DF_PROFILE_OUT=p.txt`
  samples block addresses every 250 us (native functions count under
  their address); `tools/profile.py p.txt` groups them by function, from
  `build/functions.txt` (`tools/ghidra/run.py DFFunctions.java >
  build/functions.txt`). Unnamed `?` addresses are code Ghidra has no
  function for (the assembly module at 0x4686d0 is reached through a
  function table).
- **Sky** (`game/sky.cpp`, 0x459532): the cloud layer, row by row; about
  a quarter of mission time everywhere, and it rewrote its own shift count.
  Native: base views 34-38 -> 50-54 frames/s, start 42 -> 60.
- **Polygon spans** (`game/spans.cpp`): the assembly module at 0x4686d0
  fills a function table (0xa164f0..) with span fillers per colour depth;
  three 32-bit ones (0x468cda, 0x4690cc, 0x4694df) took a third of the
  time near buildings. Their constants are patched into their instructions;
  the native versions read them from there at each call. Native: the walk
  to the base stays at 62.5 frames/s (headless, ~10% to spare).
- **Palm fronds close up** (shoot a palm, look at the fallen crown):
  31-35 frames/s; the filler 0x469945 (shaded, texel 0 transparent) took
  47%. Its working variables 0x4696ab/0x4696af are on its own code page,
  so every pixel pair dropped the loop's translation. Native
  (`span_tex_shade_key`): 56-59 frames/s with the fronds filling the view.
- **Rifle scope (S) panned over distant ground**: the scope's zoomed view
  needs full-detail map tiles far away, so panning unpacks ~5000-9000
  tiles a second (FUN_0048c210 -> four builders, one per level of
  detail: 0x489ff0, 0x48a9c0, 0x48b420, 0x48bd20, MMX). Emulated: ~22 us a
  tile, 12-19% of the time, up to 4.7 ms in one frame; busy 65-79%.
  Native (`game/tiles.cpp`, checked with DF_VERIFY): 2-3.5%, busy 39-45%.
  Confirmed smooth on the user's machine (fullscreen, 2x, 2026-12-07).
- Native code reads game memory through `guest_base()`, now inline (it was
  a call per access: the terrain loop took 30% instead of 19%).
- Mouse moves not yet read merge into one WM_MOUSEMOVE, as on Windows (a
  mouse reporting thousands of times a second queued one per report).
- `perf:` lines end with the slowest frame of the period (stutter that the
  average hides). With DF_VERIFY the game re-centres the cursor late and
  the runner's relative mouse mode flaps (log `mouse: relative mode`).
- Profiling (DF_PROFILE) installs a block hook that costs ~11%: compare
  speed without it. Samples in game code called from native code (the
  tile callback) count for that code now, not for the native caller.
- What is left in view of the base (DF_PROFILE): native terrain 21%,
  native spans ~17%, then 0x461fd0/0x461cd0/0x461e30 (~20%, emulated),
  0x46b1d0, 0x4969c0.
- **8-bit renderer** (2026-12-07, user request): its sky row (0x45940a,
  39% emulated) and its four span fillers (0x468b78, 0x468f62, 0x469345,
  0x4697a0; same set-ups as the 32-bit ones, byte pixels) are native
  (`sky_row8`, `span_*8`), each checked with DF_VERIFY (800-900 calls,
  identical). The 8-bit walk to the base: 33-45 -> 62.5 frames/s.
- **Crossing into native code** (2026-12-08): a host profile (`perf record
  -p`, no call stacks) at 1024x768 near the base showed ~20% in Unicorn
  register access and 6% in the block hook. Three changes, measured as CPU
  seconds of the same capped 800x600 walk (`/usr/bin/time`, steadier than
  frames/s): 49.5 s before; FPU state read/written in one batch call and
  once per span/sky call; no block hook (the timer thread stops the CPU
  itself, `cpu_request_stop`; the hook only with DF_PROFILE): 43.9 s;
  `uc_reg_write_batch_intr` (patched Unicorn) for the interrupt hook's
  register write, so a new EIP no longer makes Unicorn leave and restart
  its loop: 40.1 s (-19% in all). 1024x768 near the base: 42-50 -> 52-60
  frames/s. Callbacks (30/s) and music unchanged (audio recorded with
  `SDL_AUDIO_DRIVER=disk`: no gaps).
- **Native terrain, compiled better** (2026-12-08): host profile
  (`perf annotate`) of `render<true,4,false>`: the emulated registers lived
  on the stack (a guest store goes through a byte pointer, which may alias
  anything whose address was taken: the `Cpu` struct passed to the tile
  call), a quarter of the time went to packing/unpacking 64-bit MMX values
  (`mmx::Lanes` keeps the two lanes apart), and two 32-bit stores followed
  by a 64-bit load stalled store forwarding. Now: registers are plain locals
  (`eax`.., `m0`..`m7`; the tile call gets a packed copy), three working
  variables written every step (0x456fcc/0x456fe4/0x456fd0) stay in locals
  until the tile call and the end. Same memory and registers left behind:
  all four entry points and their wide paths re-verified (300-500 calls
  each). Renderer samples 7403 -> 5892 (-20%); same capped walk 37.6 ->
  35.4 CPU seconds; 1024x768 near the base 56-61 -> 62.5 frames/s (cap).
  What is left in it is mostly the height-map reads (cache misses). GCC's
  scalarization limit was not the reason (tried).
- `perf record` needs `kernel.perf_event_paranoid` <= 1 for call stacks.
- Native replacements of game functions: `game/native.*` (`int 0xFD` at
  the function, `DF_NATIVE`). The heap list walkers (0x498960..0x498a00)
  looked hot but gained nothing once writes were fast.
- **Voxel terrain renderer** is native (`game/terrain.cpp`): all four
  entry points (tiled/flat map x 32/8-bit pixels) and their "wide" paths
  ([0x456ff0] == 1, from the setting at 0x67f518). They follow the original
  instruction for instruction. The original wrote ~25 constants into its
  own loop on every call, so the loop was retranslated each time. Same
  walk through the first mission: 40-49 -> 56-62.5 frames/s (62.5 is the
  game's frame cap), heavy views 33-36 -> 41-49.
  The non-MMX renderers (0x459930, 0x459635: [0x4f8710] == 0) are not
  replaced; this CPU has MMX.
- **`DF_VERIFY=N`** checks every Nth call of each native function: from
  the same state (memory incl. code section, registers, MMX/x87) it runs the
  native version and the original and compares registers, MMX state and all
  memory but the code section; it stops at the first difference.
  `DF_VERIFY_SELF=1` runs the original twice instead (tests the check),
  `DF_VERIFY_ONLY=name,...` checks only those (the span fillers run
  thousands of times a frame: check them with N in the hundreds, alone),
  `DF_VERIFY_TRACE=1` traces API calls in both runs. All eight renderer
  paths checked identical in the first mission, walking and turning: the
  8-bit ones with `renderer = 0` in df.cfg, the wide ones with
  `DF_INPUT="…;40:poke:67f518=1"`.
- A nested run that should stop at a return address (`cpu_run_guest`)
  must drop Unicorn's translation of that address first: code translated
  before the run carries no stop check and runs on (here: into the next
  frame).

## Lessons that are not obvious from the code

- **Watcom's linker leaves VirtualSize 0** in every section header; Ghidra
  needs `tools/pe_fix.py`, the runner sizes sections from the gaps.
- **SDL turns SIGTERM into a quit event**, which reaches the game as
  WM_CLOSE and is ignored in the intro: stop test runs with `timeout -s
  KILL` or `DF_EXIT_AFTER`.
- **Handlers may add thunks** (COM function tables), which moves the thunk
  vector: `dispatch` copies its entry first.
- **Nested `uc_emu_start` works** in Unicorn 2.1 (window procedures,
  EnumDisplayModes and timer callbacks are run that way).
- **The menus are 32-bit DIBs** drawn with `StretchDIBits`, not DirectDraw.
- **Full screen needs a 32-bit mode** in `EnumDisplayModes`: the game asks
  for 640x480x24, then x32; offered only 8/16-bit it stays on the GDI path.
- **Unicorn stops at `until` only in code translated for that run.** A
  nested run to a return address the game has run before runs on past it;
  `cpu_run_guest` drops the translation there first. (`cpu_call` returns to
  a `hlt` nothing else runs, so it is safe.)
- **DF_VERIFY must restore the code section too** (the game keeps
  variables there and the originals patch their instructions), and flush
  Unicorn's translations after restoring it.
- **Mouse look** (0x497d20): each frame the game drains mouse messages,
  `SetCursorPos` to the window centre, and takes position minus centre as
  the movement; SetCursorPos must post a WM_MOUSEMOVE at the centre, or
  the last movement repeats. The runner answers with SDL relative mode, scaled by
  `DF_MOUSE_SENS` (default 0.6; the game's slider applies on top).
- **Music is streamed by the game itself** from `Dfmusic.sbf` into a looping
  200 ms DirectSound buffer, refilled behind the play cursor by the 100 ms
  timer (0x494b30 -> 0x494b50). Menu music reaches the mixer (checked with
  `SDL_AUDIO_DRIVER=disk`, which writes `sdlaudio.raw`, float stereo).

- **8-bit picture a quarter wide** = 8-bit pixels in a 32-bit surface. The
  game only had that with `game_res` > 5 in df.cfg (possible only by hand,
  with `max_res` >= 6): the mission's mode setter (0x403480) then sets no
  mode, the menus' 640x480x32 stays. `fix_game_bugs` makes it 5. The game
  knows six modes per depth (enumeration callback 0x4012a0): 320x240,
  400x300, 512x384, 640x480, 800x600, 1024x768.

- **A build directory keeps pkg-config's first answer**: `build/` was
  configured before the patched Unicorn existed and kept compiling against
  `/usr/include` (the patched library still loaded at run time through the
  run path). Delete `build/CMakeCache.txt` after building the patched
  Unicorn the first time; CMake reports
  "uc_reg_write_batch_intr available" when it uses it.

- **No intro movie in the GOG copy**: the game plays `INTRO.KDV` at start
  (0x413a9d -> 0x401bc0 -> player loop 0x49ae00; -3 = skipped by a key),
  and 0x401a90 uses the same file as its CD check (opens it, size,
  GetVolumeInformationA). GOG's `INTRO.KDV` is a 12 KB stub (a byte ramp,
  no video), so start-up shows the title screen for ~10 s and then the
  soldier screen, in the runner as on Windows (user, 2026-12-08).

## Decisions

- 2026-12-09 (user): the goal is to run on modern Linux at a speed
  competitive with Wine (reached), with the period CRT look through
  shaders. Game functions are converted to native code only for speed or
  a bug fix; the emulator stays. README.
- Runner first (Unicorn + SDL3, 64-bit, like Fantasy General), designed so
  game functions can be replaced by native code one at a time:
  1. the Windows replacement is its own library with a plain C interface,
     separate from the emulator code;
  2. every crossing between emulated and native code goes through one
     adapter (Watcom register convention, `__stdcall`, and callbacks the
     game hands to Windows: window procedure, timer and thread functions);
  3. differential testing (save machine state, run original and native
     version, compare) from the first replaced function: done as
     `DF_VERIFY` (game/native.cpp).
- Native code follows the original instruction for instruction (same
  memory accesses, same state left behind) until verified; readable
  rewrites come later, checked against that.
- Native C reaches game memory through access helpers (`ld`/`st`), on the
  emulator's flat 32-bit image.

## Next steps

1. By hand, confirmed by the user (2026-12-07): launcher, its 2x size on
   4K, 1024x768 from the options menu, the CRT filter in full screen.
   The runner's keys are Alt+C (CRT) and Alt+S (scaling) since
   2026-12-08: Ctrl+F9/Ctrl+F11 clashed with the game (Ctrl fires, F9 the
   forward observer, F11 the GPS contour map; manual p. 10-11).
   Game keys from the manual not yet tried in the runner: Scroll Lock
   (window/full screen: the game's own switch), H (turbo), F12
   (letterbox), Pause. V cycles to 1024x768 too (patched like the menu,
   2026-12-08).
2. Play by hand further: the user played a couple more missions
   (2026-12-08, "fast enough") and keeps testing as we go; implement what
   it stops on. Not tried: joystick, network.
3. Speed (2026-12-08): 1024x768 and the 8-bit renderer reach the 62.5
   frames/s cap on the walk to the first base. Measure with `tools/bench.sh`:
   `cpu` (CPU seconds of a capped run), `prof` (host samples, then
   `perf annotate`), `fps`; frames/s alone is too noisy. `verify NAMES`
   checks natives against the original (`BIN=` compares builds). Checking
   natives the menus call a lot (`draw_text`, `matrix_mul`, `xform_native`)
   slows the menus so the walk's timed clicks miss and the mission is never
   reached: verify those on their own, the rest together; a run that lists
   no terrain or sky checks did not reach the mission.
   2026-12-08: the object triangle cluster and the frame copy native, the
   walk 35.5 -> 27.8 CPU s; the object renderer 0x46b1d0 -> ~26.5; text
   0x44c190 -> 25.7; triangle clipping 0x46a930 -> 25.2. Then the sorted
   scanline pass 0x46be50: 516 -> 477 G instructions (median CPU 27.0 ->
   24.8 s); the 32-bit tile unpacker 0x48c210 native (the terrain called
   it through the emulator for each tile): 482 -> 477 G.
   The lights in the model's frame 0x46b140 (with 0x45d090, 0x45cfe0,
   0x45cf30), the last emulated call in draw_model: 475 -> 466 G (the
   profile showed 0.35%: a call into the emulator costs more than the
   samples at the called function).
   The multi-part object drawer 0x44d5e0 with the object matrix builder
   0x45d1e0 (installed for its 35 emulated callers) and its leaves
   (sine/cosine 0x4776c0, identity, rotation, translation): 466.5 -> 464.6 G.
   The plane under the terrain 0x48d040 with its MMX spans 0x45a110,
   0x459f01, 0x459d39 (`plane.cpp`): 464.6 -> 458.2 G. Not reached by the
   walk: 0x459d39 (8-bit modes other than [0x4f8704] == 6); the spans
   without MMX 0x48cd20/0x48cc20 stay emulated.
   The buffer fill 0x4569e0 (`display.cpp`, a host fill instead of the MMX
   loop): 458.0 -> 451.8 G.
   Compare builds with `tools/bench.sh instr`: instructions executed in
   user mode (perf stat) hardly change with other load on the machine
   (within 0.5%), while CPU seconds vary by 2-4 s from run to run when the
   machine is in use. Only at the frame cap (62.5) is the work the same;
   the mode says when a run fell below it.
   Left: Unicorn register access per native call, the terrain's
   height-map reads, the DirectDraw unlock 0x496680.
4. Original game bugs reported by others (docs/NOTES.md, "Bugs reported
   in the original game"): reproduce with scripted input, then fix;
   satchels/claymores and dropped jump taps first.
5. Ghidra: apply Windows signatures to the imports; find callbacks passed
   as immediates (e.g. the timer routine `0x4906a0`) in DFRecoverCode.
6. Native code (docs/NATIVE.md): done, the object renderer 0x46b1d0 down
   to the span fillers (27 functions with its lights; still emulated below
   it: the MMX triangle 0x462520 for flags 0x800), the frame copy, text,
   the sorted pass 0x46be50, the object drawer 0x44d5e0 and the matrix
   builder 0x45d1e0 (`geometry.h`), the plane 0x48d040, the buffer fill
   0x4569e0. The rest of the profile is under 1% per function: convert
   more only where a scene shows a new hot spot. Not reached by the walk:
   in_view 0x461490 (plot3 with clipping); plot1/plot3 seen once each.
7. Trace: collapse alternating repeats; PFF3 extractor (NovaPff, opennova).

## Ghidra

- `tools/ghidra/import.sh` builds the project; it refuses to overwrite an
  existing one, which holds hand-made names.
- Headless scripts: `DFDecompile` (decompile by address or name),
  `DFCallSites`, `DFRefs`, `DFImports`, `DFRegionStats`,
  `DFUndefinedReport`, `DFDataGap` (data inside the code section and its
  references), `DFFunctionStats`, `DFFunctionStrings`, `DFCodeCoverage`
  (the inventory in docs/NATIVE.md; the GUI locks the project, so
  run them headless on a copy of `ghidra-project`), `DFFuncRange`
  (functions in a range, with body ranges,
  callers and callees). Example:
  `tools/ghidra.sh --headless ghidra-project DeltaForce -process Df.exe -noanalysis -readOnly -scriptPath tools/ghidra/scripts -postScript DFImports.java DirectDraw`
- Start Ghidra with `tools/ghidra.sh` for the GhidraMCP tools in Claude Code
  (Claude Code asks to approve the `.mcp.json` server; `/mcp` to check).
