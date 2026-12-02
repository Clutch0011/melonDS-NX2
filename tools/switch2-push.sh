#!/bin/sh
# Copies the built NRO to the Switch 2 (sdmc:/switch/melonDS-NX2/) while the
# console is connected over MTP, then reads it back and compares hashes.
# Runs from WSL through Windows PowerShell (Shell.Application), like
# tools/switch2-fetch.sh.
#
#   tools/switch2-push.sh [-f FOLDER] [FILE]
#
# FILE defaults to build/switch2/melonDS-NX2.nro; FOLDER (under
# sdmc:/switch/, and already there) to melonDS-NX2. The waits grow with
# the file's size, for ROMs and zips.
#
# Shell copies to an MTP device run in the background of the calling
# process (they stop when it exits) and give no sign when they finish, and
# the device lists a file at its full size as soon as the copy starts. So:
# the file on the console is first moved to the PC (no overwrite prompt;
# kept as a backup), the new one is copied, and PowerShell stays until a
# copy read back from the console has the same hash.

set -eu

folder="melonDS-NX2"
if [ "${1:-}" = "-f" ]; then
    folder="$2"
    shift 2
fi
src="${1:-build/switch2/melonDS-NX2.nro}"
[ -f "$src" ] || { echo "no $src" >&2; exit 1; }
name=$(basename "$src")

winTemp=$(cd /mnt/c && cmd.exe /c 'echo %TEMP%' 2>/dev/null | tr -d '\r')
[ -n "$winTemp" ] || { echo "cannot run Windows programs from WSL (interop)" >&2; exit 1; }
tempWsl=$(wslpath -u "$winTemp")
up="$tempWsl/melonDS-NX2-mtp-up"
script="$tempWsl/melonDS-NX2-mtp-push.ps1"
rm -rf "$up"
mkdir -p "$up"
cp "$src" "$up/$name"

cat > "$script" <<'EOF'
param([string]$Name, [string]$Folder)
[Console]::OutputEncoding = [Text.Encoding]::UTF8
$up = Join-Path $env:TEMP 'melonDS-NX2-mtp-up'
$old = Join-Path $env:TEMP 'melonDS-NX2-mtp-old'
$back = Join-Path $env:TEMP 'melonDS-NX2-mtp-back'
$sh = New-Object -ComObject Shell.Application
$quiet = 4 + 16 + 512 + 1024 # no progress window, yes to all, no folder prompt, no error dialog

# The MTP server names the device and its card: the current one shows "Nintendo
# Switch\microSD card", the earlier one "Nintendo Switch 2\SD Card".
function DeviceFolder {
    foreach ($dev in $sh.NameSpace(17).Items() | Where-Object { $_.Name -in 'Nintendo Switch', 'Nintendo Switch 2' }) {
        $f = $dev.GetFolder
        $card = $f.Items() | Where-Object { $_.Name -in 'microSD card', 'SD Card' } | Select-Object -First 1
        if (-not $card) { continue }
        $f = $card.GetFolder
        foreach ($p in 'switch', $Folder) {
            $i = $f.Items() | Where-Object { $_.Name -eq $p }
            if (-not $i) { $f = $null; break }
            $f = $i.GetFolder
        }
        if ($f) { return $f }
    }
    return $null
}
function DeviceItem { $f = DeviceFolder; if ($f) { $f.Items() | Where-Object { $_.Name -eq $Name } } }
function WaitFor([scriptblock]$cond, [int]$seconds) {
    $deadline = (Get-Date).AddSeconds($seconds)
    while (-not (& $cond)) {
        if ((Get-Date) -gt $deadline) { return $false }
        Start-Sleep -Milliseconds 250
    }
    return $true
}

$f = DeviceFolder
if (-not $f) { "error: no ""Nintendo Switch\microSD card\switch\$Folder"" (or ""Nintendo Switch 2\SD Card\..."") in This PC (connect the console over MTP)"; exit 1 }
$local = Join-Path $up $Name
$size = (Get-Item $local).Length
# Seconds to wait for a copy of n bytes: 120, or more at under 2 MB/s.
function Limit([int64]$n) { [Math]::Max(120, [int]($n / 2MB)) }
$hash = (Get-FileHash $local -Algorithm MD5).Hash
$t0 = Get-Date

# 1. The console's copy goes to the PC.
foreach ($d in $old, $back) { Remove-Item -Recurse -Force -ErrorAction SilentlyContinue $d; New-Item -ItemType Directory -Force -Path $d | Out-Null }
$prev = DeviceItem
if ($prev) {
    $prevSize = [int64]$prev.ExtendedProperty('System.Size')
    $sh.NameSpace($old).MoveHere($prev, $quiet)
    $moved = WaitFor { -not (DeviceItem) -and (Test-Path (Join-Path $old $Name)) -and (Get-Item (Join-Path $old $Name)).Length -eq $prevSize } (Limit $prevSize)
    if (-not $moved) { 'error: could not move the old file off the console (is Windows showing a dialog?)'; exit 1 }
}

# 2. The new file goes up.
(DeviceFolder).CopyHere($sh.NameSpace($up).ParseName($Name), $quiet)
if (-not (WaitFor { $i = DeviceItem; $i -and [int64]$i.ExtendedProperty('System.Size') -eq $size } (Limit $size))) {
    "error: the file did not appear on the console in $(Limit $size) s (is Windows showing a dialog?)"
    if ($prev) { "the old file is kept in $old" }
    exit 1
}

# 3. Read it back until it matches (the copy may still be running when the
#    file shows up).
$out = Join-Path $back $Name
for ($try = 1; $try -le 10; $try++) {
    Start-Sleep -Seconds 1
    Remove-Item -Force -ErrorAction SilentlyContinue $out
    $sh.NameSpace($back).CopyHere((DeviceItem), $quiet)
    if ((WaitFor { (Test-Path $out) -and (Get-Item $out).Length -eq $size } (Limit $size)) -and
        (Get-FileHash $out -Algorithm MD5).Hash -eq $hash) {
        "verified`t$Name`t$size bytes`tmd5 $($hash.Substring(0, 12).ToLower())`t{0:N1} s" -f ((Get-Date) - $t0).TotalSeconds
        exit 0
    }
}
"error: the file read back from the console does not match"
if ($prev) { "the old file is kept in $old" }
exit 1
EOF

(cd /mnt/c && powershell.exe -NoProfile -ExecutionPolicy Bypass -File "$(wslpath -w "$script")" -Name "$name" -Folder "$folder") | tr -d '\r' | tee /dev/stderr | grep -q '^verified'
