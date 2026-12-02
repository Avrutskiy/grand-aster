#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
exec ./build/check "$PWD/build/GrandAster.component/Contents/MacOS/GrandAster" "$@"
