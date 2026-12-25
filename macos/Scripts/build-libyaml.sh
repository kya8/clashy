#!/bin/bash
set -euo pipefail

prefix=$1
arch=$2
src="$PWD/third_party/libyaml"

if command -v cmake >/dev/null; then
  cmake -S "$src" -B "$prefix/obj" -DCMAKE_INSTALL_PREFIX="$prefix" \
    -DCMAKE_BUILD_TYPE=Release -DCMAKE_OSX_ARCHITECTURES="$arch" \
    -DCMAKE_OSX_DEPLOYMENT_TARGET=27.0 -DBUILD_SHARED_LIBS=OFF -DBUILD_TESTING=OFF
  cmake --build "$prefix/obj" --config Release --target install --parallel
else
  # Use the same version definitions as libyaml's generated config.h.
  version=$(sed -En 's/^set \(YAML_VERSION_(MAJOR|MINOR|PATCH) ([0-9]+)\)$/\2/p' \
    "$src/CMakeLists.txt" | paste -sd . -)
  IFS=. read -r major minor patch <<< "$version"
  mkdir -p "$prefix/include" "$prefix/lib"
  objects=$(mktemp -d "$prefix/objects.XXXXXX")
  trap 'rm -rf "$objects"' EXIT
  cd "$objects"
  xcrun cc -c -O2 -DNDEBUG -arch "$arch" -mmacosx-version-min=27.0 \
    -I"$src/include" \
    -DYAML_DECLARE_STATIC -DYAML_VERSION_STRING="\"$version\"" \
    -DYAML_VERSION_MAJOR="$major" -DYAML_VERSION_MINOR="$minor" \
    -DYAML_VERSION_PATCH="$patch" "$src"/src/*.c
  xcrun libtool -static -o "$prefix/lib/libyaml.a" ./*.o
  cp "$src/include/yaml.h" "$prefix/include/"
fi
