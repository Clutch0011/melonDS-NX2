<p align="center"><img src="res/melon384.png" width="128"></p>
<h2 align="center"><b>melonDS NX2</b></h2>
<p align="center">A Nintendo Switch 2 homebrew port of the <a href="https://github.com/melonDS-emu/melonDS">melonDS</a> Nintendo DS emulator</p>
<p align="center">
<a href="https://www.gnu.org/licenses/gpl-3.0" alt="License: GPLv3"><img src="https://img.shields.io/badge/License-GPL%20v3-%23ff554d.svg"></a>
</p>

melonDS NX2 runs upstream melonDS on the Nintendo Switch 2 as a homebrew `.nro`, built with
[ounce-devkit](https://github.com/ouncebrew/ounce-devkit) (libounce + OunceVK + libkaihen). The emulator core (`src/`)
stays as close to upstream as possible; everything Switch 2 specific lives in `src/frontend/switch2/`.

This is an unofficial fork and is not affiliated with the melonDS team. Please don't report problems with this port to
upstream melonDS.

> **About how this was made:** this port was developed with the help of an LLM (Anthropic's Claude, used through
> Claude Code). The code, measurements and documentation were written in collaboration with the model and reviewed and
> tested on real hardware by the maintainer.

## Status

Tested on a real Switch 2 (firmware 20.0.0) in handheld and docked mode. Commercial games such as Pokémon Black boot
and play at full speed. DSi mode is experimental.

## Features

- **Renderers:** software and OpenGL (desktop GL 4.6 through Zink), drawn at 1080p in both handheld and docked mode
- **JIT recompiler** using the libounce JIT API (on by default; no fastmem, since kaiHEN does not forward memory faults)
- **Library screen:** sidebar (Recent / Games / Boot firmware / Settings / About), ROM list, and a detail panel with
  banner icon, title, game code, region, save info and last played time. Banners are read in the background and cached
- **Settings** for all games or per game (emulation, display, CPU clock), stored in `config.ini`
- **In-game menu** (ZL + ZR): 8 save-state slots with thumbnails and undo, cheats (`.mch`, same format as the Qt
  frontend), close lid, reset, display layout, settings
- **Save states** use the same file names and format as the Qt frontend (`.ml1`–`.ml8`), so they can be shared with PC
- **Low-latency presentation:** one-frame GPU queue and automatic frame delay
- **Audio** paced to vsync with a small (±0.5%) output-rate correction instead of waiting on the audio clock
- **Optional maximum CPU/GPU clock** while a game is running, restored afterwards
- Asynchronous save writing, RTC kept in sync with the Switch clock, fast-forward, touch screen support
- Interface in English and Korean (Japanese/Korean/Chinese game titles use the system shared fonts)

For a precise list of what differs from upstream melonDS (core changes, added features, things left out), see
[SWITCH2-UPSTREAM.md](SWITCH2-UPSTREAM.md).

## Installing and running

1. Copy `melonDS-NX2.nro` to `/switch/` on the SD card and start it from the homebrew menu.
2. Put ROMs anywhere on the SD card; the library starts in the last opened folder, then `sdmc:/roms/nds`, then the
   SD card root.

Saves are written next to the ROM as `<ROM name>.sav`. App data lives in `sdmc:/switch/melonDS-NX2/`:

| File | Purpose |
|---|---|
| `config.ini` | Settings (`[global]` plus one section per game) |
| `bios9.bin`, `bios7.bin`, `firmware.bin` | Optional DS BIOS/firmware. Without them, FreeBIOS and a generated firmware are used (direct boot only) |
| `dsibios9.bin`, `dsibios7.bin`, `dsifirmware.bin`, `dsinand.bin` | Optional DSi BIOS/firmware/NAND for DSi mode |
| `rtc_offset.txt` | DS clock offset from the Switch time, if a game changed the clock |
| `melonDS.log`, `stderr.log`, `stdout.log` | Logs, rewritten on every run |

Booting the DS menu without a game ("Boot firmware") needs real BIOS files and a bootable DS/DS Lite firmware dump.

## Controls

| Switch | DS / function |
|---|---|
| A / B / X / Y, L / R | A / B / X / Y, L / R |
| − / + | Select / Start |
| D-pad, left stick | D-pad |
| Touch screen | Bottom screen touch |
| ZL + ZR | In-game menu |
| ZL + L / ZR + R | Quick save / quick load |
| ZR | Fast-forward (hold, or toggle in settings) |
| R3 | Swap the large screen |
| L3 | Blow into the microphone (hold) |

All buttons and hotkeys can be remapped in Settings > Input.

## Building

Requirements:

- devkitPro pacman with the ounce-devkit packages (`libounce`, `ouncevk`, `libkaihen`)
- `DEVKITPRO=/opt/devkitpro` in the environment
- CMake 3.16 or newer

```sh
cmake --preset switch2
cmake --build --preset switch2 -j
```

The output is `build/switch2/melonDS-NX2.nro`. Use the `switch2-debug` preset (RelWithDebInfo, `build/switch2-debug/`)
for debug symbols.

The desktop (Qt) frontend is still in the tree and builds as in upstream; see [BUILD.md](BUILD.md).

Development helpers for a device connected over MTP from WSL: `tools/switch2-push.sh` uploads the built `.nro`,
`tools/switch2-fetch.sh` fetches logs and the config.

## Credits

- The [melonDS](https://github.com/melonDS-emu/melonDS) team (Arisotura and contributors) for the emulator this port
  is built on
- [ounce-devkit](https://github.com/ouncebrew/ounce-devkit) for the Switch 2 homebrew toolchain
- [melonDS Android](https://github.com/rafaelvcaetano/melonDS-android) for the `SaveManager` design
- Icon `res/switch2/icon.jpg` from [melonDS-switch](https://github.com/eadmaster/melonDS-switch) (made by daedra000)
- [Noto Sans](https://fonts.google.com/noto/specimen/Noto+Sans) (SIL Open Font License), bundled in `res/switch2/fonts/`
- From upstream melonDS: Martin for GBAtek, Cydrak for the extra 3D GPU research, limittox for the icon

## License

[![GNU GPLv3 Image](https://www.gnu.org/graphics/gplv3-127x51.png)](http://www.gnu.org/licenses/gpl-3.0.en.html)

melonDS NX2, like melonDS, is free software: you can redistribute it and/or modify it under the terms of the GNU
General Public License as published by the Free Software Foundation, either version 3 of the License, or (at your
option) any later version.

### External

- Images used in the Qt Input Config Dialog: see `src/frontend/qt_sdl/InputConfig/resources/LICENSE.md`
- Noto Sans: SIL Open Font License, see `res/switch2/fonts/`
