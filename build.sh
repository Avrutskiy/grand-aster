#!/bin/sh
set -eu
cd "$(dirname "$0")"
[ "$(uname -sm)" = "Darwin arm64" ] || { echo "Apple Silicon macOS required" >&2; exit 1; }
shasum -a 256 -c model.sha256 >/dev/null
mkdir -p build/obj
export MACOSX_DEPLOYMENT_TARGET=${MACOSX_DEPLOYMENT_TARGET:-$(sw_vers -productVersion | cut -d. -f1).0}
# Use the Apple Silicon baseline, independent of the machine building the release.
export CARGO_ENCODED_RUSTFLAGS="$(printf '%s\037%s\037%s' \
    '-Ctarget-cpu=apple-m1' "--remap-path-prefix=$HOME=/build/home" \
    "--remap-path-prefix=$PWD=/build/grand-aster")"
cargo build --locked --release -j8 --manifest-path source/Cargo.toml
make -j8 -f plugin/build.mk
bundle=build/GrandAster.component
mkdir -p "$bundle/Contents/MacOS" "$bundle/Contents/Resources"
cp plugin/Info.plist "$bundle/Contents/"
cp assets/*.bin LICENSE THIRD_PARTY.txt CREDITS.md DEMOS.md "$bundle/Contents/Resources/"
cp vendor/apple/LICENSE.txt "$bundle/Contents/Resources/Apple-LICENSE.txt"
cp build/GrandAster "$bundle/Contents/MacOS/"
codesign --force --sign - "$bundle"
codesign --verify --strict "$bundle"
