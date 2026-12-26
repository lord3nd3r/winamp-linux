cmake_minimum_required(VERSION 3.16)
# Numeric version for CMake/CPack; full label lives in src/constants.h
# and must match the release tag being cut (v1.5.3 → 1.5.3).
# C is required so Qt6's FindThreads dependency works on older CMake (e.g. Ubuntu 22.04 / Debian bookworm).
project(Winamp VERSION 1.5.3 LANGUAGES C CXX)
set(WINAMP_VERSION_FULL "1.5.3")

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)

set(QT_REQUIRED_COMPONENTS Core Gui Widgets Multimedia MultimediaWidgets OpenGL Network)

# Prefer Qt6, but support Qt5 as a fallback.
find_package(Qt6 QUIET COMPONENTS ${QT_REQUIRED_COMPONENTS} OpenGLWidgets Test)
if(Qt6_FOUND)
    set(QT_PACKAGE Qt6)
    set(QT_DBUS_FOUND_VAR Qt6DBus_FOUND)
    find_package(Qt6 REQUIRED COMPONENTS ${QT_REQUIRED_COMPONENTS} OpenGLWidgets Test)
    find_package(Qt6 COMPONENTS DBus QUIET)
    message(STATUS "Using Qt6")
else()
    set(QT_PACKAGE Qt5)
    set(QT_DBUS_FOUND_VAR Qt5DBus_FOUND)
    find_package(Qt5 REQUIRED COMPONENTS ${QT_REQUIRED_COMPONENTS} Test)
    find_package(Qt5 COMPONENTS DBus QUIET)
    message(STATUS "Using Qt5")
endif()

# DBus for MPRIS2 media player desktop integration (optional)
if(QT_PACKAGE STREQUAL "Qt6" AND ${QT_DBUS_FOUND_VAR})
    message(STATUS "Qt6 DBus found — MPRIS2 media player integration enabled")
elseif(QT_PACKAGE STREQUAL "Qt6")
    message(STATUS "Qt6 DBus not found — MPRIS2 disabled (media keys won't work)")
else()
    message(STATUS "Qt5 build selected — MPRIS2 integration is disabled on Qt5")
endif()

# projectM — Milkdrop-compatible visualization engine
# Install: sudo apt-get install libprojectm-dev projectm-data
# pkg-config, not find_library: a cached PROJECTM_LIB path stays stale after
# the library moves until the user deletes CMakeCache.txt.

# TagLib — ID3v1/v2 + multi-format tag read/write (Winamp 2.x File Info)
find_package(PkgConfig REQUIRED)
pkg_check_modules(TAGLIB REQUIRED IMPORTED_TARGET taglib)
pkg_check_modules(PROJECTM REQUIRED IMPORTED_TARGET libprojectM)

# Skin packs (.wsz / .zip / .wal) are unzipped in-process. zlib is enough;
# the unzip program is not a runtime dependency.
find_package(ZLIB REQUIRED)

add_executable(winamp
    src/main.cpp
    src/winamp_window.h
    src/modern_player.cpp
    src/winamp_bitmaps.h
    src/compat.h
    src/eq_dsp.h
    src/constants.h
    src/translator.h
    src/bookmark_manager.h
    src/recent_files.h
    src/dialogs.h
    src/tag_metadata.h
    src/tag_metadata.cpp
    src/preferences.h
    src/preferences.cpp
    src/modern_skin.h
    src/playlist.h
    src/playlist.cpp
    src/equalizer.h
    src/equalizer.cpp
    src/video.h
    src/video.cpp
    src/milkdrop.h
    src/media_library.h
    src/mpris2_adaptors.h
    src/python_plugin.h
    src/python_plugin.cpp
    src/tui.h
    src/tui.cpp
    src/cue_sheet.h
    src/cue_sheet.cpp
    src/global_hotkeys.h
    src/global_hotkeys.cpp
    src/disc.h
    src/disc.cpp
    src/chiptune_player.h
    src/chiptune_player.cpp
)

# Compiler warnings
target_compile_options(winamp PRIVATE
    -Wall -Wextra -Wpedantic
    -Wno-unused-parameter
)

# Hardening flags
target_compile_options(winamp PRIVATE
    -fstack-protector-strong
)
# Arch makepkg already passes -D_FORTIFY_SOURCE=3. Defining 2 as well
# makes GCC 16 warn that the macro is redefined.
if(NOT CMAKE_CXX_FLAGS MATCHES "_FORTIFY_SOURCE")
    target_compile_definitions(winamp PRIVATE _FORTIFY_SOURCE=2)
endif()

# Python plugins run in an out-of-process host (python3 + JSON-RPC).
# No embedded interpreter / pybind11 link required.
find_package(Python3 COMPONENTS Interpreter REQUIRED)

target_link_libraries(winamp
    ${QT_PACKAGE}::Core
    ${QT_PACKAGE}::Gui
    ${QT_PACKAGE}::Widgets
    ${QT_PACKAGE}::Multimedia
    ${QT_PACKAGE}::MultimediaWidgets
    ${QT_PACKAGE}::OpenGL
    ${QT_PACKAGE}::Network
    PkgConfig::PROJECTM
    PkgConfig::TAGLIB
    ZLIB::ZLIB
)

if(QT_PACKAGE STREQUAL "Qt6")
    target_link_libraries(winamp
        Qt6::OpenGLWidgets
    )
endif()

# Optional: libavutil lets us quiet FFmpeg's own stderr chatter (Qt's FFmpeg backend
# uses the same system library). Without it that output just stays.
pkg_check_modules(AVUTIL IMPORTED_TARGET libavutil)
pkg_check_modules(XCB xcb xcb-keysyms)

# Optical discs are optional. The player builds and the menu items stay
# disabled when a library is missing. -DENABLE_DISC=OFF skips the search.
option(ENABLE_DISC "Look for optional CD, DVD, and Blu-ray libraries" ON)
if(ENABLE_DISC)
    pkg_check_modules(CDIO IMPORTED_TARGET libcdio)
    pkg_check_modules(CDIO_PARANOIA IMPORTED_TARGET libcdio_paranoia)
    pkg_check_modules(DVDREAD IMPORTED_TARGET dvdread)
    pkg_check_modules(DVDNAV IMPORTED_TARGET dvdnav)
    pkg_check_modules(BLURAY IMPORTED_TARGET libbluray)
endif()
if(AVUTIL_FOUND)
    target_link_libraries(winamp PkgConfig::AVUTIL)
    target_compile_definitions(winamp PRIVATE HAVE_AVUTIL)
    message(STATUS "libavutil found - HAVE_AVUTIL")
else()
    message(STATUS "libavutil not found - HAVE_AVUTIL disabled")
endif()

if(QT_PACKAGE STREQUAL "Qt6" AND ${QT_DBUS_FOUND_VAR})
    target_link_libraries(winamp
        ${QT_PACKAGE}::DBus
    )
    target_compile_definitions(winamp PRIVATE QT_DBUS_LIB)
endif()
if(XCB_FOUND)
    target_compile_definitions(winamp PRIVATE HAVE_XCB_HOTKEYS)
    target_include_directories(winamp PRIVATE ${XCB_INCLUDE_DIRS})
    target_link_libraries(winamp ${XCB_LIBRARIES})
endif()

function(winamp_link_disc target)
    set(scope PRIVATE)
    if(ARGV1 STREQUAL "PLAIN")
        set(scope "")
    endif()
    if(CDIO_FOUND)
        target_link_libraries(${target} ${scope} PkgConfig::CDIO)
        target_compile_definitions(${target} PRIVATE HAVE_CDIO)
    endif()
    if(CDIO_PARANOIA_FOUND)
        target_link_libraries(${target} ${scope} PkgConfig::CDIO_PARANOIA)
        target_compile_definitions(${target} PRIVATE HAVE_CDIO_PARANOIA)
    endif()
    if(DVDREAD_FOUND)
        target_link_libraries(${target} ${scope} PkgConfig::DVDREAD)
        target_compile_definitions(${target} PRIVATE HAVE_DVDREAD)
    endif()
    if(DVDNAV_FOUND)
        target_link_libraries(${target} ${scope} PkgConfig::DVDNAV)
        target_compile_definitions(${target} PRIVATE HAVE_DVDNAV)
    endif()
    if(BLURAY_FOUND)
        target_link_libraries(${target} ${scope} PkgConfig::BLURAY)
        target_compile_definitions(${target} PRIVATE HAVE_BLURAY)
    endif()
endfunction()
if(CDIO_FOUND)
    message(STATUS "libcdio found - audio CD TOC")
endif()
if(CDIO_PARANOIA_FOUND)
    message(STATUS "libcdio_paranoia found - CD audio reading")
endif()
if(DVDREAD_FOUND)
    message(STATUS "libdvdread found - DVD")
endif()
if(DVDNAV_FOUND)
    message(STATUS "libdvdnav found - DVD chapters")
endif()
if(BLURAY_FOUND)
    message(STATUS "libbluray found - Blu-ray")
endif()
winamp_link_disc(winamp PLAIN)

# Chiptune and tracker playback are optional. Each library can be enabled
# independently; -DENABLE_CHIPTUNE=OFF skips all three.
option(ENABLE_CHIPTUNE "Look for optional chiptune and tracker libraries (libopenmpt, libgme, libsidplayfp)" ON)
if(ENABLE_CHIPTUNE)
    pkg_check_modules(OPENMPT IMPORTED_TARGET libopenmpt)
    pkg_check_modules(GME IMPORTED_TARGET libgme)
    pkg_check_modules(SIDPLAYFP IMPORTED_TARGET libsidplayfp)
endif()

function(winamp_link_chiptune target)
    set(scope PRIVATE)
    if(ARGV1 STREQUAL "PLAIN")
        set(scope "")
    endif()
    if(OPENMPT_FOUND)
        target_link_libraries(${target} ${scope} PkgConfig::OPENMPT)
        target_compile_definitions(${target} PRIVATE WINAMP_HAVE_OPENMPT)
    endif()
    if(GME_FOUND)
        target_link_libraries(${target} ${scope} PkgConfig::GME)
        target_compile_definitions(${target} PRIVATE WINAMP_HAVE_GME)
    endif()
    if(SIDPLAYFP_FOUND)
        target_link_libraries(${target} ${scope} PkgConfig::SIDPLAYFP)
        target_compile_definitions(${target} PRIVATE WINAMP_HAVE_SIDPLAYFP)
    endif()
endfunction()
if(OPENMPT_FOUND)
    message(STATUS "libopenmpt found - tracker module playback enabled (WINAMP_HAVE_OPENMPT)")
else()
    message(STATUS "libopenmpt not found - tracker module playback disabled")
endif()
if(GME_FOUND)
    message(STATUS "libgme found - console/VGM chiptune playback enabled (WINAMP_HAVE_GME)")
else()
    message(STATUS "libgme not found - console/VGM chiptune playback disabled")
endif()
if(SIDPLAYFP_FOUND)
    message(STATUS "libsidplayfp found - Commodore 64 SID playback enabled (WINAMP_HAVE_SIDPLAYFP)")
else()
    message(STATUS "libsidplayfp not found - Commodore 64 SID playback disabled")
endif()
winamp_link_chiptune(winamp PLAIN)

configure_file(packaging/linux/winamp.metainfo.xml.in
               packaging/linux/winamp.metainfo.xml
               @ONLY)

install(TARGETS winamp RUNTIME DESTINATION bin)
install(DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/avs/" DESTINATION libexec/winamp/avs
        USE_SOURCE_PERMISSIONS OPTIONAL FILES_MATCHING
        PATTERN "winamp-avs" PATTERN "*.avs" PATTERN "libavs.so" PATTERN "LICENSE.TXT")
install(FILES winamp.desktop DESTINATION share/applications)
install(DIRECTORY skins/ DESTINATION share/winamp/skins)
install(DIRECTORY assets/ DESTINATION share/winamp/resource)
install(DIRECTORY lang/ DESTINATION share/winamp/lang)
# Themed hicolor icon (PNGs extracted from assets/WinampIcon.ico) so menu/panel
# implementations that only resolve icon *names* (not arbitrary absolute
# paths embedded in a .desktop's Icon= key) can still find the app icon.
install(DIRECTORY icons/ DESTINATION share/icons)
install(FILES "${CMAKE_CURRENT_BINARY_DIR}/packaging/linux/winamp.metainfo.xml"
        DESTINATION share/metainfo
        RENAME io.github.lord3nd3r.winamp.metainfo.xml)

# Testing
enable_testing()

add_executable(winamp_tests
    tests/test_eq_dsp.cpp
)
target_link_libraries(winamp_tests PRIVATE
    ${QT_PACKAGE}::Core
    ${QT_PACKAGE}::Test
)
add_test(NAME eq_dsp_test COMMAND winamp_tests)

add_executable(playlist_tests
    tests/test_playlist.cpp
    src/playlist.cpp
    src/cue_sheet.cpp
    src/disc.cpp
    src/chiptune_player.cpp
    src/equalizer.cpp
    src/preferences.cpp
    src/video.cpp
    src/tag_metadata.cpp
    src/dialogs.h
)
target_link_libraries(playlist_tests PRIVATE
    ${QT_PACKAGE}::Core
    ${QT_PACKAGE}::Gui
    ${QT_PACKAGE}::Widgets
    ${QT_PACKAGE}::Multimedia
    ${QT_PACKAGE}::MultimediaWidgets
    ${QT_PACKAGE}::OpenGL
    ${QT_PACKAGE}::Network
    ${QT_PACKAGE}::Test
    PkgConfig::TAGLIB
    ZLIB::ZLIB
)
if(QT_PACKAGE STREQUAL "Qt6")
    target_link_libraries(playlist_tests PRIVATE Qt6::OpenGLWidgets)
endif()
winamp_link_disc(playlist_tests)
winamp_link_chiptune(playlist_tests)
add_test(NAME playlist_test COMMAND playlist_tests)

add_executable(playback_tests
    tests/test_playback.cpp
    src/playlist.cpp
    src/equalizer.cpp
    src/preferences.cpp
    src/video.cpp
    src/tag_metadata.cpp
    src/dialogs.h
    src/winamp_window.h
    src/modern_player.cpp
    src/media_library.h
    src/mpris2_adaptors.h
    src/milkdrop.h
    src/cue_sheet.cpp
    src/global_hotkeys.cpp
    src/disc.cpp
    src/chiptune_player.cpp
)
target_link_libraries(playback_tests PRIVATE
    ${QT_PACKAGE}::Core
    ${QT_PACKAGE}::Gui
    ${QT_PACKAGE}::Widgets
    ${QT_PACKAGE}::Multimedia
    ${QT_PACKAGE}::MultimediaWidgets
    ${QT_PACKAGE}::OpenGL
    ${QT_PACKAGE}::Network
    ${QT_PACKAGE}::Test
    PkgConfig::PROJECTM
    PkgConfig::TAGLIB
    ZLIB::ZLIB
)
if(QT_PACKAGE STREQUAL "Qt6")
    target_link_libraries(playback_tests PRIVATE Qt6::OpenGLWidgets)
endif()
if(QT_PACKAGE STREQUAL "Qt6" AND ${QT_DBUS_FOUND_VAR})
    target_link_libraries(playback_tests PRIVATE ${QT_PACKAGE}::DBus)
    target_compile_definitions(playback_tests PRIVATE QT_DBUS_LIB)
endif()
if(XCB_FOUND)
    target_compile_definitions(playback_tests PRIVATE HAVE_XCB_HOTKEYS)
    target_include_directories(playback_tests PRIVATE ${XCB_INCLUDE_DIRS})
    target_link_libraries(playback_tests PRIVATE ${XCB_LIBRARIES})
endif()
winamp_link_disc(playback_tests)
winamp_link_chiptune(playback_tests)
add_test(NAME playback_test COMMAND playback_tests)

add_executable(tag_metadata_tests
    tests/test_tag_metadata.cpp
    src/tag_metadata.cpp
    src/chiptune_player.cpp
)
target_link_libraries(tag_metadata_tests PRIVATE
    ${QT_PACKAGE}::Core
    ${QT_PACKAGE}::Multimedia
    ${QT_PACKAGE}::Test
    PkgConfig::TAGLIB
)
winamp_link_chiptune(tag_metadata_tests)
add_test(NAME tag_metadata_test COMMAND tag_metadata_tests)

add_executable(chiptune_tests
    tests/test_chiptune.cpp
    src/chiptune_player.cpp
    src/tag_metadata.cpp
)
target_link_libraries(chiptune_tests PRIVATE
    ${QT_PACKAGE}::Core
    ${QT_PACKAGE}::Multimedia
    ${QT_PACKAGE}::Test
    PkgConfig::TAGLIB
)
winamp_link_chiptune(chiptune_tests)
add_test(NAME chiptune_test COMMAND chiptune_tests)

# CPack Packaging
# Override from CI with e.g. -DWINAMP_DISTRO_ID=ubuntu-24.04 -DCPACK_GENERATOR="DEB;TGZ"
set(CPACK_PACKAGE_NAME "winamp")
set(CPACK_PACKAGE_VENDOR "lord3nd3r")
set(CPACK_PACKAGE_CONTACT "lord3nd3r <https://github.com/lord3nd3r/winamp-linux>")
set(CPACK_PACKAGE_VERSION "${WINAMP_VERSION_FULL}")
set(CPACK_PACKAGE_DESCRIPTION_SUMMARY "Classic Winamp media player for Linux (${WINAMP_VERSION_FULL})")
set(CPACK_PACKAGE_HOMEPAGE_URL "https://github.com/lord3nd3r/winamp-linux")
set(CPACK_RESOURCE_FILE_LICENSE "${CMAKE_SOURCE_DIR}/LICENSE.md")

if(NOT DEFINED WINAMP_DISTRO_ID OR WINAMP_DISTRO_ID STREQUAL "")
    set(WINAMP_DISTRO_ID "linux")
endif()
set(CPACK_SYSTEM_NAME "${WINAMP_DISTRO_ID}")
set(CPACK_PACKAGE_FILE_NAME "winamp-${WINAMP_VERSION_FULL}-${WINAMP_DISTRO_ID}")

# Default generators; CI sets DEB / RPM / TGZ per distro family.
if(NOT CPACK_GENERATOR)
    set(CPACK_GENERATOR "DEB;TGZ")
endif()

# Debian / Ubuntu
set(CPACK_DEBIAN_PACKAGE_VERSION "${WINAMP_VERSION_FULL}")
set(CPACK_DEBIAN_PACKAGE_SHLIBDEPS ON)
set(CPACK_DEBIAN_PACKAGE_SECTION "sound")
set(CPACK_DEBIAN_PACKAGE_PRIORITY "optional")
set(CPACK_DEBIAN_FILE_NAME "${CPACK_PACKAGE_FILE_NAME}.deb")

# Fedora / openSUSE / RHEL-family
set(CPACK_RPM_PACKAGE_LICENSE "GPL-2.0-or-later")
set(CPACK_RPM_PACKAGE_GROUP "Applications/Multimedia")
set(CPACK_RPM_PACKAGE_AUTOREQ ON)
set(CPACK_RPM_PACKAGE_AUTOPROV ON)
set(CPACK_RPM_FILE_NAME "${CPACK_PACKAGE_FILE_NAME}.rpm")

include(CPack)


