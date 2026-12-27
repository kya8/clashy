#!/bin/bash
set -euo pipefail

# Xcode launched from Finder doesn't inherit the shell's PATH.
export PATH="$PATH:/opt/homebrew/bin:/usr/local/bin"
prefix=$LIBYAML_PREFIX
if [[ $prefix == "$CLASHY_SHARED_DIR" ]]; then prefix=; fi
cmake -S "$SRCROOT/../clashy" -B "$CLASHY_SHARED_DIR" \
    -DCMAKE_BUILD_TYPE="$CONFIGURATION" -DCMAKE_OSX_ARCHITECTURES="${ARCHS// /;}" \
    -DCMAKE_OSX_SYSROOT="$SDKROOT" -DCMAKE_OSX_DEPLOYMENT_TARGET="$MACOSX_DEPLOYMENT_TARGET" \
    -DLIBYAML_PREFIX="$prefix"
cmake --build "$CLASHY_SHARED_DIR" --target clashy_shared --parallel
