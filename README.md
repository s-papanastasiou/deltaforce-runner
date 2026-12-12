# Delta Force port

Goal: run NovaLogic's *Delta Force* (1998, Windows) on modern Linux
systems from the original GOG game files, at a speed competitive with
Wine, and with the look of a PC from its time when wanted.

1. **The runner.** The game's own `Df.exe` runs in the Unicorn CPU
   emulator, with the Windows functions it uses (about 250, plus DirectDraw
   and DirectSound) supplied by SDL3. The same approach as the Fantasy
   General runner ([fantasy-general-runner](https://github.com/s-papanastasiou/fantasy-general-runner)).
2. **Native code where speed needs it.** Hot functions (the voxel terrain,
   sky, object and polygon renderers, text, frame copy) are rewritten in
   C++ (`runner/src/game/`, docs/NATIVE.md) and checked against the
   original by running both from the same saved machine state
   (`DF_VERIFY`). The rest of the game stays emulated.
3. **The period look.** An optional CRT filter (DOSBox Staging's VGA
   monitor shaders) shows the game as it looked on a late-1990s PC
   monitor: scanlines, shadow mask and glow, at whole scales.

Where it stands: missions play from start to end, and the game holds its
full 62.5 frames a second as under Wine, at a fraction of Wine's CPU use
(see "Compared with Wine" below).

<p align="center">
  <img src="docs/screenshots/title.png" alt="Title screen" width="49%">
  <img src="docs/screenshots/mission.png" alt="First mission, 800x600" width="49%">
</p>
<p align="center"><em>The title screen, and the first mission at 800x600, both in the runner.</em></p>

**No game files are in this repository.** Everything is read from a legally
owned install. Anything derived from the game (`extracted/`,
`ghidra-project/`) is git-ignored; the two screenshots above are the only
exception.

## Download

Linux packages (64-bit, Ubuntu 22.04+, Debian 12+, Fedora, SteamOS, ...)
are on the [Releases](https://github.com/s-papanastasiou/deltaforce-runner/releases)
page: unpack, run `./df-runner`, and the launcher finds the game or
installs it from GOG's installer. `./install-desktop-entry.sh` adds a menu
entry. The package's `README.txt` lists keys and options.

## Building from source

```sh
tools/setup_tooling.sh     # JDK, Ghidra (+ Watcom compiler spec, GhidraMCP), Open Watcom -> tools/vendor/
tools/ghidra/import.sh     # Ghidra project from the installed Df.exe -> ghidra-project/
tools/ghidra.sh            # Ghidra GUI (with GhidraMCP for Claude Code)
tools/run.sh               # build the runner (build/), open the launcher, start the game
tools/build_release.sh     # the Linux release package (Ubuntu 22.04 container) -> dist/
tools/bench.sh cpu|fps|prof|verify   # speed and correctness runs (scripted walk, offscreen)
```

Building needs (Fedora): `gcc-c++ cmake ninja-build SDL3-devel unicorn-devel glslang`
(Debian/Ubuntu: `glslang-tools`). The launcher installs the game from
GOG's Windows installer itself (`src/inno.cpp`; LZMA from
`runner/third_party/lzma/`, public domain): no innoextract.
`tools/setup_tooling.sh` also builds a patched Unicorn (about 3x faster in a
mission), which the runner uses when present.
The runner builds optimised by default (`-O3`, link-time optimisation:
about 3.5% less work than `-O2`). For the plain `-O2` build, for stepping
through code or comparing: `cmake -S runner -B build
-DCMAKE_BUILD_TYPE=RelWithDebInfo` (back with `-DCMAKE_BUILD_TYPE=Release`).
Both keep debug symbols.

**The launcher** (started without options, or with `--launcher`) finds the
game (Heroic, GOG, Lutris and Wine folders, or a folder you choose), can
install it from GOG's installer (`setup_delta_force_*.exe`, found in
`~/Downloads` or chosen) into `~/.local/share/df-runner/game`, and sets
the runner's options: full screen or window, scaling, the CRT filter
(DOSBox Staging's VGA monitor shaders, Vulkan), vsync, mouse look speed.
Each setting is a command-line option (`df-runner --help`). In the game:
Alt+Enter full screen, Alt+C CRT filter, Alt+S scaling (the game uses
Ctrl to fire and F9/F11 for views, so not Ctrl+F9/Ctrl+F11).

**Changes to the game** (the install itself is never modified):

- 1024x768 can be chosen in the options menu and with V in a mission.
- The main menu's "Update to latest version" button is hidden (its online
  service is long gone).
- Frame rates above the game's 62.5: with `--fps 120` (launcher: Display,
  Frame rate) frames are drawn between the game's ticks with the camera
  interpolated, one tick (16 ms) behind. Experimental; objects still move
  at 62.5 steps a second.

**Compared with Wine** (Wine 11.22, Fedora/GNOME, December 2026; the same
mission walk in both):

- Picture: the same frames at 800x600 (checked pixel by pixel on a
  virtual display; only the drifting clouds differ).
- Speed: both hold the game's 62 frames a second.
- Window mode: in a window the game drops to 320x240 under Wine (stretched
  to 640x480); the runner shows 800x600 or 1024x768 in a window. Wine's
  full screen at 800x600 shows in a corner of a large desktop, and its
  mouse spins the camera or does nothing.
- CPU, 320x240 in a window on the desktop: Wine a full core (the game's
  loop never rests: it sleeps for zero time), the runner 13% of one.

Third-party files: `runner/shaders/` (MIT, DOSBox Staging), `runner/third_party/`
(Inter font, OFL; stb_truetype, public domain/MIT; LZMA SDK decoder, public
domain), each with its notes. See `docs/STATUS.md` for where things stand and `docs/NOTES.md`
for what is known about the executable.
