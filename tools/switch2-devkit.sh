#!/usr/bin/env bash
# The devkits listed in tools/switch2-devkit.txt.
#
#   tools/switch2-devkit.sh check [local|ci]  compares the installed devkit with
#                                             [ounce] and that section (local:
#                                             the default)
#   tools/switch2-devkit.sh install           CI, in the devkitpro/devkita64
#                                             image: installs the [ounce]
#                                             packages, then checks [ci]
#
# install adds the [ounce] signing key (checking its fingerprint, as
# ounce-devkit's install.sh does) but not the [ounce] repository: the packages
# come from their pinned files, checked against their SHA-256 and signature.
# The devkitPro packages they need are already in the image, so devkitPro's
# servers (which often refuse CI runners) are not used.
set -euo pipefail

list="$(dirname "$0")/switch2-devkit.txt"
ounce_url=https://pkg.ouncebrew.org
ounce_key=DFEAE7FA965D1E6C0D41D4D75DB9FDBFA4A4DE29

pacman=dkp-pacman
if ! command -v "$pacman" >/dev/null 2>&1; then
    pacman=/opt/devkitpro/pacman/bin/pacman
fi
sudo=""
if [ "$(id -u)" -ne 0 ]; then
    sudo=sudo
fi

# The entries of a section: "name version [sha256]" per line.
section() {
    sed -e 's/#.*//' -e '/^[[:space:]]*$/d' "$list" |
        awk -v want="[$1]" '/^\[/ { on = ($1 == want); next } on'
}

check() {
    local which=$1 name version hash installed failed=0
    echo "[$which] and [ounce] of $list:"
    while read -r name version hash; do
        installed=$("$pacman" -Q "$name" 2>/dev/null | cut -d' ' -f2 || true)
        if [ "$installed" = "$version" ]; then
            printf '  %-24s %s\n' "$name" "$version"
        else
            printf '  %-24s %s, but the list has %s\n' "$name" "${installed:-not installed}" "$version"
            failed=1
        fi
    done < <(section "$which"; section ounce)
    if [ "$failed" -ne 0 ]; then
        echo "The devkit is not the one in $list." >&2
        echo "Build and test with the new packages, then update the list." >&2
        return 1
    fi
    echo "The devkit matches."
}

# The installed versions of the packages [local] names, as one line.
versions() {
    local name version hash out=""
    while read -r name version hash; do
        out="$out $name $("$pacman" -Q "$name" 2>/dev/null | cut -d' ' -f2 || echo none),"
    done < <(section local)
    echo "${out%,}"
}

install() {
    local work name version hash file
    work=$(mktemp -d)
    # Expanded now: work is gone (local) when the script exits.
    # shellcheck disable=SC2064
    trap "rm -rf '$work'" EXIT

    echo "Adding the [ounce] signing key $ounce_key"
    curl -fsSL --retry 5 -o "$work/ounce.gpg" "$ounce_url/ounce.gpg"
    $sudo "${pacman}-key" --add "$work/ounce.gpg"
    # Fails when the downloaded key is not the one named here.
    $sudo "${pacman}-key" --lsign-key "$ounce_key"

    while read -r name version hash; do
        file="$name-$version-any.pkg.tar.zst"
        echo "Downloading $file"
        curl -fsSL --retry 5 -o "$work/$file" "$ounce_url/$file"
        curl -fsSL --retry 5 -o "$work/$file.sig" "$ounce_url/$file.sig"
        echo "$hash  $work/$file" | sha256sum -c -
    done < <(section ounce)

    echo "Installing the [ounce] packages"
    $sudo "$pacman" -U --needed --noconfirm "$work"/*.pkg.tar.zst

    # For [ci]: the image's versions, also as a notice on the run.
    echo "The image's devkitPro packages:$(versions)"
    if [ -n "${GITHUB_ACTIONS:-}" ]; then
        echo "::notice title=devkitPro packages in the image::$(versions)"
    fi
    check ci
}

case "${1:-}" in
check) check "${2:-local}" ;;
install) install ;;
*)
    echo "usage: $0 check [local|ci] | install" >&2
    exit 2
    ;;
esac
