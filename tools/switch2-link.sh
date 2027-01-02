#!/bin/sh
# Drives melonDS NX2 on the Switch 2 over the USB cable: the PC side of the
# USB test link (src/frontend/switch2/UsbLink.h has the protocol). Runs from
# WSL; the work is done by tools/switch2-link/nx2link.cs, built here with the
# C# compiler of Windows' .NET Framework (no install needed) into
# %TEMP%\melonDS-NX2-link, again whenever the source changes.
#
# Once: debug.usb_link = 1 in [global] of the console's config.ini, start
# melonDS by hand, then in Zadig (Options > List All Devices) give
# "melonDS NX2 link" (USB ID 057E 3001) the WinUSB driver.
#
#   tools/switch2-link.sh COMMAND [ARGS...]
#   tools/switch2-link.sh script FILE|-      one command per line, # comments
#
# Commands (F: frames, 60 a second; KEYS like A+Up; BUTTONS like ZL+A):
#   ping, status, devices (PC side), waitready [S]
#   load ROM, firmware, close, reset, menu, continue
#   savestate N|PATH, loadstate N|PATH       slots 1-8 are the menu's
#   ds KEYS [F=6]      DS keys A B X Y L R Start Select Up Down Left Right
#   hold KEYS, release [KEYS|all]
#   touch X Y [F=6]    the DS's bottom screen, 0-255 0-191
#   pad BUTTONS [F=4]  Switch buttons through the normal input (menus too)
#   panel X Y [F=6]    the Switch's touch screen, 0-1279 0-719 (landscape)
#   type "TEXT"        what the next keyboard gives, which then does not open;
#                      before the button that opens it (nobody could close it)
#   wait F
#   screen OUT.png     both DS screens, top above bottom, at the renderer's size
#   display OUT.png    the Switch's whole picture of the next frame
#   sheet OUT.png [WIDTH[xCOLUMNS]] IN.png...
#                      (PC side) several pictures in one, two to a row
#   nosave             the games' saves stay as they are, no internet and no
#                      achievements, until the app starts again; before load
#   autoplay SEED F    F frames of made-up play in the running game (after
#                      nosave); answers with the frame rate
#   play SEED F STATE  loads a state and runs F frames of the same play at once,
#                      without picture and sound; a hash of both screens per frame
#                      (software renderer), to compare with the PC harness's
#   record OUT.rgb FRAMES [X Y W H]
#                      every frame (up to 1 GiB) of a part of the two DS
#                      screens (DS pixels, the bottom one from Y 192) as raw
#                      RGB; ffmpeg -f rawvideo -pix_fmt rgb24 -s WxH -r 60 -i
#   get REMOTE LOCAL, put LOCAL REMOTE, ls [DIR], rm PATH, mkdir PATH
#   update [NRO] [ROM] send a build (default build/switch2/melonDS-NX2.nro),
#                      restart it, check that the new one answers
#   restart [ROM], quit
# Paths on the Switch: sdmc:/... or /... (SD card); others are in the data
# folder (files) or the library's folder (ROMs, states). Local paths may be
# relative or absolute WSL paths.
#
#
# Two consoles at once: the Switch 1's trial build (build/switch1-trial) has
# the same link under another serial number. NX2LINK_DEVICE=sw1 (or sw2, or a
# serial number) names the one this run talks to; with none it is the Switch 2
# when both are there. "devices" lists what is plugged in. The WinUSB driver
# of the first one serves the second too (same USB ID).
#
# Exit status: 0 ok, 2 the Switch answered "error", 1 no link.

set -eu

src="$(cd "$(dirname "$0")" && pwd)/switch2-link/nx2link.cs"
[ -f "$src" ] || { echo "no $src" >&2; exit 1; }

# </dev/null: Windows programs take the script's stdin, which script - needs.
winTemp=$(cd /mnt/c && cmd.exe /c 'echo %TEMP%' 2>/dev/null </dev/null | tr -d '\r')
[ -n "$winTemp" ] || { echo "cannot run Windows programs from WSL (interop)" >&2; exit 1; }
dir="$(wslpath -u "$winTemp")/melonDS-NX2-link"
exe="$dir/nx2link.exe"
stamp="$dir/nx2link.sha256"
mkdir -p "$dir"

hash=$(sha256sum "$src" | cut -d' ' -f1)
if [ ! -f "$exe" ] || [ "$(cat "$stamp" 2>/dev/null)" != "$hash" ]; then
    cp "$src" "$dir/nx2link.cs"
    csc=/mnt/c/Windows/Microsoft.NET/Framework64/v4.0.30319/csc.exe
    [ -x "$csc" ] || { echo "no $csc (.NET Framework 4)" >&2; exit 1; }
    rm -f "$exe"
    if ! (cd /mnt/c && "$csc" /nologo /optimize+ /target:exe /platform:x64 \
            /reference:System.Drawing.dll "/out:$(wslpath -w "$exe")" "$(wslpath -w "$dir/nx2link.cs")" </dev/null) |
            tr -d '\r' >&2 || [ ! -f "$exe" ]; then
        echo "nx2link.cs did not build" >&2
        exit 1
    fi
    echo "$hash" > "$stamp"
fi

# update with no file: the build's NRO.
if [ "${1:-}" = "update" ] && [ $# -lt 2 ]; then
    repo="$(cd "$(dirname "$0")/.." && pwd)"
    set -- update "$repo/build/switch2/melonDS-NX2.nro"
fi

root="$(wslpath -w /)"
statusFile="$dir/status.$$"
if [ -n "${NX2LINK_DEVICE:-}" ]; then
    set -- --device "$NX2LINK_DEVICE" "$@"
fi
{ st=0; "$exe" --cwd "$(wslpath -w "$PWD")" --root "$root" "$@" || st=$?; echo "$st" > "$statusFile"; } | tr -d '\r'
status=$(cat "$statusFile" 2>/dev/null || echo 1)
rm -f "$statusFile"
exit "$status"
