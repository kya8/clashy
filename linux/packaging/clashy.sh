#!/bin/sh
set -eu

launcher=$(readlink -f -- "$0")
root=${launcher%/*}
share="$root/share"

export GIO_EXTRA_MODULES="${GIO_EXTRA_MODULES:+$GIO_EXTRA_MODULES:}$root/lib/gio/modules"
export GDK_PIXBUF_MODULE_FILE="${GDK_PIXBUF_MODULE_FILE:-$share/loaders.cache}"
export XDG_DATA_DIRS="$share:${XDG_DATA_DIRS:-/usr/local/share:/usr/share}"

# Use the host's font and keyboard configuration.
export FONTCONFIG_PATH="${FONTCONFIG_PATH:-/etc/fonts}"
if [ -z "${XKB_CONFIG_ROOT:-}" ] && [ -f /usr/share/xkeyboard-config-2/rules/evdev ]; then
    export XKB_CONFIG_ROOT=/usr/share/xkeyboard-config-2
fi
if [ -z "${SSL_CERT_FILE:-}" ] && [ ! -f /etc/ssl/certs/ca-certificates.crt ]; then
    export SSL_CERT_FILE="$share/ca-certificates.crt"
fi

exec "$root/bin/clashy" "$@"
