#!/bin/sh
set -eu
PATH=/usr/bin:/bin:/usr/sbin:/sbin
export PATH
umask 077

label=io.kya8.clashy.proxy-helper
tools=/Library/PrivilegedHelperTools
executable="$tools/$label"
state="$tools/$label.state"
plist="/Library/LaunchDaemons/$label.plist"
service="system/$label"

fail() { printf '%s\n' "$*" >&2; exit 1; }

# Arguments are supplied by Clashy before macOS elevates this process.
[ "$#" -eq 4 ] || fail "Manage the helper from Clashy’s System Proxy settings."
action=$1
user_id=$2
app=$3
requirement=$4
case "$action" in
    install|update|remove) ;;
    *) fail "Invalid helper operation." ;;
esac
[ "$(/usr/bin/id -u)" -eq 0 ] || fail "Administrator authorization is required."
case "$user_id" in
    ''|*[!0-9]*|0*) fail "Invalid Clashy user ID." ;;
esac
[ "$user_id" -lt 4294967295 ] || fail "Invalid Clashy user ID."

check_directory() {
    [ -d "$1" ] && [ ! -L "$1" ] && [ "$(stat -f '%u:%g:%Lp' "$1")" = "$2" ]
}

check_file() {
    [ ! -L "$1" ] && { [ ! -e "$1" ] || { [ -f "$1" ] && [ "$(stat -f '%u:%g:%Lp' "$1")" = "$2" ]; }; }
}

if [ ! -e "$tools" ] && [ ! -L "$tools" ]; then
    mkdir -m 755 "$tools"
    chown root:wheel "$tools"
fi
check_directory "$tools" 0:0:755 || fail "Unexpected permissions on $tools."
check_directory /Library/LaunchDaemons 0:0:755 || fail "Unexpected permissions on /Library/LaunchDaemons."
check_file "$executable" 0:0:755 || fail "Unexpected permissions on the installed proxy helper."
check_file "$plist" 0:0:644 || fail "Unexpected permissions on the installed proxy helper plist."

lock="$tools/.$label.lock"
mkdir "$lock" 2>/dev/null || fail "Another Clashy proxy helper installation is in progress."
stage="$lock"
stopped=no
replacing=no
finished=no
cleanup() {
    result=$?
    trap - EXIT
    if [ "$finished" = no ]; then
        if [ "$replacing" = yes ]; then
            rm -f "$executable" "$plist"
            if [ -f "$stage/old-helper" ]; then mv -f "$stage/old-helper" "$executable"; fi
            if [ -f "$stage/old.plist" ]; then mv -f "$stage/old.plist" "$plist"; fi
        fi
        if [ "$stopped" = yes ] && [ -f "$plist" ]; then
            launchctl bootstrap system "$plist" || printf 'Could not restart the previous helper.\n' >&2
        fi
    fi
    rm -f "$stage/helper" "$stage/service.plist" "$stage/old-helper" "$stage/old.plist"
    rmdir "$lock"
    exit "$result"
}
trap cleanup EXIT
trap 'exit 1' HUP INT TERM

if [ -e "$state" ] || [ -L "$state" ]; then
    check_directory "$state" 0:0:700 || fail "Unexpected permissions on the proxy recovery directory."
fi
if [ "$action" != remove ]; then
    install -o root -g wheel -m 755 "$app/Contents/Helpers/$label" "$stage/helper"
    # Only execute the staged, root-owned copy after checking its identity.
    /usr/bin/codesign --verify --strict -R="$requirement" "$stage/helper"
    "$stage/helper" --verify-app "$app"
    cat > "$stage/service.plist" <<PLIST
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "https://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0">
<dict>
    <key>Label</key>
    <string>$label</string>
    <key>ProgramArguments</key>
    <array>
        <string>$executable</string>
        <string>$user_id</string>
    </array>
    <key>MachServices</key>
    <dict>
        <key>$label.settings</key>
        <true/>
    </dict>
</dict>
</plist>
PLIST
    chmod 644 "$stage/service.plist"
    chown root:wheel "$stage/service.plist"
    plutil -lint "$stage/service.plist" >/dev/null
fi

# Never invoke the old helper. It may restore its journal on startup.
if [ -f "$executable" ]; then cp -p "$executable" "$stage/old-helper"; fi
if [ -f "$plist" ]; then cp -p "$plist" "$stage/old.plist"; fi
if launchctl print "$service" >/dev/null 2>&1; then
    launchctl bootout "$service"
    stopped=yes
fi
replacing=yes

if [ "$action" = remove ]; then
    rm -f "$executable" "$plist"
else
    mv -f "$stage/helper" "$executable"
    mv -f "$stage/service.plist" "$plist"
    launchctl bootstrap system "$plist"
fi
finished=yes

# Discard only known legacy recovery files, without touching network settings.
if [ -d "$state" ]; then
    rm -f "$state/system-proxy.plist" "$state/system-proxy.plist.kept"
    rmdir "$state"
fi
