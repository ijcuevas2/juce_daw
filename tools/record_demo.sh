#!/bin/bash
# Records the scripted UI demo (an automated session that builds a track from scratch) to an MP4.
#
#   tools/record_demo.sh [out.mp4] [path/to/JuceDAW]
#
# Needs ffmpeg (with libx264) on PATH. If Xvfb is available the demo runs on a private
# 1920x1080 virtual display, so nothing appears on screen and no sound is played: the
# recorder pulls audio straight from the engine.
set -e
OUT="$(realpath -m "${1:-demo/JuceDAW-demo.mp4}")"
APP="$(realpath "${2:-build/JuceDAW_artefacts/Release/JuceDAW}")"
XVFB="${XVFB:-$(command -v Xvfb || true)}"
mkdir -p "$(dirname "$OUT")"

if [ -n "$XVFB" ]; then
    DISPLAY_NUM=:${DEMO_DISPLAY:-87}
    "$XVFB" $DISPLAY_NUM -screen 0 1920x1080x24 -nolisten tcp > /dev/null 2>&1 &
    XPID=$!
    trap 'kill $XPID 2>/dev/null' EXIT
    sleep 1.5
    DISPLAY=$DISPLAY_NUM WAYLAND_DISPLAY= "$APP" --demo "$OUT"
else
    echo "Xvfb not found: recording on the current display (the window will appear on screen)."
    "$APP" --demo "$OUT"
fi
