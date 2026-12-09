// SPDX-License-Identifier: GPL-2.0-or-later
// df-runner: runs Delta Force's own Df.exe on Linux.
//
//   df-runner [--launcher] [settings options] [-- GAME ARGS]
//
// Without options (or with --launcher) the launcher window comes first
// (launcher.h); its settings are kept in ~/.local/share/df-runner/settings.ini.
// The options are in settings.h (--help lists them).
// Environment: DF_GAME_DIR (as --game-dir), DF_TRACE=1 (log every call into
// the Windows replacement), DF_COUNT=1 (count executed instructions); for
// scripted runs (DF_INPUT, DF_SHOTS, DF_EXIT_AFTER) there is no launcher.
#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <string>

#include "cpu.h"
#include "guest_memory.h"
#include "log.h"
#include "perf.h"
#include "game/native.h"
#include "game_locate.h"
#include "game_patches.h"
#include "launcher.h"
#include "settings.h"
#include "pe_image.h"
#include "win32/api.h"
#include "win32/files.h"
#include "win32/process.h"
#include "profile.h"

namespace {

void usage() {
    std::fprintf(stderr, "usage: df-runner [--launcher] [options] [-- GAME ARGS]\n%s"
                         "  --launcher           show the launcher (the default without options)\n",
                 df::settings_usage());
}

// Runs driven by a script (tests) skip the launcher.
bool scripted_run() {
    for (const char* v : {"DF_INPUT", "DF_SHOTS", "DF_EXIT_AFTER", "DF_CONTROL"})
        if (const char* e = std::getenv(v); e && *e) return true;
    return false;
}

}  // namespace

int main(int argc, char** argv) {
    using namespace df;
    // The launcher: started without options or with --launcher. Only then
    // are its saved settings used; options given with --launcher override them.
    bool want_launcher = argc == 1 && !scripted_run();
    for (int i = 1; i < argc && std::string(argv[i]) != "--"; ++i)
        if (std::string(argv[i]) == "--launcher") want_launcher = true;
    Settings st = want_launcher ? load_settings() : Settings{};
    // Older switches, still honoured: DF_MOUSE_SENS (factor), DF_VSYNC=1.
    if (const char* e = std::getenv("DF_MOUSE_SENS"); e && *e)
        st.mouse_sens = std::clamp(int(std::strtof(e, nullptr) * 100 + 0.5f), 10, 300);
    if (const char* e = std::getenv("DF_VSYNC"); e && *e == '1') st.vsync = true;

    std::string game_args;
    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i], error;
        if (parse_setting(argc, argv, i, st, error)) {
            if (!error.empty()) {
                std::fprintf(stderr, "df-runner: %s\n", error.c_str());
                return 2;
            }
        } else if (a == "--launcher") {
        } else if (a == "--") {
            for (++i; i < argc; ++i) game_args += (game_args.empty() ? "" : " ") + std::string(argv[i]);
        } else {
            usage();
            return a == "--help" || a == "-h" ? 0 : 2;
        }
    }
    if (const char* t = std::getenv("DF_TRACE"); t && *t == '1') g_trace = true;

    if (want_launcher) {
        switch (run_launcher(st)) {
        case LauncherResult::Quit: return 0;
        case LauncherResult::Launch: save_settings(st); break;
        case LauncherResult::NoWindow: break;  // as if run with the options
        }
        if (std::getenv("DF_LAUNCHER_SHOTS")) return 0;
    }
    set_settings(st);

    const std::string game_dir = locate_game_dir(st.game_dir);
    const std::string exe = game_exe_in(game_dir);
    if (exe.empty()) {
        if (game_dir.empty())
            DF_LOG("Delta Force not found: start df-runner without options for the launcher (it can install the "
                   "game from GOG's installer), or use --game-dir");
        else
            DF_LOG("Df.exe not found in %s (use --game-dir)", game_dir.c_str());
        return 1;
    }
    if (!guest_memory_init()) return 1;
    PeImage img;
    if (!pe_load(exe, img)) return 1;
    move_code_data(img);
    fix_game_bugs(img);
    {
        uint32_t code_lo = 0, code_hi = 0;
        for (const PeSection& sec : img.sections)
            if (sec.name == "AUTO") code_lo = sec.addr, code_hi = sec.addr + sec.size;
        game::native_install(code_lo, code_hi, img.image_base + img.image_size);
    }
    if (!win32::bind_imports(img)) return 1;
    win32::process_init(game_dir, img.image_base, game_args);
    win32::files_init(game_dir);
    if (!cpu_init()) return 1;

    // Initial stack as Windows leaves it: a return address (here: straight
    // into ExitProcess) with the exit code argument slot above it.
    Regs r;
    r.eip = img.entry;
    r.esp = mem::kStackTop - 16;
    guest_write<uint32_t>(r.esp, win32::thunk_for("KERNEL32.DLL", "ExitProcess"));
    guest_write<uint32_t>(r.esp + 4, 0);
    r.ebx = kPebAddr;
    r.eax = img.entry;

    auto t0 = std::chrono::steady_clock::now();
    int code = cpu_run(r);
    game::native_report();
    perf_report_emu_calls();
    double secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    if (uint64_t n = cpu_instructions())
        DF_LOG("%.3f s, %llu instructions (%.1f M/s)", secs, (unsigned long long)n, n / secs / 1e6);
    DF_LOG("game exited with code %d", code);
    profile_write();
    // Leave without running static destructors: the emulated game's objects
    // (surfaces, sound buffers) refer to each other in no safe order.
    std::fflush(nullptr);
    std::_Exit(code);
}
