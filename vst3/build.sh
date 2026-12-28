#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
case "${ASTER_LOW_LATENCY:-1}" in
    0) suffix=-standard-latency ;;
    1) suffix= ;;
    *) echo "Use ASTER_LOW_LATENCY=0 or 1" >&2; exit 1 ;;
esac
case "$(uname -s)" in
Linux)
    arch=$(uname -m)
    case "$arch" in
        x86_64|aarch64) ;;
        *) echo "Grand Aster for Linux targets x86_64 and aarch64" >&2; exit 1 ;;
    esac
    case "${1:-}" in
        ''|--package) ;;
        *) echo "Usage: $0 [--package]" >&2; exit 1 ;;
    esac
    jobs=${CMAKE_BUILD_PARALLEL_LEVEL:-$(getconf _NPROCESSORS_ONLN)}
    sha256sum -c model.sha256 >/dev/null
    CARGO_TARGET_DIR="$PWD/build/linux-cargo" cargo build --locked --release -j "$jobs" \
        --manifest-path source/Cargo.toml
    cmake -P vst3/deps.cmake
    cmake -S vst3 -B build/vst-linux -DCMAKE_BUILD_TYPE=Release "-DASTER_LOW_LATENCY=${ASTER_LOW_LATENCY:-1}" -DSDK="$PWD/build/sdk"
    cmake --build build/vst-linux --parallel "$jobs" --target GrandAster aster-check validator
    bundle="$PWD/build/vst-linux/VST3/Release/GrandAster.vst3"
    test -f "$bundle/Contents/$arch-linux/GrandAster.so"
    build/vst-linux/aster-check "$bundle"
    build/vst-linux/bin/Release/validator "$bundle"
    if [ "${1:-}" = --package ]; then
        archive="$PWD/build/Grand-Aster-0.1.0-rc.8-Linux-$arch-VST3-preview$suffix.tar.gz"
        temporary=$(mktemp "$archive.XXXXXXXX")
        trap 'rm -f -- "$temporary"' EXIT
        set -- -C "$(dirname "$bundle")" "$(basename "$bundle")"
        if [ -z "$suffix" ]; then
            set -- "$@" -C "$PWD/docs" LATENCY.txt
        fi
        tar -czf "$temporary" "$@"
        mv "$temporary" "$archive"
        trap - EXIT
        sha256sum "$archive"
    fi
    exit
    ;;
Darwin) ;;
*) echo "Use vst3/build.ps1 on Windows" >&2; exit 1 ;;
esac
./build.sh
cmake -P vst3/deps.cmake
cmake -S vst3 -B build/vst -DCMAKE_BUILD_TYPE=Release "-DASTER_LOW_LATENCY=${ASTER_LOW_LATENCY:-1}" -DSDK="$PWD/build/sdk" \
  -DCMAKE_OSX_DEPLOYMENT_TARGET="${MACOSX_DEPLOYMENT_TARGET:-$(sw_vers -productVersion | cut -d. -f1).0}"
cmake --build build/vst -j8 --target GrandAster aster-check validator
bundle="$PWD/build/vst/VST3/Release/GrandAster.vst3"
codesign --force --sign - "$bundle"
codesign --verify --strict "$bundle"
build/vst/aster-check "$bundle"
build/vst/bin/Release/validator "$bundle"
