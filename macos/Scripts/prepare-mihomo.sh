#!/bin/bash
set -euo pipefail

project=$(CDPATH='' cd -- "$(dirname -- "$0")/../.." && pwd -P)
mkdir "$1"
out=$(cd "$1" && pwd -P)
cd "$project/third_party/mihomo"
tag=$(git describe --tags --exact-match --match 'v[0-9]*')

export GOWORK=off GOTOOLCHAIN=local CGO_ENABLED=0 GOOS=darwin GOARCH=arm64
flags=(-mod=readonly -buildvcs=false -trimpath -tags with_gvisor)
go build "${flags[@]}" \
  -ldflags "-s -w -X github.com/metacubex/mihomo/constant.Version=$tag" \
  -o "$out/mihomo" .
cp LICENSE "$out/LICENSE.txt"
python3 "$project/scripts/mihomo-notices.py" "${flags[@]}" > "$out/Notices.txt"
