#!/usr/bin/env bash
# Build in the glibc 2.35 environment. Nothing is installed on the host.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
prefix=${1:?pass an absolute installation prefix}
[[ $prefix == /* ]]
cache=${CLASHY_DOWNLOADS:-$prefix/distfiles}
mkdir -p "$cache" "$prefix/src" "$prefix/licenses"
export PATH="$prefix/bin:$PATH" LD_LIBRARY_PATH="$prefix/lib"
export PKG_CONFIG_PATH="$prefix/lib/pkgconfig:$prefix/share/pkgconfig"
export XDG_DATA_DIRS="$prefix/share:/usr/share"
jobs=${CMAKE_BUILD_PARALLEL_LEVEL:-4}

build() {
  meson setup out --reconfigure --prefix="$prefix" --libdir=lib --buildtype=release \
    --wrap-mode=nofallback -Dauto_features=disabled "$@"
  meson compile -C out -j "$jobs"
  meson install -C out --no-rebuild
}

while read -r digest url; do
  archive="$cache/${url##*/}"
  src="$prefix/src/${url##*/}"
  if [[ ! -f $archive ]]; then
    curl -fSL --retry 4 "$url" -o "$archive.part"
    mv "$archive.part" "$archive"
  fi
  echo "$digest  $archive" | sha256sum --check -
  [[ $src/installed -nt "$here/runtime.sh" ]] && continue
  mkdir -p "$src"
  cd "$src"
  tar -xf "$archive" --strip-components=1
  case "${url##*/}" in
    glib-*) build -Dtests=false -Dlibmount=enabled ;;
    wayland-protocols-*) build -Dtests=false ;;
    wayland-*) build -Dtests=false -Ddocumentation=false -Ddtd_validation=false ;;
    fontconfig-*)
      # The compiled search path is also the install path for fonts.conf.
      DESTDIR="$src/stage" build -Dbaseconfig-dir=/etc/fonts \
        -Dcache-build=disabled -Dxml-backend=expat
      cp -a "$src/stage$prefix"/{include,lib} "$prefix/"
      ;;
    cairo-*) build -Dfontconfig=enabled -Dfreetype=enabled -Dpng=enabled -Dzlib=enabled \
      -Dglib=enabled -Dxlib=disabled -Dxcb=disabled -Dxlib-xcb=disabled ;;
    harfbuzz-*) build -Dglib=enabled -Dgobject=enabled -Dfreetype=enabled -Dcairo=enabled ;;
    pango-*) build -Dfontconfig=enabled -Dfreetype=enabled -Dcairo=enabled \
      -Dxft=disabled -Dbuild-testsuite=false -Dbuild-examples=false ;;
    1.5.10.tar.gz) build -Dx11=false -Dglx=no -Degl=yes -Dtests=false ;;
    gtk-*) build -Dx11-backend=false -Dwayland-backend=true -Dbroadway-backend=false \
      -Dmedia-gstreamer=disabled -Dvulkan=disabled -Dbuild-tests=false -Dbuild-examples=false -Dbuild-testsuite=false -Dbuild-demos=false ;;
    libadwaita-*) build -Dtests=false -Dexamples=false -Dvapi=false ;;
    curl-*)
      ./configure --prefix="$prefix" --with-openssl --with-zlib --disable-static \
        --disable-ldap --disable-ldaps --disable-manual --disable-docs --disable-rtsp \
        --disable-ftp --disable-dict --disable-telnet --disable-tftp --disable-pop3 \
        --disable-smtp --disable-imap --disable-gopher --disable-mqtt --disable-smb \
        --without-libpsl --without-libidn2 --without-libssh2 --without-librtmp
      make -j"$jobs" && make install ;;
    *) exit 1 ;;
  esac
  mkdir -p "$prefix/licenses/${url##*/}"
  find . -maxdepth 1 -type f \( -iname 'COPYING*' -o -iname 'LICENSE*' -o -iname 'NOTICE*' \) \
    -exec cp {} "$prefix/licenses/${url##*/}/" \;
  touch installed
done < "$here/sources"
