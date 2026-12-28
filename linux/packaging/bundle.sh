#!/usr/bin/env bash
set -euo pipefail
project=$(cd "$(dirname "$0")/../.." && pwd -P)
prefix=${1:?expected runtime prefix}
build=${2:?expected CMake build directory}
arch=$(dpkg --print-architecture)
triplet=$(gcc -dumpmachine)
out="$project/build/linux/$arch"
archive="clashy-linux-$arch"
work=$(mktemp -d "$build/stage.XXXXXXXX")
trap 'rm -rf -- "$work"' EXIT
dest="$work/$archive"
lib="$dest/lib"
share="$dest/share"
schemas="$work/schemas"
mkdir -p "$lib/gio/modules" "$schemas" "$share/glib-2.0/schemas" "$share/icons" "$share/mime" "$dest/core"
cmake --install "$build" --prefix "$dest" --strip
install -m755 "$out/core/mihomo" "$dest/core/"
cp "$out"/core/*.txt "$dest/core/"
cp "$project/LICENSE" "$dest/"
cp -r "$prefix/licenses" "$share/"
cp "$project/third_party/libyaml/License" "$share/licenses/libyaml"
cp "$project/third_party/quickjs/LICENSE" "$share/licenses/quickjs"

# Copy the full dependency graph, including modules loaded after startup.
modules="/usr/lib/$triplet"
dconf="$modules/gio/modules/libdconfsettings.so"
pixbuf="$modules/gdk-pixbuf-2.0/2.10.0"
svg="$pixbuf/loaders/libpixbufloader-svg.so"
cp "$dconf" "$lib/gio/modules/"
cp "$svg" "$lib/"
sed -n '/libpixbufloader-svg\.so"/,/^$/p' "$pixbuf/loaders.cache" |
  sed '1s|".*/|"|' > "$share/loaders.cache"
test -s "$share/loaders.cache"
LD_LIBRARY_PATH="$prefix/lib" lddtree -l "$dest/bin/clashy" "$dconf" "$svg" > "$work/libs"
sort -u "$work/libs" > "$work/paths"
while read -r file; do
  case "${file##*/}" in
    clashy|libdconfsettings.so|libpixbufloader-svg.so) continue ;;
    ld-linux-*.so.*|libc.so.*|libm.so.*|libdl.so.*|libpthread.so.*|libresolv.so.*|librt.so.*) continue ;;
    libX*|libxcb*|libGLX*|libxkbcommon-x11*) echo "Unexpected X11 dependency $file" >&2; exit 1 ;;
  esac
  test -f "$file" || { echo "Unresolved library $file" >&2; exit 1; }
  cp -L "$file" "$lib/"
done < "$work/paths"
strip --strip-unneeded "$lib"/*.so*
LD_LIBRARY_PATH="$lib" "$prefix/bin/gio-querymodules" "$lib/gio/modules"
cp /usr/share/glib-2.0/schemas/{org.gnome.system.proxy.gschema.xml,org.gnome.desktop.enums.xml} "$schemas/"
cp "$prefix"/share/glib-2.0/schemas/*.xml "$schemas/"
LD_LIBRARY_PATH="$lib" "$prefix/bin/glib-compile-schemas" --strict \
  --targetdir="$share/glib-2.0/schemas" "$schemas"
cp /usr/share/mime/mime.cache "$share/mime/"
cp /etc/ssl/certs/ca-certificates.crt "$share/"
mkdir "$share/icons/Adwaita"
cp -r /usr/share/icons/Adwaita/{index.theme,scalable} "$share/icons/Adwaita/"
mkdir -p "$share/icons/hicolor/512x512/apps"
cp /usr/share/icons/hicolor/index.theme "$share/icons/hicolor/index.theme"
cp "$share/clashy.png" "$share/icons/hicolor/512x512/apps/io.github.kya8.Clashy.png"
python3 "$project/linux/packaging/audit.py" "$dest" "$work/paths"

test -x "$dest/clashy"
test -x "$dest/bin/clashy"
test -x "$dest/bin/clashy-tun"
cmp "$build/clashy-tun" "$dest/bin/clashy-tun"
test -s "$share/licenses/TunNotices.txt"
echo "Packaging $archive"
XZ_OPT="-T${CMAKE_BUILD_PARALLEL_LEVEL:-4} -3" tar -C "$work" -cJf "$out/$archive.tar.xz" "$archive"
du -h "$out/$archive.tar.xz"
