#!/usr/bin/env bash
# Records docs/media/demo.mp4 + demo.gif: a scripted session (search as you type, filters,
# browse, rename, undo) on a private X server with a generated demo home folder.
#   scripts/record-demo.sh [build/burrow]
# Needs: Xvfb, xdotool, ffmpeg.
set -euo pipefail
cd "$(dirname "$0")/.."
BIN=$(readlink -f "${1:-build/burrow}")
OUT=$PWD/docs/media
mkdir -p "$OUT"
WORK=$(mktemp -d)
trap 'kill $(jobs -p) 2>/dev/null || true; "$BIN" stop >/dev/null 2>&1 || true' EXIT

# Demo home: the self-test builds it (same files as the README screenshots), plus some bulk so
# the index has something to chew on.
BURROW_SELFTEST="$WORK/shots" BURROW_SELFTEST_ONLY=none xvfb-run -a "$BIN" >/dev/null 2>&1 || true
H="$WORK/shots/demo-root/home/sam"
for i in $(seq 1 40); do mkdir -p "$H/Workspace/archive/project-$i/src"; for j in $(seq 1 25); do : > "$H/Workspace/archive/project-$i/src/module_$j.cpp"; done; done
for i in $(seq 1 30); do : > "$H/Documents/Invoices/invoice-2025-$(printf %02d $((i % 12 + 1)))-$i.pdf"; done

export HOME="$H" XDG_CONFIG_HOME="$H/.config" XDG_DATA_HOME="$H/.local/share" XDG_CACHE_HOME="$H/.cache"
export XDG_RUNTIME_DIR="$WORK/run" DISPLAY=:93 BURROW_SIZE=1280x780 TERMINAL=true
mkdir -p "$XDG_RUNTIME_DIR" && chmod 700 "$XDG_RUNTIME_DIR"
mkdir -p "$H/.config/burrow" && echo "root = $H" > "$H/.config/burrow/index.conf"
printf 'theme = dark\naccent = amber\nshow_preview = true\n' > "$H/.config/burrow/settings.conf"
unset WAYLAND_DISPLAY

Xvfb :93 -screen 0 1280x780x24 -nolisten tcp >/dev/null 2>&1 &
sleep 1
"$BIN" daemon >/dev/null 2>&1
sleep 1
"$BIN" "$H" >/dev/null 2>&1 &
sleep 2.5
# No window manager on Xvfb: put the window at the top-left corner and give it the keyboard.
WID=$(xdotool search --name '^Burrow$' | head -1)
xdotool windowmove "$WID" 0 0 windowfocus "$WID"
sleep 0.5
xdotool mousemove 900 700 click 1

ffmpeg -loglevel error -y -f x11grab -framerate 30 -video_size 1280x780 -i :93 -c:v libx264 -preset veryfast -crf 20 -pix_fmt yuv420p "$WORK/raw.mp4" &
FF=$!
sleep 0.8
k() { xdotool key --clearmodifiers "$@"; }
t() { xdotool type --delay 110 "$1"; }
pause() { sleep "${1:-0.8}"; }

# 1. Browse: jump to Documents by typing, open it, go back.
t "doc"; pause 0.6; k Return; pause 1.4
k alt+Left; pause 1
# 2. Search everything as you type.
k ctrl+f; pause 0.4; t "invoice"; pause 1.6
# 3. Filter: only this year's PDFs.
t " ext:pdf dm:year"; pause 1.8
k ctrl+a; t "module_7"; pause 1.6
k Escape; k Escape; pause 1
# 4. Views: icons, then back to details.
k ctrl+2; pause 1.3; k ctrl+1; pause 0.8
# 5. Rename with F2 (the name is selected, the extension is kept), then undo.
t "budg"; pause 0.6; k F2; pause 0.5; t "budget-2027"; pause 0.4; k Return; pause 1.4
k ctrl+z; pause 1.4
# 6. Split view.
k F3; pause 1.5; k F3; pause 0.8
kill -INT $FF; wait $FF || true

ffmpeg -loglevel error -y -i "$WORK/raw.mp4" -c copy -movflags +faststart "$OUT/demo.mp4"
ffmpeg -loglevel error -y -i "$WORK/raw.mp4" -vf "fps=12,scale=960:-1:flags=lanczos,split[a][b];[a]palettegen=max_colors=96[p];[b][p]paletteuse=dither=bayer:bayer_scale=4" "$OUT/demo.gif"
ls -la "$OUT"/demo.*
