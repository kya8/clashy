#!/bin/bash
set -euo pipefail

# Only annotated tags with a vX.Y.Z prefix qualify. Keep the full tag name.
tags=$(git for-each-ref --points-at="$GITHUB_SHA" \
  --format='%(objecttype) %(refname:strip=2)' refs/tags |
  awk '$1 == "tag" && $2 ~ /^v[0-9]+\.[0-9]+\.[0-9]+/ { print $2 }')

# Signing and publication must use the same annotated tag as the candidate.
if [[ -n ${TAG:-} ]]; then
  if [[ "$tags" != "$TAG" || "$(git rev-parse "refs/tags/$TAG")" != "$TAG_SHA" ]]; then
    echo "::error::The release tag changed during the build." >&2
    exit 1
  fi
fi

case "$tags" in
  '')
    echo "No annotated version tag on $GITHUB_SHA. Skipping release." >&2
    exit 0
    ;;
  *$'\n'*)
    echo "::error::Multiple annotated version tags on $GITHUB_SHA." >&2
    printf '%s\n' "$tags" >&2
    exit 1
    ;;
esac

if [[ "${GITHUB_EVENT_NAME:-}" == workflow_dispatch ]]; then
  tip=$(gh api "repos/$GITHUB_REPOSITORY/git/ref/heads/$GITHUB_REF_NAME" --jq '.object.sha')
  if [[ "$GITHUB_SHA" != "$tip" ]]; then
    echo "The $GITHUB_REF_NAME branch has moved. Skipping release." >&2
    exit 0
  fi
fi

# The single-release lookup by tag only returns published releases.
existing=$(gh api --paginate "repos/$GITHUB_REPOSITORY/releases?per_page=100" \
  --jq '.[].tag_name')
if grep -Fxq "$tags" <<< "$existing"; then
  echo "A release or draft already exists for $tags. Skipping release." >&2
  exit 0
fi

printf '%s\n' "$tags"
