#!/bin/bash
# Builds JuceDAW, then starts it only if the build succeeded.
#
#   ./build_and_run.sh              build, then start the DAW
#   ./build_and_run.sh song.jdaw    build, then open a project
#   (arguments are passed to the app; BUILD_DIR is honoured like in build.sh)
set -e
cd "$(dirname "$0")"

./build.sh
exec ./run.sh "$@"
