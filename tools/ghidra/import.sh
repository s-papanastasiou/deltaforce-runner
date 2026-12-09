#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# (Re)create the Ghidra project from the original game executable.
#
#   tools/ghidra/import.sh [path/to/Df.exe]
#
# Writes extracted/Df.exe (tools/pe_fix.py: section sizes Ghidra can read) and
# imports it (a Win32 PE built with Watcom C/C++) into
# ghidra-project/DeltaForce.gpr with the Watcom compiler spec, runs Ghidra's
# auto-analysis, then DFRecoverCode.java (callbacks and switch tables found
# through the PE relocations). Refuses to overwrite an existing project (it
# holds hand-made annotations); delete ghidra-project/ yourself to start over.
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
GAME_DIR="${DF_GAME_DIR:-$HOME/Games/Heroic/Delta Force}"
EXE="${1:-$GAME_DIR/Df.exe}"
PROJ_DIR="$ROOT/ghidra-project"
PROJ_NAME="DeltaForce"

if [[ -e "$PROJ_DIR/$PROJ_NAME.gpr" ]]; then
    echo "Ghidra project already exists: $PROJ_DIR/$PROJ_NAME.gpr" >&2
    echo "Delete $PROJ_DIR to re-import from scratch." >&2
    exit 1
fi

mkdir -p "$PROJ_DIR" "$ROOT/extracted"
python3 -I "$ROOT/tools/pe_fix.py" "$EXE" "$ROOT/extracted/Df.exe"
"$ROOT/tools/ghidra.sh" --headless "$PROJ_DIR" "$PROJ_NAME" \
    -import "$ROOT/extracted/Df.exe" \
    -processor x86:LE:32:default -cspec watcom \
    -scriptPath "$ROOT/tools/ghidra/scripts" \
    -postScript DFRecoverCode.java \
    -max-cpu "$(nproc)" \
    -log "$PROJ_DIR/import.log" -scriptlog "$PROJ_DIR/script.log"
echo "Project ready: $PROJ_DIR/$PROJ_NAME.gpr  (open with tools/ghidra.sh)"
