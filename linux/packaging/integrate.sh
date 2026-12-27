#!/bin/sh
set -eu
case "${1-}" in
  "") exec "$(dirname "$0")/clashy" --integrate ;;
  --remove) exec "$(dirname "$0")/clashy" --unintegrate ;;
  *) echo "Usage: $0 [--remove]" >&2; exit 2 ;;
esac
