#!/bin/bash
set -euo pipefail

if [[ $# -ne 1 || ! -f $1 ]]; then
    echo "Usage: $0 <Quassel Core DMG>" >&2
    exit 2
fi

scratch=$(mktemp -d "${TMPDIR:-/tmp}/quassel-core-dmg.XXXXXX")
mount_dir="$scratch/mount"
config_dir="$scratch/config"
log_file="$scratch/core.log"
core_pid=
mounted=false

cleanup() {
    local status=$?
    if [[ -n $core_pid ]]; then
        kill "$core_pid" 2>/dev/null || true
        for ((attempt = 0; attempt < 5; ++attempt)); do
            if ! kill -0 "$core_pid" 2>/dev/null; then
                break
            fi
            sleep 1
        done
        if kill -KILL "$core_pid" 2>/dev/null; then
            echo "Quassel Core did not stop after SIGTERM" >&2
            status=1
        fi
        wait "$core_pid" 2>/dev/null || true
    fi
    if $mounted && ! hdiutil detach "$mount_dir" -quiet; then
        echo "Could not detach $mount_dir" >&2
        exit 1
    fi
    rm -r "$scratch"
    exit "$status"
}
trap cleanup EXIT
trap 'exit 130' INT
trap 'exit 143' TERM

mkdir "$mount_dir" "$config_dir"
hdiutil verify "$1"
hdiutil attach "$1" -readonly -nobrowse -mountpoint "$mount_dir" -quiet
mounted=true

app="$mount_dir/Quassel Core.app"
codesign --verify --deep --strict --verbose=2 "$app"
bundle_id=$(/usr/libexec/PlistBuddy -c 'Print CFBundleIdentifier' "$app/Contents/Info.plist")
if [[ $bundle_id != org.quassel-irc.core ]]; then
    echo "Unexpected Quassel Core bundle identifier: $bundle_id" >&2
    exit 1
fi
core="$app/Contents/MacOS/Quassel Core"
env -i PATH=/usr/bin:/bin HOME="$scratch" CFFIXED_USER_HOME="$scratch" LC_ALL=en_US.UTF-8 \
    DB_BACKEND=SQLite AUTH_AUTHENTICATOR=Database \
    "$core" --configdir "$config_dir" --config-from-environment --norestore \
        --listen 127.0.0.1 --port 0 >"$log_file" 2>&1 &
core_pid=$!

for ((attempt = 0; attempt < 30; ++attempt)); do
    if ! kill -0 "$core_pid" 2>/dev/null; then
        break
    fi
    port=$(awk '/Listening for GUI clients on IPv4 127\.0\.0\.1 port [0-9]+/ {print $(NF - 4); exit}' "$log_file")
    if [[ $port =~ ^[1-9][0-9]*$ ]] && nc -z -G 1 127.0.0.1 "$port"; then
        echo "Quassel Core launched from the DMG and accepted a connection on 127.0.0.1:$port"
        exit 0
    fi
    sleep 1
done

cat "$log_file" >&2
echo "Quassel Core did not open its loopback listener" >&2
exit 1
