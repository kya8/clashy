#!/bin/bash
set -euo pipefail
umask 022

usage() {
    cat <<EOF
Usage: $0 [debug|release]                        Build an ad hoc app (default debug)
       $0 unsigned                               Archive an unsigned Release app
       $0 full SIGNING_IDENTITY [KEYCHAIN_PATH]  Sign and archive with the proxy helper
       $0 mihomo OUTPUT_DIR                      Prepare the pinned core in a new directory

Set MIHOMO_BINARY to the prepared executable for an additional full ZIP with
the core and its adjacent LICENSE.txt and Notices.txt.
Building the app requires CMake 3.21 or later. Set LIBYAML_PREFIX to use an
existing static libyaml installation.
EOF
}

usage_error() {
    usage >&2
    exit 2
}

project=$(CDPATH='' cd -- "$(dirname -- "$0")" && pwd -P)
arch=arm64

check_submodule() {
    local path="third_party/$1"
    if [[ ! -e "$project/$path/.git" ]] ||
        ! git -C "$project" diff --quiet --ignore-submodules=none -- "$path"; then
        echo "Expected a clean, pinned $path. Check local changes and run git submodule update --init -- $path" >&2
        exit 1
    fi
}

build_app() {
    local configuration=$1 derived=$2 libyaml_prefix=${LIBYAML_PREFIX:-}
    shift 2
    cd "$project"
    if [[ -z $libyaml_prefix || $mode == full ]]; then
        check_submodule libyaml
    fi
    if [[ -n $libyaml_prefix ]]; then
        libyaml_prefix=$(cd "$libyaml_prefix" && pwd -P)
        set -- "LIBYAML_PREFIX=$libyaml_prefix" "$@"
    fi
    xcodebuild -project macos/Clashy.xcodeproj -scheme Clashy -configuration "$configuration" \
        -derivedDataPath "$derived" -destination "platform=macOS,arch=$arch" \
        "ARCHS=$arch" "$@" build
    product="$derived/Build/Products/$configuration/clashy.app"
}

mode=${1-debug}
case "$mode" in
    -h|--help|help) usage; exit 0 ;;
    mihomo)
        (( $# == 2 )) || usage_error
        check_submodule mihomo
        exec "$project/macos/Scripts/prepare-mihomo.sh" "$2"
        ;;
    debug|release|unsigned)
        (( $# <= 1 )) || usage_error
        case "$mode" in
            debug) build_app Debug "$project/build/macos" ;;
            release) build_app Release "$project/build/macos" ;;
            unsigned)
                out="$project/build/macos/ci"
                build_app Release "$out" CODE_SIGNING_ALLOWED=NO CODE_SIGNING_REQUIRED=NO
                /usr/bin/ditto -c -k --keepParent "$product" "$out/clashy-macos-$arch-unsigned.zip"
                ;;
        esac
        printf '\nBuilt %s\n' "$product"
        exit 0
        ;;
    full)
        [[ -n ${2:-} && $2 != - && $# -le 3 ]] || usage_error
        ;;
    *) usage_error ;;
esac

signing=(--force --sign "$2" --options runtime --timestamp=none)
if (( $# == 3 )); then
    keychain=$3
    if [[ $keychain != /* ]]; then keychain="$PWD/$keychain"; fi
    signing+=(--keychain "$keychain")
fi

out="$project/build/macos/proxy-helper-release"
destination="$out/clashy.app"
mkdir -p "$out"
stage=$(mktemp -d "$out/.package.XXXXXX")
cleanup() {
    if [[ -e "$stage/previous.app" && ! -e "$destination" ]]; then
        mv "$stage/previous.app" "$destination" || return
    fi
    rm -rf "$stage"
}
trap cleanup EXIT

if [[ -n ${MIHOMO_BINARY:-} ]]; then
    mkdir "$stage/Core"
    /usr/bin/install -m 755 "$MIHOMO_BINARY" "$stage/Core/mihomo"
    core_dir=$(dirname -- "$MIHOMO_BINARY")
    /usr/bin/install -m 644 "$core_dir/LICENSE.txt" "$core_dir/Notices.txt" "$stage/Core/"
fi

build_app Release "$out/DerivedData" CLASHY_FULL_BUILD=YES DEPLOYMENT_POSTPROCESSING=YES
app="$stage/clashy.app"
identifier=io.kya8.clashy.proxy-helper
helper="$app/Contents/Helpers/$identifier"
/usr/bin/ditto "$product" "$app"
mkdir -p "$app/Contents/Helpers" "$app/Contents/Resources/ProxyHelper"
/usr/bin/install -m 644 third_party/libyaml/License "$app/Contents/Resources/libyaml-LICENSE.txt"
# Embed the version in the executable so Clashy can inspect an installed
# helper without launching it, even when its XPC protocol has changed.
info="$stage/Helper-Info.plist"
plutil -create xml1 "$info"
plutil -insert CFBundleIdentifier -string "$identifier" "$info"
for key in ClashyVersion ClashyMinimumHelperVersion ClashyLatestHelperVersion ClashyTunnelProtocol; do
    value=$(plutil -extract "$key" raw "$app/Contents/Info.plist")
    plutil -insert "$key" -string "$value" "$info"
done
xcrun swiftc -parse-as-library -swift-version 6 -O -target "$arch-apple-macos27.0" \
    -module-cache-path "$out/ModuleCache" \
    -Xlinker -sectcreate -Xlinker __TEXT -Xlinker __info_plist -Xlinker "$info" \
    macos/Clashy/Core/ClashyError.swift macos/Clashy/Core/ProxySettings.swift \
    -import-objc-header macos/ProxyHelper/Tunnel.h \
    macos/Clashy/Core/ProxyHelperProtocol.swift macos/ProxyHelper/*.swift -o "$helper"
xcrun strip -D "$helper"
/usr/bin/install -m 644 macos/ProxyHelper/manage.sh "$app/Contents/Resources/ProxyHelper/manage.sh"
chmod -R a+rX "$app"
/usr/bin/codesign "${signing[@]}" "$app/Contents/PlugIns/ClashyDockTile.docktileplugin"
/usr/bin/codesign "${signing[@]}" --identifier "$identifier" "$helper"

sign_and_archive() {
    /usr/bin/codesign "${signing[@]}" --entitlements macos/Support/Clashy.entitlements "$app"
    /usr/bin/codesign --verify --deep --strict "$app"
    "$helper" --verify-app "$app"
    /usr/bin/ditto -c -k --keepParent "$app" "$stage/$1"
}

# Slashes separate paths and gh treats # as an asset label separator.
version=$(plutil -extract ClashyVersion raw "$app/Contents/Info.plist")
archive="clashy-${version//[\/#]/-}-macos-$arch"
sign_and_archive "$archive.zip"
if [[ -d "$stage/Core" ]]; then
    mv "$stage/Core" "$app/Contents/Resources/Core"
    sign_and_archive "$archive-with-core.zip"
elif [[ -f "$out/$archive-with-core.zip" ]]; then
    mv "$out/$archive-with-core.zip" "$stage/previous-with-core.zip"
fi
if [[ -e "$destination" ]]; then mv "$destination" "$stage/previous.app"; fi
mv "$app" "$destination"
mv "$stage/$archive"*.zip "$out/"
printf '\nPackaged %s\n' "$destination"
