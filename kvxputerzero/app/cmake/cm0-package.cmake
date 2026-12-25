#
# SPDX-FileCopyrightText: 2026 M5Stack Technology CO LTD
#
# SPDX-License-Identifier: MIT
# Packaging and install layout for the device Debian builds. One package per
# device (KVX_DEVICE): "kvxputerzero" for the Cardputer Zero, "kvxputerzero-hackberry"
# for the HackberryPi CM5. Both install /usr/bin/kvxputerzero, so they conflict.

include(GNUInstallDirs)

if(KVX_DEVICE_HACKBERRY_CM5)
    set(APP_DISPLAY_NAME "kvxputerzero-hackberry")
    set(APP_OTHER_DEVICE_PACKAGE "kvxputerzero")
else()
    set(APP_DISPLAY_NAME "kvxputerzero")
    set(APP_OTHER_DEVICE_PACKAGE "kvxputerzero-hackberry")
endif()
# FORCE so bumping the string in-tree always wins over a stale CMakeCache entry.
set(APP_DEBIAN_REVISION "rev2" CACHE STRING "Debian package revision/vendor suffix" FORCE)
set(APP_DEBIAN_ARCHITECTURE "arm64" CACHE STRING "Debian package architecture")
# Deliberately a placeholder: the store rejects packages whose Maintainer is
# still a template/M5Stack identity, so set your own name and email here.
set(APP_MAINTAINER "kvx <kvx@users.noreply.github.com>")
if(KVX_DEVICE_HACKBERRY_CM5)
    set(APP_PACKAGE_DESCRIPTION "kvxputer toolkit for HackberryPi CM5 (720x720 touch UI)")
    # Runs as a desktop app inside the user's X11/Wayland session, not a system unit.
    set(_app_default_service OFF)
else()
    set(APP_PACKAGE_DESCRIPTION "kvxputer toolkit shell for Cardputer Zero")
    set(_app_default_service ON)
endif()
set(APP_INSTALL_SYSTEMD_SERVICE ${_app_default_service} CACHE BOOL "Install a systemd service file for embedded deployments")

set(APP_GENERATED_DIR "${CMAKE_CURRENT_BINARY_DIR}/generated/package")
if(KVX_DEVICE_HACKBERRY_CM5)
    configure_file(
        "${CMAKE_CURRENT_LIST_DIR}/templates/hackberry/kvxputerzero.desktop.in"
        "${APP_GENERATED_DIR}/${PROJECT_NAME}.desktop"
        @ONLY
    )
else()
    configure_file(
        "${CMAKE_CURRENT_LIST_DIR}/templates/app.desktop.in"
        "${APP_GENERATED_DIR}/${PROJECT_NAME}.desktop"
        @ONLY
    )
endif()

if(APP_INSTALL_SYSTEMD_SERVICE)
    configure_file(
        "${CMAKE_CURRENT_LIST_DIR}/templates/app.service.in"
        "${APP_GENERATED_DIR}/${PROJECT_NAME}.service"
        @ONLY
    )
endif()

set(_cm0_runtime_targets ${PROJECT_NAME})
if(NOT KVX_DEVICE_HACKBERRY_CM5)
    # Cap ST25 bring-up harness: Cardputer hardware only.
    list(APPEND _cm0_runtime_targets ${PROJECT_NAME}-nfctest)
endif()
if(TARGET ${PROJECT_NAME}-cli)
    list(APPEND _cm0_runtime_targets ${PROJECT_NAME}-cli)
endif()
install(TARGETS ${_cm0_runtime_targets}
    RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
)

install(TARGETS ${PROJECT_NAME}-wifimon
    RUNTIME DESTINATION ${CMAKE_INSTALL_LIBDIR}/kvxputerzero
)
install(TARGETS ${PROJECT_NAME}-blescan
    RUNTIME DESTINATION ${CMAKE_INSTALL_LIBDIR}/kvxputerzero
)
# USB gadget helpers only matter on boards with a device-mode USB port.
if(NOT KVX_DEVICE_HACKBERRY_CM5)
    install(TARGETS ${PROJECT_NAME}-hidgadget
        RUNTIME DESTINATION ${CMAKE_INSTALL_LIBDIR}/kvxputerzero
    )
    install(TARGETS ${PROJECT_NAME}-msgadget
        RUNTIME DESTINATION ${CMAKE_INSTALL_LIBDIR}/kvxputerzero
    )
    install(TARGETS ${PROJECT_NAME}-floppy
        RUNTIME DESTINATION ${CMAKE_INSTALL_LIBDIR}/kvxputerzero
    )
endif()
install(TARGETS ${PROJECT_NAME}-netdiag
    RUNTIME DESTINATION ${CMAKE_INSTALL_LIBDIR}/kvxputerzero
)
install(TARGETS ${PROJECT_NAME}-honeypot
    RUNTIME DESTINATION ${CMAKE_INSTALL_LIBDIR}/kvxputerzero
)

# The dlopen'd libcamera plugins (one per libcamera major.minor that was available
# at build time). Installed beside the helpers, matching the loader's search path in
# src/platform/camera_libcamera.cpp (/usr/lib/kvxputerzero/).
if(KVX_CAMERA_PLUGIN_TARGETS)
    install(TARGETS ${KVX_CAMERA_PLUGIN_TARGETS}
        LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}/kvxputerzero
    )
endif()

install(FILES "${CMAKE_CURRENT_SOURCE_DIR}/config/kvxputerzero.conf"
    DESTINATION "/etc"
)

install(DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/assets/audio/"
    DESTINATION "${CMAKE_INSTALL_DATADIR}/${APP_NAME}/audio"
    PATTERN ".DS_Store" EXCLUDE
)
install(DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/assets/fonts/"
    DESTINATION "${CMAKE_INSTALL_DATADIR}/${APP_NAME}/fonts"
    PATTERN ".DS_Store" EXCLUDE
)
install(DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/assets/i18n/"
    DESTINATION "${CMAKE_INSTALL_DATADIR}/${APP_NAME}/i18n"
    PATTERN ".DS_Store" EXCLUDE
)
install(DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/assets/images/"
    DESTINATION "${CMAKE_INSTALL_DATADIR}/${APP_NAME}/images"
    PATTERN ".DS_Store" EXCLUDE
)
install(DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/assets/pcconnect/"
    DESTINATION "${CMAKE_INSTALL_DATADIR}/${APP_NAME}/pcconnect"
    PATTERN ".DS_Store" EXCLUDE
)
# Bundled periodic-table data (read-only), resolved at runtime as files/elements.json.
install(FILES "${CMAKE_CURRENT_SOURCE_DIR}/assets/files/elements.json"
    DESTINATION "${CMAKE_INSTALL_DATADIR}/${APP_NAME}/files"
)
# Bundled CVE/CVSS pack (read-only), resolved at runtime as files/cve_kev.json.
install(FILES "${CMAKE_CURRENT_SOURCE_DIR}/assets/files/cve_kev.json"
    DESTINATION "${CMAKE_INSTALL_DATADIR}/${APP_NAME}/files"
)
# Generated MAC vendor table (built by the oui_table target; not the raw CSV).
if(DEFINED OUI_TABLE_BIN)
    install(FILES "${OUI_TABLE_BIN}"
        DESTINATION "${CMAKE_INSTALL_DATADIR}/${APP_NAME}/files"
    )
endif()
# Offline dictionary blob (built by dictionary_blob; always packaged like oui_table).
# Do not gate on EXISTS at configure time — the blob is produced during the build.
if(DEFINED DICT_BLOB_BIN)
    install(FILES "${DICT_BLOB_BIN}"
        DESTINATION "${CMAKE_INSTALL_DATADIR}/${APP_NAME}/files"
    )
endif()
# Bundled offline map packs / landmarks (built at compile time; do not gate on EXISTS).
if(DEFINED MAP_PACK_OUT_DIR)
    install(DIRECTORY "${MAP_PACK_OUT_DIR}/"
        DESTINATION "${CMAKE_INSTALL_DATADIR}/${APP_NAME}/maps/packs"
        FILES_MATCHING
        PATTERN "*.json"
        PATTERN "*.csv"
    )
endif()
if(DEFINED MAP_TILES_OUT_DIR)
    install(DIRECTORY "${MAP_TILES_OUT_DIR}/"
        DESTINATION "${CMAKE_INSTALL_DATADIR}/${APP_NAME}/maps/tiles"
        FILES_MATCHING
        PATTERN "*.mvt"
    )
endif()
if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/scripts/wordnet-license.txt")
    install(FILES "${CMAKE_CURRENT_SOURCE_DIR}/scripts/wordnet-license.txt"
        DESTINATION "${CMAKE_INSTALL_DOCDIR}"
        RENAME "wordnet-license.txt"
    )
endif()
if(NOT KVX_DEVICE_HACKBERRY_CM5)
    install(DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/assets/images/"
        DESTINATION "${CMAKE_INSTALL_DATADIR}/APPLaunch/share/images"
        FILES_MATCHING
        PATTERN "kvxputerzero*.png"
    )
endif()

if(KVX_DEVICE_HACKBERRY_CM5)
    # Desktop menu entry + icon; the same entry is offered for autostart
    # (cp /usr/share/kvxputerzero/autostart/kvxputerzero.desktop ~/.config/autostart/).
    install(FILES "${APP_GENERATED_DIR}/${PROJECT_NAME}.desktop"
        DESTINATION "${CMAKE_INSTALL_DATADIR}/applications"
    )
    install(FILES "${APP_GENERATED_DIR}/${PROJECT_NAME}.desktop"
        DESTINATION "${CMAKE_INSTALL_DATADIR}/${APP_NAME}/autostart"
    )
    install(FILES "${CMAKE_CURRENT_SOURCE_DIR}/assets/images/kvxputerzero.png"
        DESTINATION "${CMAKE_INSTALL_DATADIR}/pixmaps"
    )
    install(FILES "${CMAKE_CURRENT_LIST_DIR}/templates/hackberry/99-kvxputerzero-backlight.rules"
        DESTINATION "${CMAKE_INSTALL_LIBDIR}/udev/rules.d"
    )
else()
    install(FILES "${APP_GENERATED_DIR}/${PROJECT_NAME}.desktop"
        DESTINATION "${CMAKE_INSTALL_DATADIR}/APPLaunch/applications"
    )
endif()

if(APP_INSTALL_SYSTEMD_SERVICE)
    install(FILES "${APP_GENERATED_DIR}/${PROJECT_NAME}.service"
        DESTINATION "${CMAKE_INSTALL_LIBDIR}/systemd/system"
    )
endif()


install(FILES "${CMAKE_CURRENT_SOURCE_DIR}/README.md"
    DESTINATION "${CMAKE_INSTALL_DOCDIR}"
)
install(FILES "${CMAKE_CURRENT_SOURCE_DIR}/assets/fonts/LICENSE.txt"
    DESTINATION "${CMAKE_INSTALL_DOCDIR}"
    RENAME "third-party-assets-license.txt"
)

set(CPACK_GENERATOR "DEB")
set(CPACK_PACKAGING_INSTALL_PREFIX "/usr")
set(CPACK_OUTPUT_FILE_PREFIX "${CMAKE_CURRENT_SOURCE_DIR}/dist")
set(CPACK_PACKAGE_NAME "${APP_DISPLAY_NAME}")
set(CPACK_PACKAGE_VENDOR "${APP_MAINTAINER}")
set(CPACK_PACKAGE_CONTACT "${APP_MAINTAINER}")
set(CPACK_PACKAGE_DESCRIPTION_SUMMARY "${APP_PACKAGE_DESCRIPTION}")
set(CPACK_PACKAGE_VERSION "${PROJECT_VERSION}")
set(CPACK_PACKAGE_FILE_NAME "${APP_DISPLAY_NAME}_${PROJECT_VERSION}_${APP_DEBIAN_REVISION}_${APP_DEBIAN_ARCHITECTURE}")
set(CPACK_RESOURCE_FILE_LICENSE "${CMAKE_CURRENT_SOURCE_DIR}/assets/fonts/LICENSE.txt")

string(TOLOWER "${APP_DISPLAY_NAME}" APP_DEBIAN_PACKAGE_NAME)
string(REGEX REPLACE "[^a-z0-9+.-]" "-" APP_DEBIAN_PACKAGE_NAME "${APP_DEBIAN_PACKAGE_NAME}")
set(CPACK_DEBIAN_PACKAGE_NAME "${APP_DEBIAN_PACKAGE_NAME}")
set(CPACK_DEBIAN_PACKAGE_VERSION "${PROJECT_VERSION}")
set(CPACK_DEBIAN_PACKAGE_RELEASE "${APP_DEBIAN_REVISION}")
set(CPACK_DEBIAN_PACKAGE_ARCHITECTURE "${APP_DEBIAN_ARCHITECTURE}")
set(CPACK_DEBIAN_PACKAGE_MAINTAINER "${APP_MAINTAINER}")
set(CPACK_DEBIAN_PACKAGE_SECTION "utils")
set(CPACK_DEBIAN_PACKAGE_PRIORITY "optional")
# NOTE: no libcamera dependency on purpose. The main binary does not link
# libcamera — the CSI backend is a plugin (libkvxputerzero-camera.so) loaded with
# dlopen at runtime. Hard-depending on a specific libcamera package pinned its
# matching libcamera-ipa version, which collides as Raspberry Pi OS migrates
# 0.7 -> 0.8. libcamera is instead a Recommends: apt pulls whatever is current,
# the plugin uses it if the soname matches, and the app runs regardless.
# curl + mpv are required for World Radios (HTTPS directory + stream playback).
# Shipping them as Depends means installing the app package pulls them in — the
# user does not need a separate apt install.
set(APP_DEBIAN_DEPENDS "libc6, libstdc++6, libgcc-s1, libfreetype6, libpng16-16, libjpeg62-turbo, zlib1g, iw, iproute2, libcap2-bin, libbluetooth3, dosfstools, mtools, curl, mpv")
# Vision YOLOX: bundled onnxruntime (cp313) needs matching python3 + numpy + OpenMP.
# libgomp1 is required by the wheel; tesseract is optional OCR.
if(CMAKE_SYSTEM_PROCESSOR MATCHES "aarch64|arm64")
    string(APPEND APP_DEBIAN_DEPENDS ", python3 (>= 3.13), python3 (<< 3.14), python3-numpy, libgomp1")
endif()
set(CPACK_DEBIAN_PACKAGE_RECOMMENDS "libcamera0.8 | libcamera0.7 | libcamera0.6 | libcamera0.5 | libcamera0.4 | libcamera0.3 | libcamera0.2 | libcamera0.1 | libcamera0, tesseract-ocr")
if(FMT_INCLUDE_DIR AND FMT_LIBRARY)
    string(APPEND APP_DEBIAN_DEPENDS ", libfmt10")
endif()
if(APP_USE_SDL)
    string(APPEND APP_DEBIAN_DEPENDS ", libsdl2-2.0-0, pulseaudio-utils")
endif()
set(CPACK_DEBIAN_PACKAGE_CONFLICTS "${APP_OTHER_DEVICE_PACKAGE}")
set(CPACK_DEBIAN_PACKAGE_DEPENDS "${APP_DEBIAN_DEPENDS}")
set(CPACK_DEBIAN_PACKAGE_SHLIBDEPS OFF)
set(CPACK_DEBIAN_PACKAGE_CONTROL_STRICT_PERMISSION TRUE)

foreach(_ver_tgt ${PROJECT_NAME}_view ${PROJECT_NAME}_runners)
    if(TARGET ${_ver_tgt})
        target_compile_definitions(${_ver_tgt}
            PUBLIC
                KVX_APP_VERSION="${PROJECT_VERSION}"
                KVX_APP_REVISION="${APP_DEBIAN_REVISION}"
        )
    endif()
endforeach()

configure_file(
    "${CMAKE_CURRENT_LIST_DIR}/templates/conffiles.in"
    "${APP_GENERATED_DIR}/conffiles"
    @ONLY
)
configure_file(
    "${CMAKE_CURRENT_LIST_DIR}/templates/postinst.in"
    "${APP_GENERATED_DIR}/postinst"
    @ONLY
)
file(CHMOD "${APP_GENERATED_DIR}/postinst" PERMISSIONS OWNER_READ OWNER_WRITE OWNER_EXECUTE GROUP_READ GROUP_EXECUTE WORLD_READ WORLD_EXECUTE)
set(CPACK_DEBIAN_PACKAGE_CONTROL_EXTRA "${APP_GENERATED_DIR}/conffiles;${APP_GENERATED_DIR}/postinst")

# Bundled llama-server for on-device AI (aarch64 package builds only).
include("${CMAKE_CURRENT_LIST_DIR}/fetch_llama_server.cmake")

# Bundled onnxruntime Python module for Vision YOLOX (aarch64 package builds only).
include("${CMAKE_CURRENT_LIST_DIR}/fetch_onnxruntime.cmake")

install(PROGRAMS "${CMAKE_CURRENT_SOURCE_DIR}/assets/ai/yolox_detect.py"
    DESTINATION "${CMAKE_INSTALL_DATADIR}/${APP_NAME}/ai"
)

include(CPack)
