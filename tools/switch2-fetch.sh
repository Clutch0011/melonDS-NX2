#!/bin/sh
# Copies files from the Switch 2's data folder (sdmc:/switch/melonDS-NX2)
# to the PC while the console is connected over MTP (USB, shown in Windows
# as "This PC\Nintendo Switch\microSD card" with the current MTP server, or "This PC\
# Nintendo Switch 2\SD Card" with the earlier server). Runs from WSL through Windows
# PowerShell, which reaches MTP devices with Shell.Application.
#
#   tools/switch2-fetch.sh [-d DIR] [-f FOLDER] [FILE...]
#
# FILE defaults to melonDS.log, config.ini and stderr.log; DIR to
# build/switch2/device; FOLDER (under sdmc:/switch/) to melonDS-NX2.
# Files are copied whole, then listed.

set -eu

dest="build/switch2/device"
folder="melonDS-NX2"
while [ $# -gt 0 ]; do
    case "$1" in
        -d) dest="$2"; shift 2 ;;
        -f) folder="$2"; shift 2 ;;
        *) break ;;
    esac
done
[ $# -gt 0 ] || set -- melonDS.log config.ini stderr.log

winTemp=$(cd /mnt/c && cmd.exe /c 'echo %TEMP%' 2>/dev/null | tr -d '\r')
[ -n "$winTemp" ] || { echo "cannot run Windows programs from WSL (interop)" >&2; exit 1; }
tempWsl=$(wslpath -u "$winTemp")
stage="$tempWsl/melonDS-NX2-mtp"
script="$tempWsl/melonDS-NX2-mtp-fetch.ps1"

cat > "$script" <<'EOF'
param([string]$Names, [string]$Folder)
[Console]::OutputEncoding = [Text.Encoding]::UTF8
$dest = Join-Path $env:TEMP 'melonDS-NX2-mtp'
New-Item -ItemType Directory -Force -Path $dest | Out-Null
$sh = New-Object -ComObject Shell.Application
$f = $null
foreach ($dev in $sh.NameSpace(17).Items() | Where-Object { $_.Name -in 'Nintendo Switch', 'Nintendo Switch 2' }) {
    $f = $dev.GetFolder
    $card = $f.Items() | Where-Object { $_.Name -in 'microSD card', 'SD Card' } | Select-Object -First 1
    if (-not $card) { $f = $null; continue }
    $f = $card.GetFolder
    foreach ($p in 'switch', $Folder) {
        $i = $f.Items() | Where-Object { $_.Name -eq $p }
        if (-not $i) { $f = $null; break }
        $f = $i.GetFolder
    }
    if ($f) { break }
}
if (-not $f) { "error: no ""Nintendo Switch\microSD card\switch\$Folder"" (or ""Nintendo Switch 2\SD Card\..."") in This PC (connect the console over MTP)"; exit 1 }
$target = $sh.NameSpace($dest)
foreach ($n in $Names.Split(',')) {
    $item = $f.Items() | Where-Object { $_.Name -eq $n }
    if (-not $item) { "missing`t$n"; continue }
    $out = Join-Path $dest $n
    Remove-Item -Force -ErrorAction SilentlyContinue $out
    $size = [int64]$item.ExtendedProperty('System.Size')
    $target.CopyHere($item, 4 + 16 + 1024) # no progress window, yes to all, no error dialog
    # MTP copies finish in the background: wait for the whole file.
    $deadline = (Get-Date).AddSeconds(600) # a whole ROM can take a while
    while ((Get-Date) -lt $deadline -and -not ((Test-Path $out) -and (Get-Item $out).Length -eq $size)) {
        Start-Sleep -Milliseconds 200
    }
    if ((Test-Path $out) -and (Get-Item $out).Length -eq $size) {
        "ok`t$n`t$size`t" + $item.ExtendedProperty('System.DateModified')
    } else { "incomplete`t$n" }
}
EOF

names=$(printf '%s,' "$@")
names=${names%,}
# Copies left from an earlier run must not pass for new ones.
for n in "$@"; do
    rm -f "$stage/$n"
done
out=$( (cd /mnt/c && powershell.exe -NoProfile -ExecutionPolicy Bypass -File "$(wslpath -w "$script")" -Names "$names" -Folder "$folder") | tr -d '\r')
printf '%s\n' "$out"
case "$out" in
    error:*) exit 1 ;;
esac

mkdir -p "$dest"
for n in "$@"; do
    [ -f "$stage/$n" ] && cp "$stage/$n" "$dest/$n"
done
echo "-> $dest"
