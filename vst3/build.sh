#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
./build.sh
cmake -P vst3/deps.cmake
cmake -S vst3 -B build/vst -DCMAKE_BUILD_TYPE=Release -DSDK="$PWD/build/sdk" \
  -DCMAKE_OSX_DEPLOYMENT_TARGET="${MACOSX_DEPLOYMENT_TARGET:-$(sw_vers -productVersion | cut -d. -f1).0}"
cmake --build build/vst -j8 --target GrandAster aster-check validator
bundle="$PWD/build/vst/VST3/Release/GrandAster.vst3"
codesign --force --sign - "$bundle"
codesign --verify --strict "$bundle"
build/vst/aster-check "$bundle"
build/vst/bin/Release/validator "$bundle"
