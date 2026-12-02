#!/bin/bash
# Runs JuceDAW. Builds it first (via build.sh) if the binary is missing.
#
#   ./run.sh                    start the DAW
#   ./run.sh song.jdaw          open a project
#   ./run.sh --selftest         any arguments are passed to the app
set -e
cd "$(dirname "$0")"

BUILD_DIR="${BUILD_DIR:-build}"
APP="$BUILD_DIR/JuceDAW_artefacts/Release/JuceDAW"

if [ ! -x "$APP" ]; then BUILD_DIR="$BUILD_DIR" ./build.sh; fi

exec "$APP" "$@"
