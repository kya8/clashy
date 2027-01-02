# Executed by pkexec from the app's embedded resources. The helper is supplied
# on stdin. Never run privileged code or load libraries from the portable tree.
set -eu
PATH=/usr/bin:/bin:/usr/sbin:/sbin
export PATH
umask 022
name=io.github.kya8.Clashy.Tun
helper=/usr/local/libexec/clashy-tun
service=/usr/share/dbus-1/system-services/$name.service
policy=/etc/dbus-1/system.d/$name.conf
fail() { printf '%s\n' "$*" >&2; exit 1; }
case "${PKEXEC_UID:-}" in ''|*[!0-9]*|0*) fail "Missing installer account." ;; esac
[ "$(id -u)" = 0 ] || fail "Administrator authorization is required."
exec 9>/run/clashy-tun.lock
flock -n 9 || fail "Stop TUN before changing the helper."
case "$1" in
    install)
        version=${3%%" · "*}
        case "$version" in ''|*[[:cntrl:]]*) fail "Invalid TUN helper version." ;; esac
        for dir in /usr/local /usr/local/libexec; do
            if [ ! -e "$dir" ]; then mkdir "$dir"; fi
            [ ! -L "$dir" ] && [ "$(stat -c %u "$dir")" = 0 ] &&
                [ -z "$(find "$dir" -maxdepth 0 -perm /022)" ] ||
                fail "Insecure helper directory: $dir"
        done
        tmp=$(mktemp "$helper.XXXXXXXX")
        trap 'rm -f "$tmp" "$service.new" "$policy.new"' EXIT
        cat > "$tmp"
        [ "$(sha256sum "$tmp" | cut -d " " -f 1)" = "$2" ] || fail "The helper does not match this build."
        chmod 755 "$tmp"
        cat > "$policy.new" <<POLICY
<busconfig>
  <policy user="root">
    <allow own="$name"/>
    <allow send_destination="$name" send_interface="$name" send_member="Stop" max_fds="0"/>
  </policy>
  <policy user="$PKEXEC_UID"><allow send_destination="$name" send_interface="$name" max_fds="0"/></policy>
</busconfig>
POLICY
        cat > "$service.new" <<SERVICE
[D-BUS Service]
Name=$name
Exec=$helper $PKEXEC_UID
User=root
X-Clashy-Version=$version
SERVICE
        mv -fT "$tmp" "$helper"
        mv -fT "$policy.new" "$policy"
        mv -fT "$service.new" "$service"
        if command -v restorecon >/dev/null; then restorecon "$helper" "$policy" "$service"; fi
        ;;
    remove)
        # A crashed service may have left policy rules behind. The lock
        # excludes active sessions while Stop replays the cleanup journal.
        if [ -e /run/clashy-tun.rules ]; then
            gdbus call --system --dest "$name" --object-path /io/github/kya8/Clashy/Tun \
                --method "$name.Stop" >/dev/null &&
                [ ! -e /run/clashy-tun.rules ] ||
                fail "Could not clean up TUN rules. The helper is still installed."
        fi
        rm -f "$service" "$policy" "$helper"
        ;;
    *) fail "Invalid helper operation." ;;
esac
gdbus call --system --dest org.freedesktop.DBus --object-path /org/freedesktop/DBus \
    --method org.freedesktop.DBus.ReloadConfig >/dev/null
