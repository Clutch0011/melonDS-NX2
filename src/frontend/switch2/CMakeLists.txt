# Nintendo Switch 2 frontend, built with ounce-devkit (libounce + OunceVK).
#
# Configure from the repository root with the CMakeLists preset "switch2", or:
#   cmake -S . -B build-switch2 \
#       -DCMAKE_TOOLCHAIN_FILE=$DEVKITPRO/libounce/cmake/Switch2.cmake
#   cmake --build build-switch2 -j
# The result is build-switch2/melonDS-NX2.nro.

set(SOURCES_SWITCH2
    main.cpp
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
    RomInfo.cpp
    Theme.cpp
    UiFont.cpp
    UiFonts.c
    UiImages.c
    UiRender.cpp
    GameMenu.cpp
    SaveStates.cpp
    Lang.cpp
    Clock.cpp
    Power.cpp
    Canvas.cpp
    Log.cpp
    NetProbe.cpp
    Perf.cpp
    SaveManager.cpp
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

# OunceVK's libEGL (EGL + OpenGL through Zink) and libkaihen (the JIT's code
# memory hooks for libounce's Jit API) must come before libounce, which the
# toolchain appends as the standard library (-lnx).
target_link_libraries(melonDS-NX2 PRIVATE core EGL)
if (ENABLE_JIT)
    target_link_libraries(core PRIVATE kaihen)
    target_link_libraries(melonDS-NX2 PRIVATE kaihen)
endif()

# melonDS NX2's own version (the port's releases), apart from melonDS's
# (MELONDS_VERSION in version.h, the core it is built on).
set(MELONDS_NX2_VERSION "1.0-beta")
target_compile_definitions(melonDS-NX2 PRIVATE "MELONDS_NX2_VERSION=\"${MELONDS_NX2_VERSION}\"")

nx_generate_nacp(
    OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/melonDS-NX2.nacp"
    NAME "melonDS NX2"
    AUTHOR "Clutch0011"
    VERSION "${MELONDS_NX2_VERSION}"
)

nx_create_nro(melonDS-NX2
    OUTPUT "${CMAKE_BINARY_DIR}/melonDS-NX2.nro"
    ICON "${CMAKE_SOURCE_DIR}/res/switch2/icon.jpg"
    NACP "${CMAKE_CURRENT_BINARY_DIR}/melonDS-NX2.nacp"
)
