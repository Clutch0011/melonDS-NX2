<p align="center"><img src="res/melon384.png" width="128"></p>
<h2 align="center"><b>melonDS NX2</b></h2>
<p align="center">A Nintendo Switch 2 homebrew port of the <a href="https://github.com/melonDS-emu/melonDS">melonDS</a> Nintendo DS emulator</p>
<p align="center">
<a href="https://www.gnu.org/licenses/gpl-3.0" alt="License: GPLv3"><img src="https://img.shields.io/badge/License-GPL%20v3-%23ff554d.svg"></a>
</p>

melonDS NX2 runs upstream melonDS on the Nintendo Switch 2 as a homebrew `.nro`, built with
[ounce-devkit](https://github.com/ouncebrew/ounce-devkit) (libounce + OunceVK + libkaihen). The emulator core (`src/`)
stays as close to upstream as possible; everything Switch 2 specific lives in `src/frontend/switch2/`.

This is an unofficial fork and is not affiliated with the melonDS team. The people named under
[Credits](#credits) and the authors of the commits taken from upstream were not directly involved in making this port.
It is built on their work, and their contributions are greatly appreciated.

> **Warning!** This port was developed with the help of an LLM (Anthropic's Claude).
> It contains no code that writes to the Switch's NAND, but please don't use it if you don't trust it.

## Status

Current version: **5.0**, based on upstream melonDS `master` at commit
[068ef390](https://github.com/melonDS-emu/melonDS/commit/068ef39083b4983819ee4ee25c748ff4be59f049) (2026-12-10), which is
newer than the melonDS 1.1 release. melonDS NX2's version numbers are its own.

Tested on a real Switch 2 (firmware 23.0.1) in handheld and docked mode. Commercial games such as Pokémon Black boot
and play at full speed. DSi mode is experimental.

## Features

- **Renderers:** software and OpenGL (desktop GL 4.6 through Zink, up to 4× internal resolution), drawn at 1080p in
  both handheld and docked mode. OpenGL can draw the outlines some games ask for (Settings > Display > Outlines, off by
  default)
- **JIT recompiler** using the libounce JIT API (on by default; no fastmem, since kaiHEN does not forward memory faults)
- **Library screen:** sidebar (Recent / Favorites / Games / Boot firmware / Settings / About), ROM list, and a detail
  panel with banner icon, title, game code, region, save info and last played time. Icons of DSi-enhanced games move as
  on the DSi. Banners are read in the background and cached. The games are in the order of the names shown (titles, or
  file names with −); ZR searches the folder and those in it by title, file name or game code
- **Updates** (About > Check for updates): whether there is a newer version, and what changed in the latest one, from
  its release on GitHub. The app also asks GitHub once at each start (Settings > Interface > Check for updates at start
  turns that off) and tells you with a short message and a dot on About. Nothing is installed until you press Install on
  that page: the file is downloaded, checked against GitHub's SHA-256 and put in place, and the app starts again. The
  version before stays next to it as `melonDS-NX2.old.nro` until the new one has shown its menu; should the new one not
  start, start the old one from the homebrew menu and it puts itself back
- **ROMs in .zip files** (stored or deflated): a zip with one ROM is listed as that game, a zip with several opens like
  a folder. The ROM is unzipped into memory when it starts; the zip itself is never written
- **Internet connection** for Nintendo WFC replacement servers, as on PC melonDS: the DS's Wi-Fi traffic through the
  access point melonAP goes out through the Switch's connection (libslirp). There is nothing to turn on: it starts when
  a game first goes online and stops when the game ends. Enter the server's DNS in the game's WFC connection settings: with an automatic DNS, names are looked up
  by the Switch's own DNS server (90DNS, for example, blocks Nintendo's names) and each lookup pauses the game for a
  moment. Checked with Pokémon Black 2: the login, the GTS, and the Wi-Fi Club and GTS Negotiations with a real DS,
  both on the same network and between different networks. DSi-mode Wi-Fi is upstream's partial
  emulation: homebrew built with BlocksDS (DSWiFi 0.4.2) cannot connect in DSi mode, as in upstream, so use DS mode
- **Local wireless play** over the network the consoles are on (Wireless, on the game list): one console hosts a room,
  the others join it from the list or by IP address, then each starts the same game and uses the game's own wireless
  menu. There are two kinds of room. A fast room is for consoles with this app: the game does not wait for every reply
  (WMService, from WatermelonDS), so it keeps its speed on a slow network. Games run as on a DS there, fast-forward is
  refused while the game's wireless is on, and a game whose wireless the room does not know says so: use the other
  kind for it. A PC-compatible room is upstream's LAN play, which melonDS 1.1 on a PC can join too: the game waits
  for the reply to every message, so it slows down with the network, and the games are to be started once everyone is
  in the room. Checked in fast rooms with Pokémon's Union Room and Mario Kart DS: 60 fps on both consoles
- **Microphone:** the DS hears the Switch's microphone while a game uses it, as melonDS on PC hears the computer's
  (Settings > Audio > Microphone; works docked too). The Switch takes steady noise out of its microphone, so a long
  blow fades at once: holding L Stick Click sends the sound of blowing instead. "Blowing sound only" uses just that,
  as before
- **Touch with the right stick** (Settings > Input > Right stick pointer, on by default; for all games or per game):
  the stick moves a pointer over the DS's touch screen, pressing the stick in touches there, and holding it drags. The
  pointer's speed, style and size can be set; its movement and looks come from Kaizhar. While it is on, nothing else
  set to the right stick works, so it starts off for those who had set something to it before
- **GBA slot**, as on PC: a GBA game (`.gba`, also in zips, with its `.sav` next to it) for DS games that read one,
  such as Pokémon Diamond/Pearl/Platinum's Pal Park, or an add-on: Rumble Pak (the Switch's vibration), Memory
  Expansion Pak, the Boktai solar sensor (sunlight level in the menu or two hotkeys), Guitar Grip (the D-pad by
  default) and Motion Pack (Tony Hawk's Motion, or the DS Motion Pak of homebrew: tilt the Switch or the controller;
  Auto-rotate waits meanwhile). Auto, the default, puts in the Rumble Pak, Memory Expansion Pak, Guitar Grip or Motion
  Pack for the games known to use it (about 70, by game code), and can be turned off for all games; the rest is chosen
  for one game, in the in-game menu > GBA slot or the game's settings, and put in again at every start. The game's
  details in the list show what the slot will hold. Before the GBA save is first written in a session it is copied to
  `.sav.bak`. The DSi has no GBA slot
- **Firmware settings are saved** as on PC: changes a game or the DS menu makes (user settings, WFC connections) are
  written back into `firmware.bin` (keep a copy of your dump) or, with the built-in firmware, into `wfcsettings.bin`
- **Settings** for all games or per game (emulation, display, audio, input, performance, interface), stored in
  `config.ini`
- **Auto-rotate and portrait mode:** the game, the game list, the menus and touch turn with the Switch, with each DS
  screen as wide as the Switch's screen in portrait; or turn Settings > Display > Auto-rotate off and choose the Switch
  position, for all games or per game
- **In-game menu** (ZL + ZR): 8 save-state slots with thumbnails and undo, cheats (`.mch`, same format as the Qt
  frontend; codes can be imported from a `usrcheat.dat` database), close lid, reset, display layout, settings
- **Save states** use the same file names and format as the Qt frontend (`.ml1`–`.ml8`), so they can be shared with PC
- **Resume:** closing a game, or the app during a game, keeps your place, and the next start asks whether to go on from
  there or to start over; it can also be told not to ask again (Settings > Emulation > Resume: off, ask or always, for
  all games or per game). When the game's save file has changed since, the game starts over, so that no save is lost
- **Favorites:** ZL marks a game with a star, and the marked ones are together on a page of their own, whatever folder
  they are in (`favorites.txt`)
- **Play time:** how long you have played each game, in its details and in the in-game menu (`playtime.txt`)
- **RetroAchievements** (casual mode, DS mode only): log in under Settings > RetroAchievements, and the achievements of
  the games the site knows are watched while you play and sent to your account, with a picture and a sound for each one
  unlocked and, in the corner of the screen, how far one has come. The in-game menu has the list of them, and Y at a
  game in the library shows it before the game starts. Save states keep the progress. A game that was started once with
  a connection can be played without one; what is unlocked then is sent later. The switch, the progress on the screen
  and the sound are for all games or per game. The site knows a ROM by its hash, so a changed ROM, or a dump that is
  not registered there, has no achievements. Without an account nothing is sent. No hardcore mode, no leaderboards
- **DS user information:** the language (also per game), user name, message, birthday and favorite color that games read
  from the DS (Settings > Emulation). A firmware file keeps its own
- **Low-latency presentation:** one-frame GPU queue and automatic frame delay
- **Audio** paced to vsync with a small (±0.5%) output-rate correction instead of waiting on the audio clock
- **Optional maximum CPU/GPU clock** while a game is running, restored afterwards. The GPU maximum applies only while
  a charger is connected: on battery it makes the console halve its CPU and GPU clocks
- **Menu sounds:** a short click when the cursor moves or a button does something in the menus (Settings > Interface >
  Menu sounds: off, quiet, normal or loud)
- **Saves** are written in the background and replaced as a whole, so that a battery running out in the middle does not
  leave half a save; if one cannot be written, a message says so
- RTC kept in sync with the Switch clock, fast-forward, touch screen support
- Interface in the eight languages of the DS's own settings: English, Japanese, French, German, Italian, Spanish,
  Simplified Chinese and Korean (System follows the console's language). Game titles come from the ROM banner in the
  interface's language where the game has one. The translations were made with an LLM; corrections are welcome

For a precise list of what differs from upstream melonDS (core changes, added features, things left out), see
[SWITCH2-UPSTREAM.md](SWITCH2-UPSTREAM.md).

## Installing and running

You need a Switch 2 that runs homebrew (kaiHEN).

1. Copy `melonDS-NX2.nro` to `/switch/` on the SD card and start it from the homebrew menu.
2. Put ROMs anywhere on the SD card; the library starts in the last opened folder, then `sdmc:/roms/nds`, then the
   SD card root.

Saves, save states and cheats are kept next to the ROM: `<ROM name>.sav`, `<ROM name>.ml1`–`.ml8` (with a `.thumb`
picture each), `<ROM name>.mlr` (the place where you closed the game, about 19 MB, with a `.thumb` too) and
`<ROM name>.mch`. For a ROM in a zip they go next to the zip, named after the ROM inside it (as on PC melonDS), so
`pack.zip` holding `Game.nds` gives `Game.sav`. App data lives in `sdmc:/switch/melonDS-NX2/`:

| File | Purpose |
|---|---|
| `config.ini` | Settings (`[global]` plus one section per game) |
| `bios9.bin`, `bios7.bin`, `firmware.bin` | Optional DS BIOS/firmware. Without them, FreeBIOS and a generated firmware are used (direct boot only) |
| `bios9i.bin`, `bios7i.bin`, `dsfirmware.bin`, `nand.bin` | Optional DSi BIOS/firmware/NAND for DSi mode, with the names a dump with dumpTool gives them (`dsibios9.bin`, `dsibios7.bin`, `dsifirmware.bin`, `dsinand.bin` also work) |
| `wfcsettings.bin` | Wi-Fi settings (WFC connections and ID) of the built-in firmware |
| `usrcheat.dat` | Optional cheat database to import codes from (also found next to the ROM or in `sdmc:/`) |
| `rtc_offset.txt` | DS clock offset from the Switch time, if a game changed the clock |
| `recent.txt`, `lastdir.txt`, `romcache.bin`, `rtc.bin` | Recent games, the last opened folder, the banner cache, the DS clock state |
| `favorites.txt`, `playtime.txt` | The games marked with a star, and how long each game was played |
| `retroachievements.txt` | The login to RetroAchievements (the name and a token, not the password): do not give this file to anyone |
| `retroachievements-unsent.txt`, `achievements/` | Unlocked achievements until the server has them, and the achievements and pictures of the games played, for starting without a connection |
| `releases.cache` | The release notes as last loaded from GitHub |
| `update.txt` | Only while an update of the app is under way: which files belong to it |
| `melonDS.log`, `stderr.log`, `stdout.log` | Logs, rewritten on every run; those of the run before are kept as `melonDS.prev.log`, `stderr.prev.log`, `stdout.prev.log`. If the app crashed or froze, `melonDS.log` says so near its top ("previous run: did NOT end normally", with the last line of the previous log): send both logs with a bug report |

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
| ZR | Fast-forward (hold, or toggle in settings); the speed it reaches is shown at the top right |
| Right stick, R Stick Click | Move a pointer over the touch screen, and touch there (Settings > Input > Right stick pointer turns it off) |
| L Stick Click | Blow into the microphone (hold): the sound of blowing in place of the Switch's microphone |

All buttons and hotkeys can be remapped in Settings > Input, for all games or (except the in-game menu's) for one game in
its own settings; the first row, Button layout, shows what every button does. The last row of every settings category puts
the whole category back to its defaults, or in a game's own settings removes that game's values.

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

The devkit versions the releases are built with are listed in `tools/switch2-devkit.txt` (`[local]` and `[ounce]`);
`tools/switch2-devkit.sh check` compares yours with them. For every push to `main` and every pull request, GitHub
Actions checks that the code also builds with ounce-devkit's reference toolchain: devkitPro's
`devkitpro/devkita64:20260219` image (devkitA64 r29) with the same `[ounce]` packages
(`.github/workflows/build-ubuntu.yml`). Its `.nro` is kept as the run's artifact; releases are built locally and
tested on the console.

The desktop (Qt) frontend is still in the tree and builds as in upstream; see [BUILD.md](BUILD.md).

Development helpers for a device connected over MTP from WSL: `tools/switch2-push.sh` uploads the built `.nro` (or,
with `-f FOLDER`, any file to `sdmc:/switch/FOLDER/`), `tools/switch2-fetch.sh` fetches logs and the config.
`tools/net-echo.ps1` (run in Windows) is the PC side of the network probe that `debug.net_probe = 1` in `config.ini`
turns on (see `NetProbe.h`).

## Credits

- The [melonDS](https://github.com/melonDS-emu/melonDS) team (Arisotura and contributors) for the emulator this port
  is built on
- [ounce-devkit](https://github.com/ouncebrew/ounce-devkit) for the Switch 2 homebrew toolchain
- [melonDS Android](https://github.com/rafaelvcaetano/melonDS-android) for the `SaveManager` design
- [Kaizhar](https://github.com/wowilookgood/kaizhar) (wowilookgood, GPLv2 or later), a 3DS emulator for the Switch 2
  based on Azahar and Citra, for the right stick's touch pointer: how it moves and its styles
- Icon `res/switch2/icon.jpg` from [melonDS-switch](https://github.com/eadmaster/melonDS-switch) (made by daedra000)
- [Noto Sans](https://fonts.google.com/noto/specimen/Noto+Sans) (SIL Open Font License), bundled in `res/switch2/fonts/`
- [stb_truetype and stb_image](https://github.com/nothings/stb) by Sean Barrett, for font rasterization and the
  pictures of achievements
- [miniz](https://github.com/richgel999/miniz) by Rich Geldreich and contributors (MIT), for reading zip files
- [curl](https://curl.se) by Daniel Stenberg and contributors (curl license), for HTTPS, in devkitPro's build for the
  Switch
- [rcheevos](https://github.com/RetroAchievements/rcheevos) by the RetroAchievements team (MIT), for achievements
- [ENet](http://enet.bespin.org) by Lee Salzman (MIT), for local multiplayer over the LAN (as in upstream melonDS)
- The OSD font of the melonDS Qt frontend, used for the performance overlay
- [Kenney](https://kenney.nl) for the menu click (`click_003` of Interface Sounds, CC0) and the button symbols in
  Settings > Input (Input Prompts, CC0)
- [RetroArch's assets](https://github.com/libretro/retroarch-assets) by the libretro team
  ([CC BY 4.0](https://creativecommons.org/licenses/by/4.0/)) for the sound of an unlocked achievement (`unlock.ogg`,
  added by meleu; made mono here)
- From upstream melonDS: Martin for GBAtek, Cydrak for the extra 3D GPU research, limittox for the icon

### References

Projects studied as references while designing this port:

- [SW2PS2](https://github.com/Rodpad/SW2PS2) (Rodpad): Switch 2 platform behavior under kaiHEN, JIT memory, CPU/GPU
  clock control, vsync-driven pacing with audio rate control, frame delay, drawing the UI directly with GL
- The Switch 1 melonDS ports: RSDuck's port and [eadmaster's fork](https://github.com/eadmaster/melonDS-switch)
  (library and pause menu layout, 8 save-state slots with undo), and Hydr8gon's port (touch-driven menus, system theme)
- [ArcDelta/melonDS](https://github.com/ArcDelta/melonDS) (Gheovgos's `switch-new` with eadmaster's hotkey
  remapping): default hotkeys and hotkey remapping
- [melonDS-switch2](https://github.com/ac1dburnz/melonDS-switch2) (ac1dburnz): an earlier Switch 2 port on the
  melonDS 0.8.3 core
- [WatermelonDS](https://github.com/SapphireRhodonite/WatermelonDS) (SapphireRhodonite): melonDS for Android, for local
  wireless that does not wait for each reply (WMService) and two ways to save CPU time (the scheduler's next event,
  clipping)
- [moonlight-nx2](https://gitlab.com/Azkali/moonlight-nx2) (Azkali): settings screen design (categories, one-line
  descriptions, per-app overrides, confirmations that default to Cancel)
- retroarch-s2 (RetroArch for Switch 2): 1080p output in both handheld and docked mode

## License

[![GNU GPLv3 Image](https://www.gnu.org/graphics/gplv3-127x51.png)](http://www.gnu.org/licenses/gpl-3.0.en.html)

melonDS NX2, like melonDS, is free software: you can redistribute it and/or modify it under the terms of the GNU
General Public License as published by the Free Software Foundation, either version 3 of the License, or (at your
option) any later version.

### External

- Images used in the Qt Input Config Dialog: see `src/frontend/qt_sdl/InputConfig/resources/LICENSE.md`
- Noto Sans: SIL Open Font License, see `res/switch2/fonts/`
- miniz: MIT License, see `src/frontend/switch2/third_party/miniz/LICENSE`
- rcheevos: MIT License, see `src/frontend/switch2/third_party/rcheevos/LICENSE`
- ENet: MIT License, see `src/frontend/switch2/third_party/enet/LICENSE`
