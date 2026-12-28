#!/usr/bin/env bash
set -euo pipefail
out=$1
cd "$(dirname "$0")/../helper"
export GOWORK=off GOTOOLCHAIN=local CGO_ENABLED=0
flags=(-mod=readonly -buildvcs=false -trimpath)
go build "${flags[@]}" -ldflags '-s -w' -o "$out/clashy-tun" .
python3 ../../scripts/mihomo-notices.py "${flags[@]}" > "$out/TunNotices.txt"
hash=$(sha256sum "$out/clashy-tun" | cut -d ' ' -f1)
printf '#define CLASHY_TUN_HASH "%s"\n' "$hash" > "$out/tun_hash.hpp"
