# melonDS NX2: differences from upstream

This file lists everything that behaves differently from upstream melonDS, and everything added that upstream does not
have. Use it as the reference when comparing results with melonDS on PC and when merging upstream. Update it whenever
something is added or changed.

- Base: upstream `master` 361ffa95 (2026-11-18). The About page and the log name it (`MELONDS_NX2_UPSTREAM` in
  `src/frontend/switch2/CMakeLists.txt`): update it with this line when merging upstream.
- When comparing with a PC release: the latest release 1.1 (2025-11-18) and older versions **do not have the new OpenGL
  2D renderer** (upstream #2553, merged 2026-01-31). In those releases, choosing OpenGL still draws 2D (layers, blending,
  brightness effects, capture) in software and only 3D on the GPU. This build draws 2D with GPU shaders too, so its
  drawing code differs from OpenGL in the PC release. For a like-for-like comparison, use an upstream `master` build on PC.
- "Log N" references point to measurements in the development notes (not part of this repository).

## 1. Core changes (upstream source files)

| File | Change | Effect on other platforms |
|---|---|---|
| `src/GPU.h` | Zero-initialize `VRAMCaptureBlockFlags[16]`. The GPU constructor calls `SyncAllVRAMCaptures` before a renderer exists, so a new console that received the previous console's memory made a null call with leftover capture flags; this fixes that (Log 31, 33) | Bug fix only, same behavior |
| `src/ARMJIT_Global.{h,cpp}` | Switch 2 JIT code memory: libounce Jit API (kaiHEN), separate staging (write) and execute addresses, `PublishCode`. No static 128 MiB array, no fault handler | Inside `__SWITCH2__` |
| `src/ARMJIT_A64/ARMJIT_Compiler.{h,cpp}` | Write code through the staging/execute addresses, publish thunks and blocks. The existing libnx (Switch 1) path is limited to `__SWITCH__ && !__SWITCH2__` (that path never built anyway because of the undefined `JitMemSize`) | Inside `__SWITCH2__` |
| `src/ARMJIT_Memory.cpp` | No fastmem (kaiHEN does not forward memory faults); emulated memory is a plain allocation; no exception handler or mapping syscalls. Fixes the existing typo `memory.UnmapFromRange` → `nds.JIT.Memory.UnmapFromRange` | Inside `__SWITCH2__`; the typo fix is a compile fix |
| `src/GPU2D_OpenGL.cpp` | `UpdateLayerConfig`: for a direct color bitmap BG, the VRAM range checked for changes (`BGVRAMRange[layer][3]`) is set after the size is doubled for two bytes per pixel. Before, only the first half of the bitmap was checked, so when a game rewrote only rows past it (256×256: rows 128 and below), the layer was not drawn again and those rows stayed stale. Seen in the Pokémon Black/White intro movie (a 15 fps movie double-buffered in two direct color BGs) as the screen cut horizontally with an older frame below. Found with a PC harness: the same breakage on llvmpipe, fixed by forcing VRAM dirty, then by this change (Log 47) | Bug fix in the upstream OpenGL 2D renderer (#2553); applies to every platform |
| `src/OpenGLSupport.{h,cpp}` | `OpenGL::ZeroToOneClipSpace` (default false): when on, `CompileVertexFragmentProgram` wraps the vertex shader's `main()` and appends `gl_Position.z = (z + w) / 2`. Combined with `glClipControl(GL_ZERO_TO_ONE)`, depth and clipping match the GL default rules. Workaround for a depth bug in the Switch 2 driver (section 2) | Same behavior while the flag is off |
| `CMakeLists.txt`, `CMakePresets.json` | With `NINTENDO_SWITCH2`: Qt and the GDB stub off, JIT on, add `src/frontend/switch2`, `switch2` preset | Other platforms keep their defaults |
| `src/net/libslirp/src/slirp.c` | `get_dns_addr_resolv_conf`: on Horizon (`__SWITCH__`) the interface index of a `nameserver addr%if` line is 0 instead of `if_nametoindex`, which libounce does not have (the function only reads `/etc/resolv.conf`, which the Switch has not) | None (`__SWITCH__` only) |
| `src/net/libslirp/src/misc.c` | `fork_exec_child_setup`: empty on Horizon as on Windows (no `setsid`/`sigprocmask`; the bundled glib shim never spawns a process) | None (`__SWITCH__` only) |
| `.github/workflows/` | Only `build-ubuntu.yml` is kept, rewritten to check that `melonDS-NX2.nro` builds in devkitPro's `devkitpro/devkita64:20260219` image (pinned by digest; devkitA64 r29, as ounce-devkit's own image) with the `[ounce]` packages pinned in `tools/switch2-devkit.txt`, the `switch2` preset; the .nro as an artifact (releases are built locally). The BSD, macOS and Windows workflows are removed | No CI builds of the desktop (Qt) frontend in this repository |

`tools/switch2-*.sh` (upload to the device, fetch logs) are development tools and do not affect behavior.

## 2. Features not in upstream

All of these live in the frontend (`src/frontend/switch2`). They change only timing, not emulation results (pixel values
on screen, audio samples). The one exception is audio output rate control, which shifts pitch by at most ±0.5%.

| Feature | Description | Location / evidence |
|---|---|---|
| GL early flush | With the OpenGL renderer, `glFlush` after the VBlank screen composition (line 192) and after the 3D start (line 215). Zink submits a frame's GL work only at a flush, so without this the GPU would start only at swap, after emulation has finished. Always on (no setting). 7 µs per call | `TimedGLRenderer` (Emulator.cpp), Log 30: compute 1× 54 → 60 fps |
| Frame queue `one frame` | Wait for the previous frame's GPU work (`glClientWaitSync`) before reading input. About 50 ms less input-to-screen latency than the driver's default queue | `Video::WaitPrevious`, Logs 10–13 |
| Frame delay auto | After the GPU wait and before reading input, sleep for the spare time (reading input later lowers latency) | `FrameDelay`, Log 14 |
| Audio output rate control | `vsync rate` pacing: a PI controller keeps the audio queue level on target by adjusting `SPU::SetOutputSkew` (upstream API) within ±0.5%. Inserts a short silence when the queue nearly runs dry, waits when it overflows | `Audio::Regulate`, Logs 7–8 |
| CPU and GPU clocks | When "Maximum" is chosen in the settings, clkrst sets CPU 1702 MHz / GPU 1389 MHz only while a game runs, and restores them afterwards. The GPU maximum applies only while a charger is connected: on battery it makes the system run the CPU and GPU at half speed (invisible to clkrst), so on battery the GPU stays at the system clock and follows the charger as it comes and goes (with a message). CPU maximum on battery does not cause this | `Clock`, `Power`, `applySettings` (main.cpp), Settings > Performance, Logs 38–42 |
| Asynchronous save writing | Collects game save changes and writes them from a separate thread 2 seconds later (melonDS Android's `SaveManager`) | `SaveManager` |
| RTC sync | Before each frame, if the DS clock is behind the Switch time (after a pause or HOME) or more than 1 second ahead, set it to the Switch time | `Emulator::SyncRTC`, Log 9 |
| GL depth mapping workaround | At startup, measure the depth mapping. If the driver applies the GL default [-1, 1] → [0, 1] mapping twice (zink + NVK in OunceVK, Mesa 26.2.2: z/w 0 → 0.75), switch to `glClipControl(GL_LOWER_LEFT, GL_ZERO_TO_ONE)` (which is correct) and have the core vertex shaders convert z themselves (`OpenGL::ZeroToOneClipSpace`). Kept only if a second measurement is correct. Restores GL-standard depth for the core's GL fog and edge marking (a workaround that makes the output match upstream) | `Video.cpp` `CheckDepthMapping`, Logs 34–35 |
| Save state thumbnails | A thumbnail for each of the 8 slots (`.mlN.thumb`). With OpenGL, the output texture is scaled down to 256×192 and read back | `SaveStates`, `Video::ReadTopScreen` |
| Interface languages | Menus in the eight languages of the DS's own settings (English, Japanese, French, German, Italian, Spanish, Simplified Chinese, Korean); System follows the console's language. ROM list titles come from the banner in the interface's language first. Translations made with an LLM | `Lang.*`, `Lang<Language>.inc`, `tools/switch2-lang-check.py` |
| Buttons turned with the screens | Settings > Display > Turn buttons too (off by default, may be set per game): with Rotation at 90/180/270°, the D-pad and A, B, X, Y turn with the screens (the Switch 1 port's table). Off, only the picture and touch turn, as in upstream | `RotateDSKeys` (main.cpp), `SettingId::RotateButtons` |
| A MAC address per console | The built-in (generated) firmware's MAC is a random `00:09:BF:xx:xx:xx` made once per console and kept in `config.ini` (`wifi.mac`), instead of upstream's fixed `00:09:BF:11:22:33` (Qt changes it only per instance on one PC), so that two Switches with the built-in firmware do not collide on the LAN. A dumped firmware keeps its own unless `wifi.mac_override = on` | `Network::NewMac`, `EnsureWifiMac` (main.cpp), `PrepareFirmware` (Emulator.cpp) |
| Menu sounds | A 10 ms click when the cursor moves to another item, or A, B, X, Y, + or − does something, in the library, the settings and the in-game menu (Settings > Interface > Menu sounds: off / quiet / normal / loud; upstream has no menu sounds). The sample is click_003 of Kenney's "Interface Sounds" (CC0). The audio thread mixes it over its output, with or without a game (a game is paused while its menus are open) | `UiSound`, `UiSoundData.h`, `Audio::Fill`, `MenuState` of `Library`, `SettingsScreen`, `GameMenu` |

## 3. Used differently from upstream, or left out

| Item | upstream (Qt) | This build |
|---|---|---|
| Renderer | Software / OpenGL / OpenGL compute | Software / OpenGL. Compute was left out because its GPU time is too high (Logs 25–29), so "high-resolution coordinates" (compute only) is also absent. It is still compiled in the core |
| JIT | Off by default, fastmem available | On by default, no fastmem (same results, only speed differs) |
| Software 3D | Threading is an option | Always on a separate thread |
| Wireless | Available | The internet only, for now (LAN play is planned): upstream's `src/net` is built without `Net_PCap` (no raw Ethernet) and `Netplay` (not in the Qt menu either), with ENet 1.3.18 bundled in `src/frontend/switch2/third_party/enet` (MIT; devkitPro has no package) and header shims for libslirp in `compat/slirp` (`sys/uio.h`, `sys/un.h`). `Network` shares the socket service (nxlink, the probe, wireless play). `MP_*` go to `MPInterface` (upstream's dummy: no LAN menu yet). `Net_*` go to `Net` through libslirp, always, as in upstream (no setting); upstream sets the driver up when the app starts, NX2 when the DS first sends a frame through melonAP (`Network::EnsureInternet` in `Net_SendPacket`: sockets, the Switch's connection, slirp, about 10 ms once), so that games that never go online pay nothing, and stops it when the game ends. When the Switch is not connected, or the start fails, a message says so (a failed start is not tried again during that game). Each second with traffic, a `net:` log line counts the receive checks and their time, the frames and bytes each way and the time of the sends; DHCP, DNS queries and answers, TCP connections and resets are described (at most 200 per start). DSi-mode Wi-Fi (DSi_NWifi) is upstream's and does not get past BlocksDS DSWiFi 0.4.2's start-up, as in upstream |
| Microphone | External microphone (the default, an SDL device of choice), noise or a WAV file while a hotkey is held, or nothing | Settings > Audio > Microphone (`mic.input`, per game): the Switch's microphone (the default; audin's default device, "BuiltInHeadset", the built-in microphone on the Switch 2; no device choice), the blowing sound only (the hotkey, as before), or off; no WAV file. The device is open only while the game uses the DS's microphone (`Mic_Start`/`Mic_Stop`), on a thread of its own (`Microphone`), which takes one channel (both are the same) and resamples 48 kHz to the core's rate (33513982/704 Hz), a little faster or slower by the queue's level as in the Qt frontend. The Switch's noise suppression takes a long blow away within 0.2 s (`docs/SWITCH2-MIC.md`), so the blowing hotkey also works with the Switch's microphone, in place of it while held (upstream ignores the hotkey with an external microphone). `debug.mic_probe = 1` (or `blow`) in config.ini runs the measurements of `MicProbe` |
| Firmware user settings | Written to the firmware; a dialog overrides them | Written as in upstream (`Emulator::OnFirmwareWrite`): a dumped firmware whole back into its file (`firmware.bin`, or the DSi firmware file), the built-in firmware's Wi-Fi settings (access points, WFC ID) in `wfcsettings.bin`. No override settings in the app (upstream's `Firmware.OverrideSettings`) |
| ROMs in archives | libarchive: `.zip`, `.7z`, `.rar`, `.tar`. A file dialog opens the archive and a list asks which ROM to load; the path is kept as `archive|file` (recent list) | `.zip` only (stored or deflated), read with [miniz](https://github.com/richgel999/miniz) 3.1.2 (MIT, `src/frontend/switch2/third_party/miniz`, with its own reading of the file and no writing). The library lists zips: one with a single DS ROM shows as that game, one with several opens like a folder. Same `zip|file` path (recent list, `config.ini` games keyed by game code as before) and the same file names as Qt: saves, states and cheats go next to the zip, named after the ROM inside. The ROM is unzipped into memory at start with a progress box, the CPU at its maximum clock meanwhile and the CRC checked with the ARMv8 CRC32 instructions (a 512 MB ROM in 2.5 s) (`Archive`, `Emulator::LoadROM`, `Library`, `RomInfoCache`; romcache.bin format 2) |
| Cheat import from usrcheat.dat | A file dialog picks the database; you choose the game entry and which codes to import, and whether to keep the old ones | Same parser (`ARDatabaseDAT`) and matching (game code + checksum). The database is looked for in the data folder, next to the ROM and in `sdmc:/`; the matching entry's codes all replace those of the `.mch` (after a confirmation when it has codes), and you switch codes on in the list (`Emulator::ImportCheats`) |
| DSi-only ROMs in DS mode | Starts any ROM in either mode (no check) | A ROM with unit code 3 (DSi only: DSiWare, DSi-only carts) is refused in DS mode, with a message to set Console to DSi. DS/DSi ROMs (unit code 2) start in DS mode even with a DSiWare title ID (00030004), which BlocksDS and devkitPro's ndstool give homebrew by default (`Emulator::LoadROM`) |

## 4. Screen output path (color-related)

- The screen shader outputs the texture color as is (`oColor = vec4(texture(...).rgb, 1.0)`), the same as the Qt
  frontend's screen shader.
- No sRGB conversion or gamma processing. The EGL window surface uses the default color space (linear);
  `GL_FRAMEBUFFER_SRGB` is not enabled.
- Software renderer: the core's BGRA framebuffer is uploaded to an RGBA8 texture. OpenGL: the core's output texture is
  drawn directly.
- Filtering: Settings > Display > Filtering (sharp = nearest, smooth = linear). Average brightness is unchanged.
- Output resolution 1080p (the handheld screen resolution); screen layout uses the same `ScreenLayout` as Qt.
