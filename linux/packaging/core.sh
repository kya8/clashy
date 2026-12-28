#!/usr/bin/env bash
set -euo pipefail
project=$(cd "$(dirname "$0")/../.." && pwd -P)
arch=${1:?expected amd64 or arm64}
case "$arch" in
  amd64) export GOAMD64=v1 ;;
  arm64) export GOARM64=v8.0 ;;
  *) exit 2 ;;
esac
out="$project/build/linux/$arch/core"
mkdir -p "$out"
cd "$project/third_party/mihomo"
tag=$(git describe --tags --exact-match --match 'v[0-9]*')
export GOWORK=off GOTOOLCHAIN=local GOOS=linux CGO_ENABLED=0 GOARCH="$arch"
stage="$project/build/linux/$arch/tun"
python3 "$project/scripts/prepare-mihomo.py" "$stage"
flags=(-mod=readonly -buildvcs=false -trimpath -tags with_gvisor
       "-modfile=$stage/go.mod" "-overlay=$stage/overlay.json")
go build "${flags[@]}" \
  -ldflags "-s -w -X github.com/metacubex/mihomo/constant.Version=$tag" \
  -o "$out/mihomo" .
cp LICENSE "$out/LICENSE.txt"
python3 "$project/scripts/mihomo-notices.py" "${flags[@]}" > "$out/Notices.txt"
