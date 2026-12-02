#!/bin/bash
# Records the narrated, subtitled tutorial that rebuilds the demo track step by step.
#
#   tools/record_tutorial.sh [out.mp4] [path/to/JuceDAW]
#
# Needs ffmpeg (libx264) and, for the voice, Piper TTS:
#   python3 -m venv ~/piper && ~/piper/bin/pip install piper-tts
#   ~/piper/bin/python -m piper.download_voices --download-dir ~/piper en_US-lessac-high
# Point PIPER_PYTHON at that venv's python and PIPER_MODEL at the .onnx voice. Without them
# the video is still made, with subtitles but no narration.
# If Xvfb is available everything runs on a private 1920x1080 virtual display.
set -e
OUT="$(realpath -m "${1:-demo/JuceDAW-tutorial.mp4}")"
APP="$(realpath "${2:-build/JuceDAW_artefacts/Release/JuceDAW}")"
HERE="$(cd "$(dirname "$0")" && pwd)"
XVFB="${XVFB:-$(command -v Xvfb || true)}"
WORK="$(mktemp -d)"
trap 'rm -rf "$WORK"; [ -n "$XPID" ] && kill $XPID 2>/dev/null' EXIT
mkdir -p "$(dirname "$OUT")"

if [ -n "$XVFB" ]; then
    export DISPLAY=:${DEMO_DISPLAY:-88}
    "$XVFB" $DISPLAY -screen 0 1920x1080x24 -nolisten tcp > /dev/null 2>&1 &
    XPID=$!
    export WAYLAND_DISPLAY=
    sleep 1.5
fi

# 1. the narration lines, straight from the tutorial script in the app
"$APP" --tutorial-script "$WORK/lines.txt"

# 2. one voice clip per line
if [ -n "$PIPER_PYTHON" ] && [ -n "$PIPER_MODEL" ]; then
    "$PIPER_PYTHON" "$HERE/tts_lines.py" "$WORK/lines.txt" "$WORK/voice" "$PIPER_MODEL" "${PIPER_LENGTH_SCALE:-1.1}"
    export JUCEDAW_NARRATION_DIR="$WORK/voice"
else
    echo "PIPER_PYTHON / PIPER_MODEL not set: recording without narration (subtitles only)."
fi

# 3. record (the app mixes the narration in, ducks the music, writes subtitles)
"$APP" --tutorial "$OUT"
