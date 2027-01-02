# Nintendo Switch 2 frontend, built with ounce-devkit (libounce + OunceVK).
#
# Configure from the repository root with the CMakeLists preset "switch2", or:
#   cmake -S . -B build-switch2 \
#       -DCMAKE_TOOLCHAIN_FILE=$DEVKITPRO/libounce/cmake/Switch2.cmake
#   cmake --build build-switch2 -j
# The result is build-switch2/melonDS-NX2.nro.

set(SOURCES_SWITCH2
    main.cpp
    AchievementList.cpp
    Achievements.cpp
    Badges.cpp
    ProgressTags.cpp
    UnlockCard.cpp
    Archive.cpp
    Platform.cpp
    Emulator.cpp
    Video.cpp
    FlipProbe.cpp
    FrameDelay.cpp
    Audio.cpp
    Input.cpp
    Library.cpp
    SettingsUi.cpp
    Config.cpp
    Controls.cpp
    ButtonMap.cpp
    Display.cpp
    RomInfo.cpp
    Theme.cpp
    Tilt.cpp
    Motion.cpp
    UiFont.cpp
    UiIcons.cpp
    UiSound.cpp
    TouchPointer.cpp
    TouchScroll.cpp
    UpdateNotice.cpp
    Updater.cpp
    UiFonts.c
    UiImages.c
    UiSounds.c
    UiRender.cpp
    GameMenu.cpp
    Question.cpp
    GbaAuto.cpp
    GbaPicker.cpp
    Http.cpp
    Json.cpp
    Keyboard.cpp
    ReleaseFeed.cpp
    ReleaseNotes.cpp
    Resume.cpp
    UserInfo.cpp
    PlayTime.cpp
    Favorites.cpp
    SaveStates.cpp
    Lang.cpp
    Clock.cpp
    Power.cpp
    Canvas.cpp
    Log.cpp
    MicProbe.cpp
    Microphone.cpp
    NetProbe.cpp
    Network.cpp
    OnlineProbe.cpp
    WirelessUi.cpp
    Perf.cpp
    RomFinder.cpp
    RomHash.cpp
    Rumble.cpp
    SafeFile.cpp
    SaveManager.cpp
    UsbLink.cpp
    TitleText.cpp
    Util.cpp

    ../ScreenLayout.cpp
    ../glad/glad.c
    third_party/miniz/miniz.c
)

add_executable(melonDS-NX2 ${SOURCES_SWITCH2})

target_compile_options(melonDS-NX2 PRIVATE -Wall)

target_include_directories(melonDS-NX2 PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}"
    "${CMAKE_SOURCE_DIR}/src"
    "${CMAKE_SOURCE_DIR}/src/frontend"
)

# miniz (zip reading, Archive.cpp): no stdio (Archive reads the file itself),
# no time, no writing, no zlib-style API, no CRC checks (Archive checks, and
# times it). The same options for the header in Archive.cpp: they change its
# structs. Its own warnings are not ours to fix.
set(MINIZ_OPTIONS MINIZ_NO_STDIO MINIZ_NO_TIME MINIZ_NO_DEFLATE_APIS MINIZ_NO_ZLIB_APIS
    MINIZ_NO_ZLIB_COMPATIBLE_NAMES MINIZ_DISABLE_ZIP_READER_CRC32_CHECKS)
set_source_files_properties(third_party/miniz/miniz.c PROPERTIES
    COMPILE_DEFINITIONS "${MINIZ_OPTIONS}" COMPILE_OPTIONS "-w")
set_source_files_properties(Archive.cpp PROPERTIES COMPILE_DEFINITIONS "${MINIZ_OPTIONS}")

# glad.c includes <dlfcn.h>, which Horizon does not have. The header in
# compat/ only satisfies the include; GL entry points come from
# eglGetProcAddress (see Video.cpp).
set_source_files_properties(../glad/glad.c PROPERTIES
    INCLUDE_DIRECTORIES "${CMAKE_CURRENT_SOURCE_DIR}/compat")

# The OpenGL renderers in the core include the GL declarations through
# MELONDS_GL_HEADER (see src/PlatformOGL.h).
set(MELONDS_GL_HEADER \"frontend/glad/glad.h\" CACHE STRING "Path to a header that contains OpenGL function and type declarations.")
target_compile_definitions(melonDS-NX2 PRIVATE MELONDS_GL_HEADER=${MELONDS_GL_HEADER})
if (ENABLE_OGLRENDERER)
    target_compile_definitions(core PUBLIC MELONDS_GL_HEADER=${MELONDS_GL_HEADER})
endif()

# Wireless (docs/SWITCH2-WIFI.md): upstream's src/net without Net_PCap (no
# raw Ethernet on the Switch) and Netplay (not in the Qt menu either), with
# ENet from third_party (devkitPro has no package; MIT, 1.3.18) and the
# bundled libslirp. ENet's own warnings are not ours to fix.
add_subdirectory(../../net/libslirp "${CMAKE_BINARY_DIR}/net/libslirp" EXCLUDE_FROM_ALL)
target_include_directories(slirp SYSTEM PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/compat/slirp")
add_library(enet STATIC
    third_party/enet/callbacks.c
    third_party/enet/compress.c
    third_party/enet/host.c
    third_party/enet/list.c
    third_party/enet/packet.c
    third_party/enet/peer.c
    third_party/enet/protocol.c
    third_party/enet/unix.c
)
target_include_directories(enet PUBLIC third_party/enet/include)
# What ENet's own CMake would find on Horizon (libounce has them all); poll
# rather than select.
target_compile_definitions(enet PRIVATE HAS_POLL=1 HAS_FCNTL=1 HAS_INET_PTON=1 HAS_INET_NTOP=1
    HAS_MSGHDR_FLAGS=1 HAS_SOCKLEN_T=1 HAS_GETADDRINFO=1 HAS_GETNAMEINFO=1)
target_compile_options(enet PRIVATE -w)
add_library(net-utils STATIC
    ../../net/Net.cpp
    ../../net/Net_Slirp.cpp
    ../../net/PacketDispatcher.cpp
    ../../net/LocalMP.cpp
    ../../net/LAN.cpp
    ../../net/MPInterface.cpp
)
target_include_directories(net-utils PUBLIC ../../net ../..)
target_link_libraries(net-utils PUBLIC slirp enet)

# RetroAchievements (Achievements.cpp): rcheevos 12.5.0 (MIT) from
# third_party, only what the client needs: no disc images, no zips, no
# threads (everything runs on the main thread). One line differs from the
# original: see [NX2: ...] in rc_client.c.
set(RCHEEVOS third_party/rcheevos)
add_library(rcheevos STATIC
    ${RCHEEVOS}/src/rc_client.c
    ${RCHEEVOS}/src/rc_compat.c
    ${RCHEEVOS}/src/rc_util.c
    ${RCHEEVOS}/src/rc_version.c
    ${RCHEEVOS}/src/rapi/rc_api_common.c
    ${RCHEEVOS}/src/rapi/rc_api_info.c
    ${RCHEEVOS}/src/rapi/rc_api_runtime.c
    ${RCHEEVOS}/src/rapi/rc_api_user.c
    ${RCHEEVOS}/src/rcheevos/alloc.c
    ${RCHEEVOS}/src/rcheevos/condition.c
    ${RCHEEVOS}/src/rcheevos/condset.c
    ${RCHEEVOS}/src/rcheevos/consoleinfo.c
    ${RCHEEVOS}/src/rcheevos/format.c
    ${RCHEEVOS}/src/rcheevos/lboard.c
    ${RCHEEVOS}/src/rcheevos/memref.c
    ${RCHEEVOS}/src/rcheevos/operand.c
    ${RCHEEVOS}/src/rcheevos/richpresence.c
    ${RCHEEVOS}/src/rcheevos/runtime.c
    ${RCHEEVOS}/src/rcheevos/runtime_progress.c
    ${RCHEEVOS}/src/rcheevos/trigger.c
    ${RCHEEVOS}/src/rcheevos/value.c
    ${RCHEEVOS}/src/rhash/hash.c
    ${RCHEEVOS}/src/rhash/hash_rom.c
    ${RCHEEVOS}/src/rhash/md5.c
)
target_include_directories(rcheevos PUBLIC ${RCHEEVOS}/include PRIVATE ${RCHEEVOS}/src)
target_compile_definitions(rcheevos PUBLIC RC_STATIC RC_NO_THREADS
    PRIVATE RC_HASH_NO_DISC RC_HASH_NO_ENCRYPTED RC_HASH_NO_ZIP)
target_compile_options(rcheevos PRIVATE -w)

# HTTPS (Http.cpp): devkitPro's curl from the Switch 1 portlibs, whose TLS is
# the console's ssl service. It is built for libnx and uses only calls that
# libounce has too.
find_path(SWITCH_CURL_INCLUDE NAMES curl/curl.h REQUIRED)
find_library(SWITCH_CURL_LIBRARY NAMES curl REQUIRED)
find_library(SWITCH_ZLIB_LIBRARY NAMES z REQUIRED)
set_source_files_properties(Http.cpp PROPERTIES INCLUDE_DIRECTORIES "${SWITCH_CURL_INCLUDE}")

# OunceVK's libEGL (EGL + OpenGL through Zink) and libkaihen (the JIT's code
# memory hooks for libounce's Jit API) must come before libounce, which the
# toolchain appends as the standard library (-lnx).
target_link_libraries(melonDS-NX2 PRIVATE core net-utils rcheevos "${SWITCH_CURL_LIBRARY}" "${SWITCH_ZLIB_LIBRARY}" EGL)
if (ENABLE_JIT)
    target_link_libraries(core PRIVATE kaihen)
    target_link_libraries(melonDS-NX2 PRIVATE kaihen)
endif()

# melonDS NX2's own version (the port's releases), apart from melonDS's
# (MELONDS_VERSION in version.h, the core it is built on).
set(MELONDS_NX2_VERSION "5.0")
# The upstream master commit the core is based on (SWITCH2-UPSTREAM.md,
# "Base"); update both when merging upstream. melonDS's own version number
# (MELONDS_VERSION, 1.1) stays at its last release between releases, so the
# About page and the log name this commit instead.
set(MELONDS_NX2_UPSTREAM "068ef390")
target_compile_definitions(melonDS-NX2 PRIVATE
    "MELONDS_NX2_VERSION=\"${MELONDS_NX2_VERSION}\""
    "MELONDS_NX2_UPSTREAM=\"${MELONDS_NX2_UPSTREAM}\"")

# Another name tells a test build apart in the loader's list.
set(SWITCH2_APP_NAME "melonDS NX2" CACHE STRING "The app's name in the loader")
nx_generate_nacp(
    OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/melonDS-NX2.nacp"
    NAME "${SWITCH2_APP_NAME}"
    AUTHOR "Clutch0011"
    VERSION "${MELONDS_NX2_VERSION}"
)

nx_create_nro(melonDS-NX2
    OUTPUT "${CMAKE_BINARY_DIR}/melonDS-NX2.nro"
    ICON "${CMAKE_SOURCE_DIR}/res/switch2/icon.jpg"
    NACP "${CMAKE_CURRENT_BINARY_DIR}/melonDS-NX2.nacp"
)
