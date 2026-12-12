Runs NovaLogic's *Delta Force* (1998, Windows) on Linux from your own GOG copy of the game, without Wine. No game files are included.

**Linux only** (64-bit, about 2022 or newer: Ubuntu 22.04+, Debian 12+, Fedora, SteamOS, ...). Unpack `deltaforce-runner-*-linux-x86_64.tar.gz` and start `./df-runner`; `./install-desktop-entry.sh` adds a menu entry.

**The game:** install Delta Force from your GOG.com library with Heroic, Lutris or Wine (the runner finds it), or download GOG's Windows installer (`setup_delta_force_*.exe`) and let the launcher install it (nothing else needed).

Started this way, the runner opens a launcher: it shows where the game is and the runner's settings (full screen or window, scaling, CRT filter, vsync, frame rate, mouse look speed); Launch starts the game and remembers them. Started with command-line options, it skips the launcher. In the game: Alt+Enter full screen, Alt+C CRT filter, Alt+S scaling. The `README.txt` in the package lists keys and options; problems are logged to `~/.local/share/df-runner/df-runner.log`.

**What you get**

- The game at its full 62.5 frames a second, like under Wine, using a fraction of a CPU core.
- 800x600 and 1024x768 in a window or full screen, at any size (Wine shows only 320x240 in a window).
- An optional CRT filter: DOSBox Staging's VGA monitor shaders, for the look of a late-1990s PC monitor. It needs Vulkan graphics drivers.
- 1024x768 can be chosen in the game's options menu and with V in a mission; the dead "Update to latest version" button is hidden.
- Experimental: frame rates above 62.5 (`--fps`), the camera interpolated between the game's ticks.

Not tried yet: multiplayer, joysticks.

`SHA256SUMS-*.txt` holds the package's checksum. Licence: GPL-2.0-or-later; the package contains Unicorn (GPL-2.0, with the runner's speed patch, included), SDL3 (zlib), the Inter font (SIL Open Font License 1.1), DOSBox Staging's CRT shaders (MIT) and the LZMA SDK's decoder (public domain).
