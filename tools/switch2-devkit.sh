#!/usr/bin/env bash
# The devkit listed in tools/switch2-devkit.txt.
#
#   tools/switch2-devkit.sh check     compares the installed devkit with the list
#   tools/switch2-devkit.sh install   installs it (CI; needs devkitPro pacman and
#                                     sudo), then checks it
#
# install adds the [ounce] signing key (checking its fingerprint, as
# ounce-devkit's install.sh does) but not the [ounce] repository: the [ounce]
# packages come from their pinned files, checked against their SHA-256 and
# signature. The devkitPro packages are the newest ones devkitPro serves; the
# check fails when they are not the listed versions.
set -euo pipefail

list="$(dirname "$0")/switch2-devkit.txt"
ounce_url=https://pkg.ouncebrew.org
ounce_key=DFEAE7FA965D1E6C0D41D4D75DB9FDBFA4A4DE29

pacman=dkp-pacman
if ! command -v "$pacman" >/dev/null 2>&1; then
    pacman=/opt/devkitpro/pacman/bin/pacman
fi

# The list without comments: "name version [sha256]" per line.
entries() {
    sed -e 's/#.*//' -e '/^[[:space:]]*$/d' "$list"
}

check() {
    local name version hash installed failed=0
    while read -r name version hash; do
        installed=$("$pacman" -Q "$name" 2>/dev/null | cut -d' ' -f2 || true)
        if [ "$installed" = "$version" ]; then
            printf '  %-24s %s\n' "$name" "$version"
        else
            printf '  %-24s %s, but the list has %s\n' "$name" "${installed:-not installed}" "$version"
            failed=1
        fi
    done < <(entries)
    if [ "$failed" -ne 0 ]; then
        echo "The devkit is not the one in $list." >&2
        echo "Build and test with the new packages, then update the list." >&2
        return 1
    fi
    echo "The devkit matches $list."
}

install() {
    local work name version hash file dkp=()
    work=$(mktemp -d)
    trap 'rm -rf "$work"' EXIT

    echo "Adding the [ounce] signing key $ounce_key"
    curl -fsSL -o "$work/ounce.gpg" "$ounce_url/ounce.gpg"
    sudo "${pacman}-key" --add "$work/ounce.gpg"
    # Fails when the downloaded key is not the one named here.
    sudo "${pacman}-key" --lsign-key "$ounce_key"

    while read -r name version hash; do
        if [ -z "$hash" ]; then
            dkp+=("$name")
            continue
        fi
        file="$name-$version-any.pkg.tar.zst"
        echo "Downloading $file"
        curl -fsSL -o "$work/$file" "$ounce_url/$file"
        curl -fsSL -o "$work/$file.sig" "$ounce_url/$file.sig"
        echo "$hash  $work/$file" | sha256sum -c -
    done < <(entries)

    echo "Installing the devkitPro packages: ${dkp[*]}"
    sudo "$pacman" -Sy --needed --noconfirm "${dkp[@]}"
    echo "Installing the [ounce] packages"
    sudo "$pacman" -U --needed --noconfirm "$work"/*.pkg.tar.zst

    check
}

case "${1:-}" in
check) check ;;
install) install ;;
*)
    echo "usage: $0 check | install" >&2
    exit 2
    ;;
esac
