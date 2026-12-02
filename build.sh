#!/bin/bash
# Builds JuceDAW (Release). Configures the build directory first if needed.
#
#   ./build.sh                 build into ./build
#   BUILD_DIR=out ./build.sh   build somewhere else
#   ./build.sh -DFOO=ON        extra arguments are passed to the CMake configure step
set -e
cd "$(dirname "$0")"

BUILD_DIR="${BUILD_DIR:-build}"

if [ ! -f "$BUILD_DIR/CMakeCache.txt" ] || [ $# -gt 0 ]; then
    echo "Configuring $BUILD_DIR..."
    cmake -S . -B "$BUILD_DIR" -DCMAKE_BUILD_TYPE=Release "$@"
fi

echo "Building JuceDAW..."
cmake --build "$BUILD_DIR" --config Release -j"$(nproc)"
echo "Built: $BUILD_DIR/JuceDAW_artefacts/Release/JuceDAW"
