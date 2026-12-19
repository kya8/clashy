#!/bin/bash
# Sourced in the release step. The temporary keychain lives until that step exits.
set -euo pipefail
umask 077

: "${SIGNING_P12_BASE64:?Missing SIGNING_P12_BASE64 in the release environment}"
: "${SIGNING_P12_PASSWORD:?Missing SIGNING_P12_PASSWORD in the release environment}"
test "$(uname -m)" = arm64

work=$(mktemp -d "$RUNNER_TEMP/clashy-signing.XXXXXX")
keychain="$work/signing.keychain-db"
cleanup() {
  if [[ -f "$keychain" ]]; then
    security delete-keychain "$keychain"
  fi
  rm -rf "$work"
}
trap cleanup EXIT

printf '%s' "$SIGNING_P12_BASE64" | base64 -D > "$work/identity.p12"
unset SIGNING_P12_BASE64
password=$(openssl rand -hex 32)
security create-keychain -p "$password" "$keychain"
security set-keychain-settings -lut 3600 "$keychain"
security unlock-keychain -p "$password" "$keychain"
security import "$work/identity.p12" -f pkcs12 -k "$keychain" \
  -P "$SIGNING_P12_PASSWORD" -T /usr/bin/codesign
unset SIGNING_P12_PASSWORD
rm -f "$work/identity.p12"
security set-key-partition-list -S apple-tool:,apple: -s -k "$password" "$keychain" >/dev/null

# The valid-only list excludes self-signed identities on a fresh runner.
# A trusted identity can appear in both lists.
identity=$(security find-identity -p codesigning "$keychain" |
  awk '$1 ~ /^[0-9]+\)$/ { print $2 }' | sort -u)
if [[ ! "$identity" =~ ^[[:xdigit:]]{40}$ ]]; then
  echo "::error::The PKCS#12 file must contain one code-signing identity." >&2
  exit 1
fi
