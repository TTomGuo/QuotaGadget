#!/bin/sh
set -eu

fail() { printf '%s\n' "$*" >&2; exit 1; }

cleanup() {
    if [ "$mounted" = 1 ]; then
        hdiutil detach "$tmp/mnt" >/dev/null ||
            hdiutil detach "$tmp/mnt" -force >/dev/null || return 1
    fi
    rm -rf "$tmp"
}

main() {
    [ "$(uname -s)" = Darwin ] || fail 'QuotaGadget requires macOS 13 or newer.'
    version=$(sw_vers -productVersion)
    [ "${version%%.*}" -ge 13 ] || fail 'QuotaGadget requires macOS 13 or newer.'

    RELEASE_BASE="${QUOTAGADGET_RELEASE_BASE:-https://github.com/TTomGuo/QuotaGadget/releases/latest/download}"
    tmp=$(mktemp -d)
    mounted=0
    trap cleanup 0
    trap 'exit 129' HUP
    trap 'exit 130' INT
    trap 'exit 143' TERM
    for asset in QuotaGadget.dmg SHA256SUMS.txt; do
        case "$RELEASE_BASE" in
            http://*|https://*) curl -fsSL "${RELEASE_BASE%/}/$asset" -o "$tmp/$asset" ;;
            *) cp "$RELEASE_BASE/$asset" "$tmp/$asset" ;;
        esac
    done
    expected=$(awk '
        { sub(/\r$/, "") }
        NF == 2 && ($2 == "QuotaGadget.dmg" || $2 == "*QuotaGadget.dmg") &&
            length($1) == 64 && $1 !~ /[^0-9a-fA-F]/ { hash = tolower($1); count++ }
        END { if (count != 1) exit 1; print hash }
    ' "$tmp/SHA256SUMS.txt") || fail 'Expected one SHA-256 entry for QuotaGadget.dmg.'
    digest=$(shasum -a 256 "$tmp/QuotaGadget.dmg")
    actual=$(printf '%s\n' "$digest" | awk '{print tolower($1)}')
    [ "$actual" = "$expected" ] || fail 'SHA-256 mismatch for QuotaGadget.dmg.'

    mkdir -p "$tmp/mnt"
    hdiutil attach "$tmp/QuotaGadget.dmg" -nobrowse -readonly -mountpoint "$tmp/mnt" >/dev/null
    mounted=1
    codesign --verify --deep --strict "$tmp/mnt/QuotaGadget.app"

    install_dir=${QUOTAGADGET_INSTALL_DIR:-}
    if [ -z "$install_dir" ]; then
        if [ -w /Applications ]; then install_dir=/Applications; else install_dir="$HOME/Applications"; fi
    fi
    if [ "${QUOTAGADGET_NO_LAUNCH:-0}" != 1 ]; then
        uid=$(id -u)
        if pgrep -U "$uid" -x QuotaGadget >/dev/null; then
            osascript -e 'tell application id "io.github.TTomGuo.QuotaGadget" to quit' >/dev/null 2>&1 || true
            pkill -U "$uid" -x QuotaGadget 2>/dev/null || true
        fi
    fi
    mkdir -p "$install_dir"
    app="$install_dir/QuotaGadget.app"
    rm -rf "$app" && ditto "$tmp/mnt/QuotaGadget.app" "$app" || fail 'Could not replace QuotaGadget.app.'
    xattr -dr com.apple.quarantine "$app" 2>/dev/null || true
    hdiutil detach "$tmp/mnt" >/dev/null
    mounted=0
    if [ "${QUOTAGADGET_NO_LAUNCH:-0}" != 1 ]; then open "$app"; fi
    printf 'Installed QuotaGadget to %s\n' "$app"
}

main
