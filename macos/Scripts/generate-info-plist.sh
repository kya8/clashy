#!/bin/bash
set -euo pipefail

if [[ $CLASHY_FULL_BUILD == YES ]]; then
    build_type="Signed full build"
elif [[ $CODE_SIGNING_ALLOWED == NO ]]; then
    build_type="Unsigned build"
elif [[ $EXPANDED_CODE_SIGN_IDENTITY == - ]]; then
    build_type="Ad hoc build"
else
    build_type="Signed build"
fi
plutil -insert ClashyBuildType -string "$build_type" -o "$2" "$1"

version=Unknown
short_version=0.0.0
if [[ -e ../.git ]]; then
    commit_date=$(TZ=UTC git log -1 --format=%cd --date=format-local:%Y-%m-%d HEAD)
    plutil -insert ClashyCommitDate -string "$commit_date" "$2"

    shallow=$(git rev-parse --is-shallow-repository)
    if [[ $shallow == false || $CLASHY_FULL_BUILD == YES ]]; then
        version=$(git describe --always --match 'v[0-9]*.[0-9]*.[0-9]*')
        # macOS expects a numeric bundle version even for builds between tags.
        if [[ $version =~ ^v([0-9]+\.[0-9]+\.[0-9]+) ]]; then
            short_version=${BASH_REMATCH[1]}
        fi
    else
        version=g$(git rev-parse --short HEAD)
    fi
fi
plutil -insert ClashyVersion -string "$version" "$2"
plutil -insert CFBundleShortVersionString -string "$short_version" "$2"
