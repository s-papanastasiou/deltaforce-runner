#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Speed and correctness runs of the runner without a person: the same
# scripted walk every time (splash clicked away, soldier screen -> first
# mission -> hold Up from 15 s to 45 s, towards the first base), offscreen,
# no sound. (Until 2026-12-08 the walk waited out the splash and stood in
# the mission: Up 45-75 s, exit 76 s; numbers from then are not comparable.)
#
#   tools/bench.sh fps  [label]          frames/s, mean of the last 8 perf lines (1024x768)
#   tools/bench.sh cpu  [label]          CPU seconds of the run (800x600): steadier than frames/s
#   tools/bench.sh instr [label]         instructions executed in user mode (perf stat, 800x600):
#                                        hardly changes with other load on the machine (CPU
#                                        seconds vary by 2-4 s), so the one to compare builds with
#   tools/bench.sh prof [label]          perf samples 20-40 s, top host symbols (1024x768)
#   tools/bench.sh verify NAMES [label]  DF_VERIFY=3 on the given natives (comma list), report
#
# Environment: BIN (runner, default build/df-runner), RES (game_res 0-5),
# REN (renderer: 1 32-bit, 0 8-bit), EXTRA (more VAR=value for the runner),
# OUT (logs and perf data, default ${TMPDIR:-/tmp}/df-bench), N (prof lines).
# Compare builds with BIN=other/df-runner; perf report/annotate the saved
# $OUT/LABEL.data for details.
#
# df.cfg (game_res, renderer) is changed for the run and restored after,
# also on Ctrl+C.
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$ROOT"
BIN=${BIN:-build/df-runner}
OUT=${OUT:-${TMPDIR:-/tmp}/df-bench}
mkdir -p "$OUT"
CFG=${DF_CFG:-$HOME/.local/share/df-runner/drive-c/DF/df.cfg}
# Each screen is up within a second of the click before it; the mission
# within ~3 s of Start (about 12 s): a second or more to spare each step.
WALK="2.5:click:320,240;4.5:click:318,439;6:click:320,142;7.5:click:318,439;9:click:318,439;15:down:Up;45:up:Up"
END=46

mode=${1:-}
[ -n "$mode" ] || { sed -n '3,22p' "$0"; exit 1; }
shift

[ -f "$CFG" ] || { echo "no $CFG: run the game once first" >&2; exit 1; }
BACKUP="$OUT/df.cfg.saved"
cp "$CFG" "$BACKUP"
trap 'cp "$BACKUP" "$CFG"' EXIT

set_cfg() {  # set_cfg game_res renderer
    sed -i "s/^game_res .*/game_res         = $1/;s/^renderer .*/renderer         = $2/" "$CFG"
}

run() {  # run log input exit_after [VAR=value..]
    local log=$1 input=$2 after=$3
    shift 3
    env SDL_VIDEO_DRIVER=offscreen SDL_AUDIO_DRIVER=dummy DF_PERF=1 ${EXTRA:-} "$@" \
        DF_INPUT="$input" DF_EXIT_AFTER="$after" timeout -s KILL 900 "$BIN" > "$log" 2>&1 || true
}

case "$mode" in
fps)
    label=${1:-fps}
    set_cfg "${RES:-5}" "${REN:-1}"
    run "$OUT/$label.log" "$WALK" $END
    grep -a "perf: [0-9]" "$OUT/$label.log" | tail -8 |
        awk -v l="$label" '{s+=$3; v=v $3 " "} END {printf "%-10s %s| mean %.1f frames/s\n", l, v, s/NR}'
    ;;
cpu)
    label=${1:-cpu}
    set_cfg "${RES:-4}" "${REN:-1}"
    /usr/bin/time -f "%U %S" -o "$OUT/$label.time" \
        env SDL_VIDEO_DRIVER=offscreen SDL_AUDIO_DRIVER=dummy DF_PERF=1 ${EXTRA:-} \
        DF_INPUT="$WALK" DF_EXIT_AFTER=$END timeout -s KILL 900 "$BIN" > "$OUT/$label.log" 2>&1 || true
    fps=$(grep -a "perf: [0-9]" "$OUT/$label.log" | tail -12 | awk '{s+=$3} END {printf "%.1f", s/NR}')
    awk -v f="$fps" -v l="$label" '{printf "%-10s cpu %.1f s  (frames/s, last 24 s: %s)\n", l, $1+$2, f}' "$OUT/$label.time"
    ;;
instr)
    label=${1:-instr}
    command -v perf >/dev/null || { echo "needs perf" >&2; exit 1; }
    set_cfg "${RES:-4}" "${REN:-1}"
    env SDL_VIDEO_DRIVER=offscreen SDL_AUDIO_DRIVER=dummy DF_PERF=1 ${EXTRA:-} \
        DF_INPUT="$WALK" DF_EXIT_AFTER=$END timeout -s KILL 900 \
        perf stat -e instructions:u,task-clock -x, -o "$OUT/$label.stat" -- "$BIN" > "$OUT/$label.log" 2>&1 || true
    fps=$(grep -a "perf: [0-9]" "$OUT/$label.log" | tail -12 | awk '{s+=$3} END {printf "%.1f", s/NR}')
    awk -F, -v f="$fps" -v l="$label" '/instructions/ {i=$1} /task-clock/ {c=$1}
        END {printf "%-10s %.2fG instructions  cpu %.1f s  (frames/s, last 24 s: %s)\n", l, i/1e9, c/1000, f}' \
        "$OUT/$label.stat"
    # The walk does the same work only at the frame cap.
    awk -v f="$fps" 'BEGIN {exit !(f < 62)}' && echo "$label: below the frame cap: not comparable" >&2
    ;;
prof)
    label=${1:-prof}
    command -v perf >/dev/null || { echo "needs perf" >&2; exit 1; }
    set_cfg "${RES:-5}" "${REN:-1}"
    run "$OUT/$label.log" "$WALK" $END &
    sleep 20
    pid=$(pgrep -nx df-runner) || { echo "the runner is not running" >&2; exit 1; }
    perf record -F 2000 -p "$pid" -o "$OUT/$label.data" -- sleep 20 >/dev/null 2>&1 || true
    wait
    perf report -i "$OUT/$label.data" --no-children --sort symbol -F overhead,sample,sym 2>/dev/null |
        grep -v '^#' | grep -v '^$' | head -"${N:-10}" | cut -c1-120
    echo "(perf report/annotate -i $OUT/$label.data)"
    ;;
verify)
    names=${1:?which natives (comma list, e.g. terrain_tiled32,terrain_flat32)}
    label=${2:-verify}
    set_cfg "${RES:-4}" "${REN:-1}"
    run "$OUT/$label.log" "$WALK" 85 DF_VERIFY=3 DF_VERIFY_ONLY="$names"
    if grep -a -i -q "differ\|fatal" "$OUT/$label.log"; then
        grep -a -i "differ\|fatal" "$OUT/$label.log" | head -5
        echo "$label: DIFFERENT (see $OUT/$label.log)"
        exit 1
    fi
    counts=$(grep -a "^\[df\] verify " "$OUT/$label.log" | awk '{print $3, $4}' |
        awk -F: '{if ($2+0 > n[$1]) n[$1] = $2+0} END {for (k in n) printf "%s %d calls  ", k, n[k]}' || true)
    if [ -z "$counts" ]; then
        echo "$label: nothing verified: names are those in DF_NATIVE(addr, name), e.g. sky_row, span_tex8" >&2
        exit 1
    fi
    echo "$counts"
    echo "$label: identical"
    ;;
*)
    sed -n '3,22p' "$0"
    exit 1
    ;;
esac
