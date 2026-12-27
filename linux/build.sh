#!/usr/bin/env bash
set -euo pipefail
root=$(cd "$(dirname "$0")/.." && pwd -P)
cd "$root"
case "$(uname -m)" in
  x86_64) arch=amd64 ;;
  aarch64) arch=arm64 ;;
  *) echo "Unsupported Linux architecture" >&2; exit 1 ;;
esac
out="$root/build/linux/$arch"
prefix=${CLASHY_RUNTIME:-"$out/runtime"}
build="$out/app"
export CMAKE_BUILD_PARALLEL_LEVEL=${CMAKE_BUILD_PARALLEL_LEVEL:-4}

linux/packaging/core.sh "$arch"
if [[ ${CLASHY_RUNTIME_CACHED:-false} != true ]]; then
  linux/packaging/runtime.sh "$prefix"
fi
export PATH="$prefix/bin:$PATH"
export PKG_CONFIG_PATH="$prefix/lib/pkgconfig:$prefix/share/pkgconfig"
revision=$(git describe --always --dirty --match 'v[0-9]*.[0-9]*.[0-9]*')
commit_date=$(TZ=UTC git log -1 --format=%cd --date=format-local:%Y-%m-%d)
cmake -S linux -B "$build" -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DCLASHY_REVISION="$revision · $commit_date" \
  -DCMAKE_C_COMPILER=clang-22 -DCMAKE_CXX_COMPILER=clang++-22 -DCMAKE_CXX_FLAGS=-stdlib=libc++
LD_LIBRARY_PATH="$prefix/lib" cmake --build "$build"
linux/packaging/bundle.sh "$prefix" "$build"
