#
# SPDX-FileCopyrightText: 2026 M5Stack Technology CO LTD
#
# SPDX-License-Identifier: MIT
#

cmake_minimum_required(VERSION 3.31)

project(kvxputerzero VERSION 0.1.2 LANGUAGES C CXX)

# C++20: the app uses std::span. The device libcamera is 0.7 and uses libcamera::Span.
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_POLICY_VERSION_MINIMUM 3.5)

# CMake configure options

# USE_DESKTOP: whether to build desktop emulator, useful when you want preview with LVGL simulator
# For instance, '-DUSE_DESKTOP=OFF' suggest building for CM0
set(USE_DESKTOP ON CACHE BOOL "Build the desktop emulator target with LVGL SDL support")
set(APP_NAME "${PROJECT_NAME}" CACHE STRING "Application name used for installed asset lookup")
set(APP_ASSETS_ROOT "" CACHE PATH "Optional runtime assets root. Expected subdirectories include fonts/")
set(APP_CONFIG_FILE "" CACHE FILEPATH "Application config file; defaults to the repository file on desktop and /etc/kvxputerzero.conf on device")
set(APP_KEY_INPUT_DEVICE "" CACHE STRING "Optional Linux evdev keyboard/keypad device path, e.g. /dev/input/event0")
# CardputerZero exposes the SPI panel as /dev/fb1 with a stable /dev/fb_lcd symlink.
# Runtime init still falls back through fb_lcd → fb1 → fb0 if this path is missing.
set(APP_FRAMEBUFFER_DEVICE "/dev/fb_lcd" CACHE STRING "Linux framebuffer device path used by embedded builds")
set(APP_DRM_DEVICE "/dev/dri/card0" CACHE STRING "Linux DRM device path used when APP_USE_DRM=ON")
set(APP_DRM_CONNECTOR_ID "-1" CACHE STRING "DRM connector id used when APP_USE_DRM=ON; -1 auto-selects")
set(APP_USE_DRM OFF CACHE BOOL "Enable LVGL Linux DRM/KMS backend for embedded Linux builds")
set(CM0_ALLOW_FETCH_DEPS ON CACHE BOOL "Allow downloading missing CM0 BSP/dependencies during cross builds")

# Target device and UI size profile. One codebase, one package per device:
#   cardputer-zero  320x170 compact UI, fbdev/DRM, evdev keypad, SPI/I2C Caps
#   hackberry-cm5   720x720 large touch UI, fullscreen SDL window under X11/Wayland
# KVX_UI_PROFILE defaults from the device; set it to try the large UI in the
# desktop simulator (USE_DESKTOP=ON, KVX_UI_PROFILE=large).
set(KVX_DEVICE "cardputer-zero" CACHE STRING "Target device: cardputer-zero | hackberry-cm5")
set_property(CACHE KVX_DEVICE PROPERTY STRINGS cardputer-zero hackberry-cm5)
set(KVX_UI_PROFILE "" CACHE STRING "UI size profile: compact | large (empty = device default)")
set_property(CACHE KVX_UI_PROFILE PROPERTY STRINGS "" compact large)

if(KVX_DEVICE STREQUAL "cardputer-zero")
    set(KVX_DEVICE_HACKBERRY_CM5 0)
    set(_kvx_default_profile compact)
    set(APP_USE_SDL OFF)
elseif(KVX_DEVICE STREQUAL "hackberry-cm5")
    set(KVX_DEVICE_HACKBERRY_CM5 1)
    set(_kvx_default_profile large)
    # The Hackberry runs the real Linux code paths, drawn into an SDL window.
    if(USE_DESKTOP)
        message(FATAL_ERROR "KVX_DEVICE=hackberry-cm5 is a device build: configure with -DUSE_DESKTOP=OFF "
                            "(or use the hackberrycm5 preset).")
    endif()
    set(APP_USE_SDL ON)
    if(APP_USE_DRM)
        message(FATAL_ERROR "KVX_DEVICE=hackberry-cm5 draws through SDL; APP_USE_DRM must be OFF.")
    endif()
else()
    message(FATAL_ERROR "Unknown KVX_DEVICE '${KVX_DEVICE}' (expected cardputer-zero or hackberry-cm5)")
endif()

if(NOT KVX_UI_PROFILE)
    set(KVX_UI_PROFILE_EFFECTIVE ${_kvx_default_profile})
else()
    set(KVX_UI_PROFILE_EFFECTIVE ${KVX_UI_PROFILE})
endif()
if(KVX_UI_PROFILE_EFFECTIVE STREQUAL "large")
    set(KVX_UI_LARGE 1)
elseif(KVX_UI_PROFILE_EFFECTIVE STREQUAL "compact")
    set(KVX_UI_LARGE 0)
else()
    message(FATAL_ERROR "Unknown KVX_UI_PROFILE '${KVX_UI_PROFILE}' (expected compact or large)")
endif()
# The SDL host window (desktop_simulator_frame) serves the simulator and SDL devices.
if(USE_DESKTOP OR APP_USE_SDL)
    set(KVX_SDL_HOST 1)
else()
    set(KVX_SDL_HOST 0)
endif()
message(STATUS "kvxputerzero device: ${KVX_DEVICE}, UI profile: ${KVX_UI_PROFILE_EFFECTIVE}, SDL host: ${KVX_SDL_HOST}")

# Global so every target (lvgl's lv_conf.h included) sees the same profile.
add_compile_definitions(
    KVX_DEVICE_HACKBERRY_CM5=${KVX_DEVICE_HACKBERRY_CM5}
    KVX_UI_LARGE=${KVX_UI_LARGE}
    KVX_SDL_HOST=${KVX_SDL_HOST}
)
# Export compile commands
# Used for IDE IntelliSense
set(CMAKE_EXPORT_COMPILE_COMMANDS ON CACHE BOOL "Export compile_commands.json" FORCE)

if(NOT APP_CONFIG_FILE)
    if(USE_DESKTOP)
        set(APP_CONFIG_FILE "${CMAKE_CURRENT_SOURCE_DIR}/config/kvxputerzero.conf")
    else()
        set(APP_CONFIG_FILE "/etc/kvxputerzero.conf")
    endif()
endif()


include(FetchContent)


# lvgl - main ui framework
set(CONFIG_LV_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(CONFIG_LV_BUILD_DEMOS    OFF CACHE BOOL "" FORCE)
set(LV_BUILD_CONF_PATH "${PROJECT_SOURCE_DIR}/src/config/lv_conf.h" CACHE PATH "" FORCE)

# Manually download LVGL dependencies
FetchContent_Declare(
    lvgl
    GIT_REPOSITORY https://github.com/lvgl/lvgl.git
    GIT_TAG        v9.5.0
    GIT_SHALLOW    TRUE
)
FetchContent_GetProperties(lvgl)
if(NOT lvgl_POPULATED)
    if(POLICY CMP0169)
        cmake_policy(PUSH)
        cmake_policy(SET CMP0169 OLD)
    endif()
    FetchContent_Populate(lvgl)
    if(POLICY CMP0169)
        cmake_policy(POP)
    endif()
endif()
add_subdirectory("${lvgl_SOURCE_DIR}" "${lvgl_BINARY_DIR}" EXCLUDE_FROM_ALL)
set(LVGL_SOURCE_DIR "${lvgl_SOURCE_DIR}")
get_filename_component(LVGL_INCLUDE_PARENT "${LVGL_SOURCE_DIR}" DIRECTORY)

# other misc dependencies
# desktop builds
if(USE_DESKTOP)
    message(STATUS "Configuring DESKTOP build")

    # =========================
    # PNG
    # =========================
    find_package(PNG REQUIRED)

    # =========================
    # JPEG (platform abstraction handled by package manager)
    # =========================
    find_package(JPEG REQUIRED)

    if(TARGET libjpeg-turbo::libjpeg-turbo)
        set(JPEG_TARGET libjpeg-turbo::libjpeg-turbo)
    elseif(TARGET JPEG::JPEG)
        set(JPEG_TARGET JPEG::JPEG)
    else()
        message(FATAL_ERROR "No JPEG provider found")
    endif()

    # =========================
    # Freetype
    # =========================

    find_package(Freetype REQUIRED)
    # =========================
    # SDL2
    # =========================
    find_package(SDL2 CONFIG REQUIRED)

    # =========================
    # fmt
    # =========================
    find_package(fmt CONFIG REQUIRED)

    # =========================
    # ZLIB
    # =========================
    find_package(ZLIB REQUIRED)

    # =========================
    # Link safely
    # =========================
    set(LVGL_DESKTOP_DEPS
        ZLIB::ZLIB
        PNG::PNG
        ${JPEG_TARGET}
        Freetype::Freetype
        SDL2::SDL2
    )

    foreach(dep IN LISTS LVGL_DESKTOP_DEPS)
        if(TARGET ${dep})
            target_link_libraries(lvgl PUBLIC ${dep})
        endif()
    endforeach()

    if(SDL2_FOUND AND NOT TARGET SDL2::SDL2)
        target_include_directories(lvgl PUBLIC ${SDL2_INCLUDE_DIRS})
        target_link_libraries(lvgl PUBLIC ${SDL2_LIBRARIES})
    endif()

    set(KVX_HAVE_LIBCAMERA 0)
    target_compile_definitions(lvgl PUBLIC USE_DESKTOP=1 KVX_HAVE_LIBCAMERA=0)
    
    if(MSVC)
        target_compile_options(lvgl PUBLIC /utf-8)
    endif()

# Cross builds
# This search individual dependencies from the BSP folder
# and add to the target
# this may not be the good way...
else()
    message(STATUS "Configuring CM0/aarch64 Linux build")

    if(NOT CM0_SDK_ROOT OR NOT EXISTS "${CM0_SDK_ROOT}")
        message(FATAL_ERROR
            "CM0 SDK sysroot not found or invalid.\n"
            "The cp0 toolchain should download the BSP before project() runs, "
            "or configure with -DCM0_SDK_ROOT=<path_to_sdk_sysroot>."
        )
    endif()

    if(CMAKE_SYSROOT)
        set(CM0_SYSROOT "${CMAKE_SYSROOT}")
    else()
        set(CM0_SYSROOT "${CM0_SDK_ROOT}")
    endif()
    if(NOT CM0_MULTIARCH)
        set(CM0_MULTIARCH "aarch64-linux-gnu")
    endif()
    message(STATUS "Using CM0 SDK root: ${CM0_SDK_ROOT}")
    message(STATUS "Using CM0 dependency root: ${CM0_SYSROOT}")

    set(CM0_INCLUDE_HINTS
        "${CM0_SYSROOT}/usr/include/${CM0_MULTIARCH}"
        "${CM0_SYSROOT}/usr/include"
        "${CM0_SYSROOT}/usr/local/include"
        "${CM0_SYSROOT}/include/${CM0_MULTIARCH}"
        "${CM0_SYSROOT}/include"
    )
    set(CM0_LIBRARY_HINTS
        "${CM0_SYSROOT}/usr/lib/${CM0_MULTIARCH}"
        "${CM0_SYSROOT}/usr/lib"
        "${CM0_SYSROOT}/usr/local/lib/${CM0_MULTIARCH}"
        "${CM0_SYSROOT}/usr/local/lib"
        "${CM0_SYSROOT}/lib/${CM0_MULTIARCH}"
        "${CM0_SYSROOT}/lib"
    )

    function(cm0_find_header out_var header_name)
        find_path(${out_var}
            NAMES ${header_name}
            HINTS ${ARGN}
            NO_DEFAULT_PATH
        )
        set(${out_var} "${${out_var}}" PARENT_SCOPE)
    endfunction()

    function(cm0_find_library out_var)
        find_library(${out_var}
            NAMES ${ARGN}
            HINTS ${CM0_LIBRARY_HINTS}
            NO_DEFAULT_PATH
        )
        set(${out_var} "${${out_var}}" PARENT_SCOPE)
    endfunction()

    function(cm0_add_imported_library target_name library_path include_dirs)
        if(NOT TARGET ${target_name})
            add_library(${target_name} UNKNOWN IMPORTED)
            set_target_properties(${target_name} PROPERTIES
                IMPORTED_LOCATION "${library_path}"
                INTERFACE_INCLUDE_DIRECTORIES "${include_dirs}"
            )
        endif()
    endfunction()

    # Display backend, DRM is optional. All lookups stay inside the BSP sysroot.
    if(APP_USE_DRM)
        cm0_find_header(DRM_XF86_INCLUDE_DIR xf86drm.h
            "${CM0_SYSROOT}/usr/include"
            "${CM0_SYSROOT}/usr/include/libdrm"
        )
        cm0_find_header(DRM_XF86_MODE_INCLUDE_DIR xf86drmMode.h
            "${CM0_SYSROOT}/usr/include"
            "${CM0_SYSROOT}/usr/include/libdrm"
        )
        cm0_find_header(DRM_MODE_INCLUDE_DIR drm.h
            "${CM0_SYSROOT}/usr/include/drm"
            "${CM0_SYSROOT}/usr/include/libdrm"
            "${CM0_SYSROOT}/usr/include"
        )
        cm0_find_library(DRM_LIBRARY drm drm.so.2)

        if(NOT DRM_XF86_INCLUDE_DIR
           OR NOT DRM_XF86_MODE_INCLUDE_DIR
           OR NOT DRM_MODE_INCLUDE_DIR
           OR NOT DRM_LIBRARY)
            message(FATAL_ERROR
                "APP_USE_DRM=ON but libdrm headers/library were not found in BSP sysroot.\n"
                "Provide them in ${CM0_SYSROOT} or disable with -DAPP_USE_DRM=OFF."
            )
        endif()
        cm0_add_imported_library(CM0::DRM "${DRM_LIBRARY}"
            "${DRM_XF86_INCLUDE_DIR};${DRM_XF86_MODE_INCLUDE_DIR};${DRM_MODE_INCLUDE_DIR}"
        )
        message(STATUS "CM0 DRM display support enabled")
    endif()

    # Native device builds use the host's own -dev packages: report them all at once.
    if(KVX_DEVICE_HACKBERRY_CM5)
        set(_kvx_missing_pkgs "")
        foreach(_pair IN ITEMS
                "SDL2/SDL.h|libsdl2-dev"
                "freetype2/ft2build.h|libfreetype-dev"
                "png.h|libpng-dev"
                "jpeglib.h|libjpeg62-turbo-dev"
                "zlib.h|zlib1g-dev"
                "bluetooth/hci.h|libbluetooth-dev"
                "systemd/sd-bus.h|libsystemd-dev")
            string(REPLACE "|" ";" _pair "${_pair}")
            list(GET _pair 0 _hdr)
            list(GET _pair 1 _pkg)
            if(NOT EXISTS "${CM0_SYSROOT}/usr/include/${_hdr}"
               AND NOT EXISTS "${CM0_SYSROOT}/usr/include/${CM0_MULTIARCH}/${_hdr}")
                list(APPEND _kvx_missing_pkgs ${_pkg})
            endif()
        endforeach()
        find_program(_kvx_ninja ninja)
        if(NOT _kvx_ninja)
            list(APPEND _kvx_missing_pkgs ninja-build)
        endif()
        if(_kvx_missing_pkgs)
            list(JOIN _kvx_missing_pkgs " " _kvx_missing_str)
            message(FATAL_ERROR "Missing build dependencies for hackberry-cm5. Install them with:\n"
                                "  sudo apt install ${_kvx_missing_str}")
        endif()
    endif()

    # SDL host window (KVX_DEVICE=hackberry-cm5).
    if(APP_USE_SDL)
        cm0_find_header(SDL2_INCLUDE_DIR SDL.h
            "${CM0_SYSROOT}/usr/include/SDL2"
        )
        cm0_find_library(SDL2_LIBRARY SDL2 SDL2-2.0 libSDL2-2.0.so.0)
        if(NOT SDL2_INCLUDE_DIR OR NOT SDL2_LIBRARY)
            message(FATAL_ERROR
                "APP_USE_SDL=ON but SDL2 headers/library were not found in ${CM0_SYSROOT}.\n"
                "On the device run: sudo apt install libsdl2-dev")
        endif()
        cm0_add_imported_library(CM0::SDL2 "${SDL2_LIBRARY}" "${SDL2_INCLUDE_DIR}")
        message(STATUS "SDL2 host window enabled: ${SDL2_LIBRARY}")
    endif()

    cm0_find_header(FREETYPE_INCLUDE_DIR ft2build.h
        "${CM0_SYSROOT}/usr/include/freetype2"
        "${CM0_SYSROOT}/usr/include"
    )
    cm0_find_library(FREETYPE_LIBRARY freetype)
    if(NOT FREETYPE_INCLUDE_DIR OR NOT FREETYPE_LIBRARY)
        message(FATAL_ERROR "Missing Freetype header/library in BSP sysroot: ${CM0_SYSROOT}")
    endif()
    cm0_add_imported_library(CM0::Freetype "${FREETYPE_LIBRARY}" "${FREETYPE_INCLUDE_DIR}")

    cm0_find_header(PNG_INCLUDE_DIR png.h
        "${CM0_SYSROOT}/usr/include/libpng16"
        "${CM0_SYSROOT}/usr/include/libpng"
        "${CM0_SYSROOT}/usr/include"
    )
    cm0_find_library(PNG_LIBRARY png16 png)
    if(NOT PNG_INCLUDE_DIR OR NOT PNG_LIBRARY)
        message(FATAL_ERROR "Missing PNG header/library in BSP sysroot: ${CM0_SYSROOT}")
    endif()
    cm0_add_imported_library(CM0::PNG "${PNG_LIBRARY}" "${PNG_INCLUDE_DIR}")

    cm0_find_header(JPEG_INCLUDE_DIR jpeglib.h
        "${CM0_SYSROOT}/usr/include"
    )
    cm0_find_library(JPEG_LIBRARY jpeg)
    if(NOT JPEG_INCLUDE_DIR OR NOT JPEG_LIBRARY)
        message(FATAL_ERROR "Missing JPEG header/library in BSP sysroot: ${CM0_SYSROOT}")
    endif()
    cm0_add_imported_library(CM0::JPEG "${JPEG_LIBRARY}" "${JPEG_INCLUDE_DIR}")

    # CSI camera via libcamera. libcamera is NOT linked into the main binary; it is
    # built as one dlopen'd plugin per libcamera major.minor (see the plugin targets
    # further down), so a single package works across the Raspberry Pi OS libcamera
    # migration (0.7, 0.8, ...). Every libcamera "tree" found here becomes a plugin.
    #
    # A tree is "tag|include_dir|libcamera.so|libcamera-base.so|std_span". Sources:
    #   * the BSP sysroot (whatever libcamera.so.0.N it ships), and
    #   * any extra tree dropped under .cache/libcamera/<ver>/ (e.g. pulled 0.8 libs
    #     via scripts/fetch_libcamera.sh) so you can target a newer device image.
    set(KVX_HAVE_LIBCAMERA 0)
    set(KVX_LIBCAMERA_TREES "")

    # Collect candidate roots: the BSP sysroot first, then every .cache/libcamera/* dir.
    set(_kvx_cam_roots "${CM0_SYSROOT}")
    file(GLOB _kvx_cam_extra LIST_DIRECTORIES true "${CMAKE_CURRENT_SOURCE_DIR}/.cache/libcamera/*")
    foreach(_root IN LISTS _kvx_cam_extra)
        if(IS_DIRECTORY "${_root}")
            list(APPEND _kvx_cam_roots "${_root}")
        endif()
    endforeach()

    foreach(_root IN LISTS _kvx_cam_roots)
        set(_libdir "${_root}/usr/lib/${CM0_MULTIARCH}")
        # Pick the real versioned soname file (libcamera.so.0.N), not the .so/.so.0.N.0 symlinks.
        file(GLOB _cands "${_libdir}/libcamera.so.[0-9].[0-9]" "${_libdir}/libcamera.so.[0-9][0-9].[0-9]")
        foreach(_lib IN LISTS _cands)
            string(REGEX MATCH "libcamera\\.so\\.([0-9]+\\.[0-9]+)$" _m "${_lib}")
            if(NOT _m)
                continue()
            endif()
            set(_ver "${CMAKE_MATCH_1}")
            set(_base "${_libdir}/libcamera-base.so.${_ver}")
            # Header layout differs: BSP keeps camera.h under usr/include/libcamera/;
            # upstream -dev keeps it under usr/include/libcamera/libcamera/.
            set(_inc "")
            if(EXISTS "${_root}/usr/include/libcamera/libcamera/camera.h")
                set(_inc "${_root}/usr/include/libcamera")
            elseif(EXISTS "${_root}/usr/include/libcamera/camera.h")
                set(_inc "${_root}/usr/include")
            endif()
            if(_inc AND EXISTS "${_lib}" AND EXISTS "${_base}")
                # libcamera dropped its own Span for std::span at 0.8.
                set(_stdspan 0)
                if(_ver VERSION_GREATER_EQUAL "0.8")
                    set(_stdspan 1)
                endif()
                list(APPEND KVX_LIBCAMERA_TREES "${_ver}|${_inc}|${_lib}|${_base}|${_stdspan}")
                set(KVX_HAVE_LIBCAMERA 1)
                message(STATUS "libcamera plugin tree: ${_ver} (${_lib})")
            endif()
        endforeach()
    endforeach()

    list(REMOVE_DUPLICATES KVX_LIBCAMERA_TREES)
    if(NOT KVX_HAVE_LIBCAMERA)
        message(STATUS "no libcamera found (BSP or .cache/libcamera) — CSI camera backend disabled")
    endif()

    cm0_find_header(ZLIB_INCLUDE_DIR zlib.h
        "${CM0_SYSROOT}/usr/include"
    )
    cm0_find_library(ZLIB_LIBRARY z)
    if(NOT ZLIB_INCLUDE_DIR OR NOT ZLIB_LIBRARY)
        message(FATAL_ERROR "Missing ZLIB header/library in BSP sysroot: ${CM0_SYSROOT}")
    endif()
    cm0_add_imported_library(ZLIB::ZLIB "${ZLIB_LIBRARY}" "${ZLIB_INCLUDE_DIR}")

    set(CM0_MULTIARCH_INCLUDE_DIRS)
    foreach(CM0_INCLUDE_DIR IN ITEMS
            "${CM0_SYSROOT}/usr/include/${CM0_MULTIARCH}"
            "${CM0_SYSROOT}/include/${CM0_MULTIARCH}")
        if(EXISTS "${CM0_INCLUDE_DIR}/bits/timesize.h" OR EXISTS "${CM0_INCLUDE_DIR}/bits/wordsize.h")
            list(APPEND CM0_MULTIARCH_INCLUDE_DIRS "${CM0_INCLUDE_DIR}")
            message(STATUS "Found multiarch include: ${CM0_INCLUDE_DIR}")
        endif()
    endforeach()
    list(REMOVE_DUPLICATES CM0_MULTIARCH_INCLUDE_DIRS)

    cm0_find_header(FMT_INCLUDE_DIR fmt/format.h
        "${CM0_SYSROOT}/usr/include"
    )
    cm0_find_library(FMT_LIBRARY fmt libfmt.so.10 libfmt.so.10.1.0)
    if(FMT_INCLUDE_DIR AND FMT_LIBRARY)
        cm0_add_imported_library(fmt::fmt "${FMT_LIBRARY}" "${FMT_INCLUDE_DIR}")
    elseif(CM0_ALLOW_FETCH_DEPS)
        message(STATUS "Missing fmt in BSP sysroot, fetching from GitHub because CM0_ALLOW_FETCH_DEPS=ON")
        FetchContent_Declare(
            fmt
            GIT_REPOSITORY https://github.com/fmtlib/fmt.git
            GIT_TAG        10.1.1
            GIT_SHALLOW    TRUE
        )
        set(FMT_INSTALL OFF CACHE BOOL "Disable fmt install rules for app packages" FORCE)
        set(FMT_TEST OFF CACHE BOOL "Disable fmt tests" FORCE)
        set(FMT_DOC OFF CACHE BOOL "Disable fmt docs" FORCE)
        FetchContent_MakeAvailable(fmt)
        if(TARGET fmt)
            target_include_directories(fmt SYSTEM BEFORE PRIVATE ${CM0_MULTIARCH_INCLUDE_DIRS})
        endif()
        if(TARGET fmt AND NOT TARGET fmt::fmt)
            add_library(fmt::fmt ALIAS fmt)
        endif()
    else()
        message(FATAL_ERROR
            "Missing fmt header/library in BSP sysroot: ${CM0_SYSROOT}\n"
            "Install/copy fmt into the BSP, or reconfigure with -DCM0_ALLOW_FETCH_DEPS=ON."
        )
    endif()

    set_target_properties(CM0::PNG PROPERTIES INTERFACE_LINK_LIBRARIES ZLIB::ZLIB)
    set_target_properties(CM0::Freetype PROPERTIES INTERFACE_LINK_LIBRARIES "CM0::PNG;ZLIB::ZLIB")

    cm0_find_library(PTHREAD_LIBRARY pthread libpthread.so.0 libpthread.a)
    cm0_find_library(M_LIBRARY m libm.so libm.so.6 libm.a)
    if(NOT PTHREAD_LIBRARY)
        message(FATAL_ERROR "Missing pthread library in BSP sysroot: ${CM0_SYSROOT}")
    endif()
    if(NOT M_LIBRARY)
        message(FATAL_ERROR "Missing math library in BSP sysroot: ${CM0_SYSROOT}")
    endif()

    set(PLATFORM_INCLUDE_DIR ${CM0_MULTIARCH_INCLUDE_DIRS})
    set(PLATFORM_LIBS ${PTHREAD_LIBRARY} ${M_LIBRARY})

    set(LVGL_INCLUDE_DIR
        ${FREETYPE_INCLUDE_DIR}
        ${PNG_INCLUDE_DIR}
        ${JPEG_INCLUDE_DIR}
        ${ZLIB_INCLUDE_DIR}
    )
    set(LVGL_LIBS
        CM0::Freetype
        CM0::PNG
        CM0::JPEG
        ZLIB::ZLIB
    )
    if(APP_USE_DRM)
        list(APPEND LVGL_INCLUDE_DIR
            ${DRM_XF86_INCLUDE_DIR}
            ${DRM_XF86_MODE_INCLUDE_DIR}
            ${DRM_MODE_INCLUDE_DIR}
        )
        list(APPEND LVGL_LIBS CM0::DRM)
    endif()

    list(REMOVE_DUPLICATES PLATFORM_INCLUDE_DIR)
    list(REMOVE_DUPLICATES PLATFORM_LIBS)
    list(REMOVE_DUPLICATES LVGL_INCLUDE_DIR)
    list(REMOVE_DUPLICATES LVGL_LIBS)

    target_compile_definitions(lvgl
        PUBLIC
            USE_DESKTOP=0
            APP_USE_DRM=$<BOOL:${APP_USE_DRM}>
            KVX_HAVE_LIBCAMERA=${KVX_HAVE_LIBCAMERA}
    )

    # fix: issue of compiling lvgl on gcc >= 15.0
    if (CMAKE_C_COMPILER_ID STREQUAL "GNU")
        # GCC version is available in CMAKE_C_COMPILER_VERSION
        if (CMAKE_C_COMPILER_VERSION VERSION_GREATER_EQUAL 15.0)
            target_compile_options(lvgl PRIVATE -Wno-stringop-overflow)
        endif()
    endif()

    target_include_directories(lvgl
        PUBLIC
            ${LVGL_INCLUDE_DIR}
            ${PLATFORM_INCLUDE_DIR}
    )

    target_link_libraries(lvgl
        PUBLIC
            ${LVGL_LIBS}
            ${PLATFORM_LIBS}
    )

endif()



# ====================================================
# Platform sources
# ====================================================
# Create application platform sources and static library.
# LVGL-facing input/screenshot live in core so CLI can link platform without LVGL.
file(GLOB_RECURSE PLATFORM_SOURCES CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/src/platform/*.c"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/platform/*.cpp"
)
list(FILTER PLATFORM_SOURCES EXCLUDE REGEX ".*/linux_input\\.cpp$")
list(FILTER PLATFORM_SOURCES EXCLUDE REGEX ".*/screenshot_service\\.cpp$")
list(FILTER PLATFORM_SOURCES EXCLUDE REGEX ".*/pointer_map\\.cpp$")

# Embed the Mountable ISO catalog (s0liton/Mountable) as a C++ string for offline use.
set(_MOUNTABLE_JSON "${CMAKE_CURRENT_SOURCE_DIR}/src/assets/mountable_catalog.json")
set(_MOUNTABLE_GEN_DIR "${CMAKE_CURRENT_BINARY_DIR}/generated")
set(_MOUNTABLE_GEN_CPP "${_MOUNTABLE_GEN_DIR}/mountable_catalog_data.cpp")
file(MAKE_DIRECTORY "${_MOUNTABLE_GEN_DIR}")
if(EXISTS "${_MOUNTABLE_JSON}")
    file(READ "${_MOUNTABLE_JSON}" _MOUNTABLE_BODY)
    # `extern` is required: namespace-scope const has internal linkage in C++ otherwise.
    file(WRITE "${_MOUNTABLE_GEN_CPP}"
"namespace platform::massstorage {
extern const char kMountableCatalogJson[] = R\"KVXCATALOG(${_MOUNTABLE_BODY})KVXCATALOG\";
extern const unsigned kMountableCatalogJsonLen = sizeof(kMountableCatalogJson) - 1;
}
")
else()
    file(WRITE "${_MOUNTABLE_GEN_CPP}"
"namespace platform::massstorage {
extern const char kMountableCatalogJson[] = \"{}\";
extern const unsigned kMountableCatalogJsonLen = 2;
}
")
endif()
list(APPEND PLATFORM_SOURCES "${_MOUNTABLE_GEN_CPP}")
# The libcamera backend is built as a separate dlopen'd plugin, never into the
# main binary (see the kvxputerzero-camera target below), so the executable has
# no NEEDED libcamera entry and always starts.
list(FILTER PLATFORM_SOURCES EXCLUDE REGEX ".*/camera_backend_libcamera\\.cpp$")
# Raw ESP32/Arduino sources not yet adapted for Zero Linux. They pull in
# Arduino.h / root/storage/paths.h / menu/others/audio.h / scan_hosts.h, which
# do not exist in this port, so the GLOB would break the build. Each needs a
# real Linux port (like web_crawler/cctv) before it can be removed from here.
list(FILTER PLATFORM_SOURCES EXCLUDE REGEX "/pwnagotchi/")
# NOTE: usb_probe.cpp is a real Linux module (sysfs), used by the BadUSB Hunter
# screen and net runner — it must stay IN the build, so it is not listed here.
list(FILTER PLATFORM_SOURCES EXCLUDE REGEX "/(ble_ninebot|ble_sniffer|ble_spam|deauther|ducky_typer|evil_portal|ir_jammer|karma_attack|name_flood_menu|netcut|nrf_jammer|nrf_jammer_api|nrf_mousejack|pineap_hunter|rf_bruteforce|rf_jammer|sniffer|wifi_atks)\\.cpp$")

add_library(${PROJECT_NAME}_platform 
    STATIC
    ${PLATFORM_SOURCES}
)

target_include_directories(${PROJECT_NAME}_platform
    PUBLIC
        "${CMAKE_CURRENT_SOURCE_DIR}/src/platform"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/tools"
)

target_compile_definitions(${PROJECT_NAME}_platform
    PUBLIC
        APP_FRAMEBUFFER_DEVICE="${APP_FRAMEBUFFER_DEVICE}"
        APP_DRM_DEVICE="${APP_DRM_DEVICE}"
        APP_DRM_CONNECTOR_ID=${APP_DRM_CONNECTOR_ID}
        # This library owns camera_libcamera.cpp. The flag on lvgl does not
        # reach it, and without the flag the camera opens the unlinked stub.
        KVX_HAVE_LIBCAMERA=${KVX_HAVE_LIBCAMERA}
        # USE_DESKTOP (set on lvgl) does not reach this library either. New code
        # here uses this flag; existing `#if USE_DESKTOP` blocks are unchanged.
        KVX_DESKTOP_BUILD=$<BOOL:${USE_DESKTOP}>
)

# ====================================================
# UI translation (catalogs: i18n/*.po, scripts/i18n.py)
# ====================================================
add_library(i18n STATIC "${CMAKE_CURRENT_SOURCE_DIR}/src/i18n/i18n.cpp")
target_include_directories(i18n PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/src/i18n")

# ====================================================
# Model sources
# ====================================================
file(GLOB_RECURSE MODEL_SOURCES CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/src/model/*.c"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/model/*.cpp"
)

add_library(${PROJECT_NAME}_model
    STATIC
    ${MODEL_SOURCES}
)

target_include_directories(${PROJECT_NAME}_model
    PUBLIC
        "${CMAKE_CURRENT_SOURCE_DIR}/src/model"
)
target_link_libraries(${PROJECT_NAME}_model PUBLIC i18n)

# ====================================================
# View sources
# ====================================================
file(GLOB_RECURSE REACTIVE_SOURCES CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/src/reactive/*.c"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/reactive/*.cpp"
)

add_library(${PROJECT_NAME}_reactive
    STATIC
    ${REACTIVE_SOURCES}
)

target_include_directories(${PROJECT_NAME}_reactive
    PUBLIC
        ${LVGL_INCLUDE_DIR}
        ${CMAKE_CURRENT_SOURCE_DIR}/src/reactive
        ${CMAKE_CURRENT_SOURCE_DIR}/src/view
)

target_link_libraries(${PROJECT_NAME}_reactive
    PUBLIC
        lvgl
)

file(GLOB_RECURSE TOOLS_SOURCES CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/src/tools/*.c"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/tools/*.cpp"
)

# Compile the MAC vendor CSV into a longest-prefix binary table once at build time.
find_package(Python3 COMPONENTS Interpreter REQUIRED)
set(OUI_CSV "${CMAKE_CURRENT_SOURCE_DIR}/assets/files/mac-vendors-export.csv")
set(OUI_TABLE_BIN "${CMAKE_CURRENT_BINARY_DIR}/generated/files/oui_table.bin")
set(OUI_BUILD_SCRIPT "${CMAKE_CURRENT_SOURCE_DIR}/scripts/build_oui_table.py")
add_custom_command(
    OUTPUT "${OUI_TABLE_BIN}"
    COMMAND ${CMAKE_COMMAND} -E make_directory "${CMAKE_CURRENT_BINARY_DIR}/generated/files"
    COMMAND ${Python3_EXECUTABLE} "${OUI_BUILD_SCRIPT}" "${OUI_CSV}" "${OUI_TABLE_BIN}"
    DEPENDS "${OUI_CSV}" "${OUI_BUILD_SCRIPT}"
    COMMENT "Building OUI vendor table"
    VERBATIM
)
add_custom_target(oui_table DEPENDS "${OUI_TABLE_BIN}")

# Offline English dictionary (WordNet 3.0 + CMUdict → DCT1 blob).
# Sources are fetched into app/.cache/dictionary/ at build time (not shipped raw).
# The packed dict.bin is installed with the app under share/kvxputerzero/files/.
set(DICT_CACHE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/.cache/dictionary")
set(DICT_BLOB_BIN "${CMAKE_CURRENT_BINARY_DIR}/generated/files/dict.bin")
set(DICT_LICENSE_OUT "${CMAKE_CURRENT_BINARY_DIR}/generated/files/wordnet-license.txt")
set(DICT_BUILD_SCRIPT "${CMAKE_CURRENT_SOURCE_DIR}/scripts/build_dictionary.py")
set(DICT_LICENSE_SRC "${CMAKE_CURRENT_SOURCE_DIR}/scripts/wordnet-license.txt")
add_custom_command(
    OUTPUT "${DICT_BLOB_BIN}" "${DICT_LICENSE_OUT}"
    COMMAND ${CMAKE_COMMAND} -E make_directory "${CMAKE_CURRENT_BINARY_DIR}/generated/files"
    COMMAND ${Python3_EXECUTABLE} "${DICT_BUILD_SCRIPT}"
            "${DICT_CACHE_DIR}" "${DICT_BLOB_BIN}"
            --license-src "${DICT_LICENSE_SRC}"
            --license-out "${DICT_LICENSE_OUT}"
    DEPENDS "${DICT_BUILD_SCRIPT}" "${DICT_LICENSE_SRC}"
    COMMENT "Building offline dictionary blob (fetches WordNet/CMU if needed)"
    VERBATIM
)
add_custom_target(dictionary_blob DEPENDS "${DICT_BLOB_BIN}" "${DICT_LICENSE_OUT}")

add_library(${PROJECT_NAME}_tools
    STATIC
    ${TOOLS_SOURCES}
    "${CMAKE_CURRENT_SOURCE_DIR}/third_party/monocypher/monocypher.c"
    "${CMAKE_CURRENT_SOURCE_DIR}/third_party/sqlite/sqlite3.c"
)
add_dependencies(${PROJECT_NAME}_tools oui_table dictionary_blob)

# Bundled SQLite amalgamation (captures DB; later CVE). No dlopen (no -ldl); pthread comes
# from the app's existing std::thread use. FTS5 for future full-text search.
set_source_files_properties(
    "${CMAKE_CURRENT_SOURCE_DIR}/third_party/sqlite/sqlite3.c"
    PROPERTIES COMPILE_DEFINITIONS
    "SQLITE_OMIT_LOAD_EXTENSION;SQLITE_DEFAULT_MEMSTATUS=0;SQLITE_ENABLE_FTS5"
)

target_link_libraries(${PROJECT_NAME}_tools PUBLIC i18n)
target_include_directories(${PROJECT_NAME}_tools
    PUBLIC
        "${CMAKE_CURRENT_SOURCE_DIR}/src/tools"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/tools/third_party"
        "${CMAKE_CURRENT_SOURCE_DIR}/third_party/monocypher"
    PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/third_party/sqlite"
)
target_compile_definitions(${PROJECT_NAME}_tools
    PUBLIC
        OUI_TABLE_BUILD_PATH="${OUI_TABLE_BIN}"
        DICT_BLOB_BUILD_PATH="${DICT_BLOB_BIN}"
)

# gzip inflate for dictionary pack installs and PMTiles/MVT (map_pmtiles / map_paint).
if(USE_DESKTOP)
    target_link_libraries(${PROJECT_NAME}_tools
        PUBLIC
            ZLIB::ZLIB
            PNG::PNG
    )
else()
    target_link_libraries(${PROJECT_NAME}_tools
        PUBLIC
            ZLIB::ZLIB
            CM0::PNG
    )
endif()

# Bundled landmarks CSV, Capital Federal seed tiles, and world basemap through z3.
set(MAP_PACK_PLACES "${CMAKE_CURRENT_SOURCE_DIR}/../../tools/map_pack/assets/buenos_aires.places.csv")
set(MAP_PACK_OUT_DIR "${CMAKE_CURRENT_BINARY_DIR}/generated/maps/packs")
set(MAP_TILES_OUT_DIR "${CMAKE_CURRENT_BINARY_DIR}/generated/maps/tiles")
set(MAP_PACK_PLACES_OUT "${MAP_PACK_OUT_DIR}/buenos_aires.places.csv")
set(MAP_SEED_DIR "${CMAKE_CURRENT_SOURCE_DIR}/src/tools/testdata/caba_seed")
set(MAP_SEED_MANIFEST "${MAP_SEED_DIR}/buenos_aires.json")
set(MAP_WORLD_SCRIPT "${CMAKE_CURRENT_SOURCE_DIR}/scripts/fetch_world_tiles.py")
set(MAP_WORLD_CACHE "${CMAKE_CURRENT_SOURCE_DIR}/.cache/map_world")
set(MAP_WORLD_MANIFEST_OUT "${MAP_PACK_OUT_DIR}/world.json")
set(MAP_PMTILES_DATE "20261215")
set(MAP_PMTILES_URL "https://build.protomaps.com/20260811.pmtiles") # kPmtilesUrl in map_limits.h
if(EXISTS "${MAP_PACK_PLACES}")
    set(_map_pack_outputs "${MAP_PACK_PLACES_OUT}" "${MAP_WORLD_MANIFEST_OUT}")
    set(_map_pack_cmds
        COMMAND ${CMAKE_COMMAND} -E make_directory "${MAP_PACK_OUT_DIR}"
        COMMAND ${CMAKE_COMMAND} -E make_directory "${MAP_TILES_OUT_DIR}"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different "${MAP_PACK_PLACES}" "${MAP_PACK_PLACES_OUT}"
    )
    set(_map_pack_deps "${MAP_PACK_PLACES}" "${MAP_WORLD_SCRIPT}")
    if(EXISTS "${MAP_SEED_MANIFEST}" AND EXISTS "${MAP_SEED_DIR}/20261215")
        list(APPEND _map_pack_outputs "${MAP_PACK_OUT_DIR}/buenos_aires.json")
        list(APPEND _map_pack_cmds
            COMMAND ${CMAKE_COMMAND} -E copy_if_different "${MAP_SEED_MANIFEST}"
                    "${MAP_PACK_OUT_DIR}/buenos_aires.json"
            COMMAND ${CMAKE_COMMAND} -E copy_directory "${MAP_SEED_DIR}/20261215"
                    "${MAP_TILES_OUT_DIR}/20261215"
        )
        list(APPEND _map_pack_deps "${MAP_SEED_MANIFEST}")
    endif()
    # World z0–z3 (85 tiles). Cached under app/.cache/map_world; skips existing files.
    list(APPEND _map_pack_cmds
        COMMAND ${CMAKE_COMMAND} -E make_directory "${MAP_WORLD_CACHE}"
        COMMAND ${Python3_EXECUTABLE} "${MAP_WORLD_SCRIPT}"
                --url "${MAP_PMTILES_URL}"
                --date "${MAP_PMTILES_DATE}"
                --max-zoom 3
                --out "${MAP_WORLD_CACHE}"
                --packs-dir "${MAP_PACK_OUT_DIR}"
        COMMAND ${CMAKE_COMMAND} -E copy_directory
                "${MAP_WORLD_CACHE}/${MAP_PMTILES_DATE}"
                "${MAP_TILES_OUT_DIR}/${MAP_PMTILES_DATE}"
    )
    add_custom_command(
        OUTPUT ${_map_pack_outputs}
        ${_map_pack_cmds}
        DEPENDS ${_map_pack_deps}
        COMMENT "Installing map landmarks, CABA seed, and world z0-3 tiles"
        VERBATIM
    )
    add_custom_target(map_pack_places DEPENDS ${_map_pack_outputs})
    add_dependencies(${PROJECT_NAME}_tools map_pack_places)
    target_compile_definitions(${PROJECT_NAME}_tools
        PUBLIC
            MAP_PACK_BUILD_PATH="${MAP_PACK_OUT_DIR}"
            MAP_TILES_BUILD_PATH="${MAP_TILES_OUT_DIR}"
    )
else()
    message(WARNING "Map landmarks CSV missing")
    target_compile_definitions(${PROJECT_NAME}_tools PUBLIC MAP_PACK_BUILD_PATH="" MAP_TILES_BUILD_PATH="")
endif()
# Camera session encodes JPEG/PNG and applies filters from tools.
# libcamera is linked directly (same approach as FXCam).
#
# BlueZ (libbluetooth): Wall Of Flipper/AirTag helper needs HCI headers + lib.
# CM0 BSP often ships only the runtime .so.N (no -dev symlink/headers).
# An empty normal variable makes find_path skip the search, so clear it first.
unset(BLUEZ_INCLUDE_DIR)
if(USE_DESKTOP)
    find_library(BLUEZ_LIBRARY NAMES bluetooth)
    find_path(BLUEZ_INCLUDE_DIR NAMES bluetooth/bluetooth.h)
else()
    cm0_find_library(BLUEZ_LIBRARY bluetooth libbluetooth.so.3 libbluetooth.so.3.19.15)
    cm0_find_header(BLUEZ_INCLUDE_DIR bluetooth/bluetooth.h
        "${CM0_SYSROOT}/usr/include"
    )
    if(NOT BLUEZ_INCLUDE_DIR)
        # Headers are arch-independent; stage a tiny include tree so we do not
        # pollute the cross compile with the whole host /usr/include.
        set(_bluez_hdr_cache "${CMAKE_CURRENT_SOURCE_DIR}/.cache/bluez-headers")
        set(_bluez_src_dir "")
        if(EXISTS "/usr/include/bluetooth/hci.h" AND EXISTS "/usr/include/bluetooth/hci_lib.h")
            set(_bluez_src_dir "/usr/include/bluetooth")
        endif()
        if(_bluez_src_dir STREQUAL "" AND CM0_ALLOW_FETCH_DEPS)
            message(STATUS "BlueZ headers missing in BSP; fetching libbluetooth-dev (amd64) for headers")
            set(_bluez_deb_cache "${CMAKE_CURRENT_SOURCE_DIR}/.cache/bluez-dev")
            file(MAKE_DIRECTORY "${_bluez_deb_cache}")
            execute_process(
                COMMAND bash -c "cd '${_bluez_deb_cache}' && apt-get download libbluetooth-dev 2>/dev/null || true"
                RESULT_VARIABLE _bluez_dl_rc
            )
            file(GLOB _bluez_debs "${_bluez_deb_cache}/libbluetooth-dev_*.deb")
            if(_bluez_debs)
                list(GET _bluez_debs 0 _bluez_deb)
                execute_process(
                    COMMAND dpkg-deb -x "${_bluez_deb}" "${_bluez_deb_cache}/root"
                    RESULT_VARIABLE _bluez_x_rc
                )
                if(EXISTS "${_bluez_deb_cache}/root/usr/include/bluetooth/hci.h")
                    set(_bluez_src_dir "${_bluez_deb_cache}/root/usr/include/bluetooth")
                endif()
            endif()
        endif()
        if(NOT _bluez_src_dir STREQUAL "")
            file(MAKE_DIRECTORY "${_bluez_hdr_cache}/bluetooth")
            foreach(_h IN ITEMS bluetooth.h hci.h hci_lib.h)
                file(COPY "${_bluez_src_dir}/${_h}" DESTINATION "${_bluez_hdr_cache}/bluetooth")
            endforeach()
            set(BLUEZ_INCLUDE_DIR "${_bluez_hdr_cache}")
            message(STATUS "Using staged BlueZ headers: ${BLUEZ_INCLUDE_DIR}")
        endif()
    endif()
endif()
if(NOT BLUEZ_LIBRARY)
    message(FATAL_ERROR
        "libbluetooth not found (needed for BLE advert sniff / Wall of Flipper+Airtag).\n"
        "Desktop: install bluez / libbluetooth. CM0: ensure libbluetooth.so.3 is in ${CM0_SYSROOT}."
    )
endif()
if(NOT BLUEZ_INCLUDE_DIR)
    message(FATAL_ERROR
        "bluetooth/*.h not found (need bluetooth.h, hci.h, hci_lib.h).\n"
        "Install libbluetooth-dev on the build host, or place headers under the BSP sysroot."
    )
endif()

# libsystemd (sd-bus): kvxkeyboard HID registers a BLE HID-over-GATT service
# with bluetoothd over D-Bus. Headers ship in the CM0 BSP sysroot.
if(USE_DESKTOP)
    find_library(SYSTEMD_LIBRARY NAMES systemd)
else()
    cm0_find_library(SYSTEMD_LIBRARY systemd libsystemd.so.0)
endif()
if(NOT SYSTEMD_LIBRARY)
    message(FATAL_ERROR
        "libsystemd not found (needed for kvxkeyboard HID over BLE).\n"
        "Desktop: install systemd-libs / libsystemd-dev. CM0: ensure libsystemd.so.0 is in ${CM0_SYSROOT}."
    )
endif()

target_link_libraries(${PROJECT_NAME}_platform
    PUBLIC
        ${PROJECT_NAME}_tools
        ${BLUEZ_LIBRARY}
        ${SYSTEMD_LIBRARY}
)
target_include_directories(${PROJECT_NAME}_platform
    PUBLIC
        "${BLUEZ_INCLUDE_DIR}"
)
if(USE_DESKTOP)
    target_link_libraries(${PROJECT_NAME}_platform
        PUBLIC
            PNG::PNG
            ${JPEG_TARGET}
    )
else()
    target_link_libraries(${PROJECT_NAME}_platform
        PUBLIC
            CM0::PNG
            CM0::JPEG
    )
endif()
# The camera loader dlopen's the libcamera plugin; it needs libdl (a no-op on
# glibc >= 2.34 where dl is folded into libc). libcamera itself is NOT linked here.
target_link_libraries(${PROJECT_NAME}_platform PUBLIC ${CMAKE_DL_LIBS})

# libcamera plugins: the only objects that link libcamera. One plugin per libcamera
# major.minor found above, named libkvxputerzero-camera-<ver>.so, loaded at runtime by
# src/platform/camera_libcamera.cpp. Each plugin's libcamera NEEDED entries stay inside
# that .so, so a device can install and run the app no matter which (or no) libcamera it
# has — the loader picks the plugin whose libcamera soname the device can actually load.
#
# SHARED (not MODULE): the cross toolchain only adds the sysroot rpath-link/-L search
# flags to EXE and SHARED link steps. No VERSION/SOVERSION keeps the output name exact.
set(KVX_CAMERA_PLUGIN_TARGETS "")
if(KVX_HAVE_LIBCAMERA)
    foreach(_tree IN LISTS KVX_LIBCAMERA_TREES)
        string(REPLACE "|" ";" _parts "${_tree}")
        list(GET _parts 0 _ver)
        list(GET _parts 1 _inc)
        list(GET _parts 2 _lib)
        list(GET _parts 3 _base)
        list(GET _parts 4 _stdspan)
        set(_tgt "${PROJECT_NAME}-camera-${_ver}")
        add_library(${_tgt} SHARED
            "${CMAKE_CURRENT_SOURCE_DIR}/src/platform/camera_backend_libcamera.cpp"
        )
        set_target_properties(${_tgt} PROPERTIES PREFIX "lib" OUTPUT_NAME "${_tgt}")
        target_include_directories(${_tgt} BEFORE PRIVATE "${_inc}")
        target_include_directories(${_tgt} PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src/platform")
        target_link_libraries(${_tgt} PRIVATE "${_lib}" "${_base}")
        if(_stdspan)
            target_compile_definitions(${_tgt} PRIVATE KVX_LIBCAMERA_STD_SPAN=1)
        endif()
        list(APPEND KVX_CAMERA_PLUGIN_TARGETS ${_tgt})
    endforeach()
endif()

file(GLOB_RECURSE UI_SOURCES CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/src/view/*.c"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/view/*.cpp"  
)

add_library(${PROJECT_NAME}_view
    STATIC
    ${UI_SOURCES}
)

target_include_directories(${PROJECT_NAME}_view
    PUBLIC
        ${LVGL_INCLUDE_DIR}
        ${CMAKE_CURRENT_SOURCE_DIR}/src/view
        ${CMAKE_CURRENT_SOURCE_DIR}/src/view/screens
        ${CMAKE_CURRENT_SOURCE_DIR}/src/view/widgets
        ${CMAKE_CURRENT_SOURCE_DIR}/src/app
        ${CMAKE_CURRENT_SOURCE_DIR}/src/reactive
        ${CMAKE_CURRENT_SOURCE_DIR}/src/viewmodel
        ${CMAKE_CURRENT_SOURCE_DIR}/src/model
        ${CMAKE_CURRENT_SOURCE_DIR}/src/platform
        ${CMAKE_CURRENT_SOURCE_DIR}/src/tools
)

target_link_libraries(${PROJECT_NAME}_view
    PUBLIC
        lvgl
        ${PROJECT_NAME}_reactive
        ${PROJECT_NAME}_platform
        ${PROJECT_NAME}_tools
)

# ====================================================
# ViewModel sources
# ====================================================
file(GLOB_RECURSE VIEWMODEL_SOURCES CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/src/viewmodel/*.c"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/viewmodel/*.cpp"
)

add_library(${PROJECT_NAME}_viewmodel
    STATIC
    ${VIEWMODEL_SOURCES}
)

target_include_directories(${PROJECT_NAME}_viewmodel
    PUBLIC
        "${CMAKE_CURRENT_SOURCE_DIR}/src/viewmodel/"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/model"
        ${LVGL_INCLUDE_DIR}
)

target_link_libraries(${PROJECT_NAME}_viewmodel
    PUBLIC
        lvgl
        ${PROJECT_NAME}_reactive
        ${PROJECT_NAME}_model
        ${PROJECT_NAME}_platform
)


# ====================================================
#   Core sources
# - Application lifecycle management
# - UI screen management
# - UI asset management
# - Reactive framework based on lvgl observer mode
# - Logger based on fmt
# ====================================================
file(GLOB_RECURSE APP_SOURCES CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/src/app/*.c"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/app/*.cpp"
)

file(GLOB_RECURSE LOGGER_SOURCES CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/src/logger/*.c"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/logger/*.cpp"
)

add_library(logger STATIC
    ${LOGGER_SOURCES}
)

target_include_directories(logger PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/src/logger
    ${PLATFORM_INCLUDE_DIR}
)

target_link_libraries(logger
    PUBLIC
        fmt::fmt
    PRIVATE
        ${PLATFORM_LIBS}
)

set(CORE_GUI_PLATFORM_SOURCES
    "${CMAKE_CURRENT_SOURCE_DIR}/src/platform/linux_input.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/platform/screenshot_service.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/platform/pointer_map.cpp"
)

add_library(${PROJECT_NAME}_core STATIC
    ${APP_SOURCES}
    ${CORE_GUI_PLATFORM_SOURCES}
)

target_include_directories(${PROJECT_NAME}_core
    PUBLIC
        ${LVGL_INCLUDE_DIR}
        ${CMAKE_CURRENT_SOURCE_DIR}/src/app
        ${CMAKE_CURRENT_SOURCE_DIR}/src/logger
        ${CMAKE_CURRENT_SOURCE_DIR}/src/view/screens
        ${CMAKE_CURRENT_SOURCE_DIR}/src/view/widgets
        ${CMAKE_CURRENT_SOURCE_DIR}/src/viewmodel
        ${CMAKE_CURRENT_SOURCE_DIR}/src/model
        ${CMAKE_CURRENT_SOURCE_DIR}/src/platform
        ${CMAKE_CURRENT_SOURCE_DIR}/src/tools
)

target_compile_definitions(${PROJECT_NAME}_core
    PUBLIC
        KVX_APP_VERSION="${PROJECT_VERSION}"
        APP_NAME="${APP_NAME}"
        APP_CONFIG_FILE="${APP_CONFIG_FILE}"
        APP_CMAKE_ASSETS_ROOT="${APP_ASSETS_ROOT}"
        APP_SOURCE_ASSETS_ROOT="${CMAKE_CURRENT_SOURCE_DIR}/assets"
        APP_KEY_INPUT_DEVICE="${APP_KEY_INPUT_DEVICE}"
        APP_FRAMEBUFFER_DEVICE="${APP_FRAMEBUFFER_DEVICE}"
        APP_DRM_DEVICE="${APP_DRM_DEVICE}"
        APP_DRM_CONNECTOR_ID=${APP_DRM_CONNECTOR_ID}
)

target_link_libraries(${PROJECT_NAME}_core
    PUBLIC
        lvgl
        logger
        ${PROJECT_NAME}_view
        ${PROJECT_NAME}_viewmodel
        ${PROJECT_NAME}_platform
        ${PROJECT_NAME}_tools
)

if(USE_DESKTOP)
    target_link_libraries(${PROJECT_NAME}_core
        PRIVATE
            PNG::PNG
    )
    if(TARGET SDL2::SDL2)
        target_link_libraries(${PROJECT_NAME}_core PRIVATE SDL2::SDL2)
    else()
        target_include_directories(${PROJECT_NAME}_core PRIVATE ${SDL2_INCLUDE_DIRS})
        target_link_libraries(${PROJECT_NAME}_core PRIVATE ${SDL2_LIBRARIES})
    endif()
elseif(APP_USE_SDL)
    target_link_libraries(${PROJECT_NAME}_core PRIVATE CM0::SDL2 CM0::PNG)
endif()

# ====================================================
# Runners — shared tool work for GUI screens and CLI
# ====================================================
file(GLOB_RECURSE RUNNER_SOURCES CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/src/runners/*.c"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/runners/*.cpp"
)

add_library(${PROJECT_NAME}_runners STATIC
    ${RUNNER_SOURCES}
)

target_include_directories(${PROJECT_NAME}_runners
    PUBLIC
        "${CMAKE_CURRENT_SOURCE_DIR}/src/runners"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/model"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/platform"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/tools"
)

target_link_libraries(${PROJECT_NAME}_runners
    PUBLIC
        ${PROJECT_NAME}_model
        ${PROJECT_NAME}_platform
        ${PROJECT_NAME}_tools
)

# ====================================================
# main
# ====================================================
add_executable(${PROJECT_NAME}
    src/main.cpp
)

target_link_libraries(${PROJECT_NAME}
    PRIVATE
        ${PROJECT_NAME}_platform
        ${PROJECT_NAME}_core
        ${PROJECT_NAME}_model
        ${PROJECT_NAME}_view
        ${PROJECT_NAME}_viewmodel
        ${PROJECT_NAME}_runners
)

# On-device Cap ST25 test harness (same platform code as the UI).
add_executable(${PROJECT_NAME}-nfctest
    src/nfctest_main.cpp
)

target_link_libraries(${PROJECT_NAME}-nfctest
    PRIVATE
        ${PROJECT_NAME}_platform
        ${PROJECT_NAME}_core
        ${PROJECT_NAME}_model
        ${PROJECT_NAME}_view
        ${PROJECT_NAME}_viewmodel
)

# Privileged Wi-Fi monitor helper (file capabilities, not setuid).
add_executable(${PROJECT_NAME}-wifimon
    src/helpers/wifimon_main.cpp
)

# Privileged Ethernet diagnostics helper for the Network Analyzer (LLDP/CDP/EAPOL
# sniff, DHCP discover, ARP sweep, VLAN). File capabilities, not setuid.
add_executable(${PROJECT_NAME}-netdiag
    src/helpers/netdiag_main.cpp
)
target_include_directories(${PROJECT_NAME}-netdiag PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src/helpers")

# Privileged BLE advert helper (raw AD payload for Wall of Flipper / AirTag).
add_executable(${PROJECT_NAME}-blescan
    src/helpers/blescan_main.cpp
)

# Privileged honeypot helper (low ports; file capability cap_net_bind_service).
add_executable(${PROJECT_NAME}-honeypot
    src/helpers/honeypot_main.cpp
)
target_include_directories(${PROJECT_NAME}-blescan PRIVATE "${BLUEZ_INCLUDE_DIR}")
target_link_libraries(${PROJECT_NAME}-blescan PRIVATE ${BLUEZ_LIBRARY})

# Privileged USB HID gadget helper for kvxkeyboard HID (configfs; setuid root
# via postinst). Shares the report descriptor with the app and BLE service.
add_executable(${PROJECT_NAME}-hidgadget
    src/helpers/hidgadget_main.cpp
    src/tools/hid_lib.cpp
    src/tools/user_paths.cpp
)
target_include_directories(${PROJECT_NAME}-hidgadget PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src/tools"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/i18n")

# Privileged USB mass-storage gadget helper (configfs; builds the mass_storage
# function and (un)mounts backing block devices). Standalone — just libc.
add_executable(${PROJECT_NAME}-msgadget
    src/helpers/msgadget_main.cpp
)

# Privileged USB floppy gadget helper (FunctionFS; serves the UFI command set from
# userspace so the host sees a real floppy drive). Standalone — just libc. Long-lived:
# `up` daemonizes and serves until `down`.
add_executable(${PROJECT_NAME}-floppy
    src/helpers/floppygadget_main.cpp
    src/helpers/floppy_ufi.cpp
)

# SSH / TTY CLI — no LVGL, SDL, view, or core.
file(GLOB_RECURSE CLI_SOURCES CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/src/cli/*.c"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/cli/*.cpp"
)

add_executable(${PROJECT_NAME}-cli
    ${CLI_SOURCES}
)

target_include_directories(${PROJECT_NAME}-cli
    PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src/cli"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/runners"
)

target_link_libraries(${PROJECT_NAME}-cli
    PRIVATE
        ${PROJECT_NAME}_runners
        ${PROJECT_NAME}_platform
        ${PROJECT_NAME}_tools
        ${PROJECT_NAME}_model
        pthread
)

if(USE_DESKTOP)
    add_executable(camera_filter_selftest
        src/helpers/camera_filter_selftest.cpp
        src/tools/camera_filter.cpp
    )
    target_include_directories(camera_filter_selftest
        PRIVATE
            "${CMAKE_CURRENT_SOURCE_DIR}/src/tools"
            "${CMAKE_CURRENT_SOURCE_DIR}/src/i18n"
    )

    add_executable(camera_session_smoke
        src/helpers/camera_session_smoke.cpp
    )
    target_link_libraries(camera_session_smoke
        PRIVATE
            ${PROJECT_NAME}_platform
            ${PROJECT_NAME}_tools
            PNG::PNG
            ${JPEG_TARGET}
            pthread
    )

    add_executable(i18n_test
        src/helpers/i18n_test.cpp
    )
    target_link_libraries(i18n_test PRIVATE i18n)

    add_executable(bidi_test
        src/helpers/bidi_test.cpp
    )
    target_link_libraries(bidi_test PRIVATE i18n lvgl)

    add_executable(audio_route_test
        src/helpers/audio_route_test.cpp
    )
    target_include_directories(audio_route_test PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src/platform"
    )

    add_executable(oui_lookup_test
        src/helpers/oui_lookup_test.cpp
    )
    target_link_libraries(oui_lookup_test PRIVATE ${PROJECT_NAME}_tools)
    add_dependencies(oui_lookup_test oui_table)

    add_executable(drone_classify_test
        src/helpers/drone_classify_test.cpp
    )
    target_link_libraries(drone_classify_test PRIVATE ${PROJECT_NAME}_platform ${PROJECT_NAME}_tools)
    target_include_directories(drone_classify_test PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src/platform"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/tools"
    )
    add_dependencies(drone_classify_test oui_table)

    add_executable(map_gateway_test
        src/helpers/map_gateway_test.cpp
    )
    target_link_libraries(map_gateway_test PRIVATE ${PROJECT_NAME}_platform)
    target_include_directories(map_gateway_test PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src/platform"
    )

    add_executable(map_paint_test
        src/helpers/map_paint_test.cpp
    )
    target_link_libraries(map_paint_test PRIVATE ${PROJECT_NAME}_tools)
    target_include_directories(map_paint_test PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src/tools"
    )

    add_executable(map_search_test
        src/helpers/map_search_test.cpp
    )
    target_link_libraries(map_search_test PRIVATE ${PROJECT_NAME}_tools)
    target_include_directories(map_search_test PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src/tools"
    )

    add_executable(map_pmtiles_coalesce_test
        src/helpers/map_pmtiles_coalesce_test.cpp
    )
    target_link_libraries(map_pmtiles_coalesce_test PRIVATE ${PROJECT_NAME}_tools)
    target_include_directories(map_pmtiles_coalesce_test PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src/tools"
    )

    add_executable(map_tile_pack_test
        src/helpers/map_tile_pack_test.cpp
    )
    target_link_libraries(map_tile_pack_test PRIVATE ${PROJECT_NAME}_tools)
    target_include_directories(map_tile_pack_test PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src/tools"
    )

    add_executable(elements_data_test
        src/helpers/elements_data_test.cpp
    )
    target_link_libraries(elements_data_test PRIVATE ${PROJECT_NAME}_tools)
    target_include_directories(elements_data_test PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src/tools"
    )
    target_compile_definitions(elements_data_test PRIVATE
        ELEMENTS_JSON_PATH="${CMAKE_CURRENT_SOURCE_DIR}/assets/files/elements.json"
    )

    add_executable(cvelib_test
        src/helpers/cvelib_test.cpp
    )
    target_link_libraries(cvelib_test PRIVATE ${PROJECT_NAME}_tools)
    target_include_directories(cvelib_test PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src/tools"
    )
    target_compile_definitions(cvelib_test PRIVATE
        CVE_JSON_PATH="${CMAKE_CURRENT_SOURCE_DIR}/assets/files/cve_kev.json"
    )

    add_executable(cvss_score_test
        src/helpers/cvss_score_test.cpp
    )
    target_link_libraries(cvss_score_test PRIVATE ${PROJECT_NAME}_tools)
    target_include_directories(cvss_score_test PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src/tools"
    )

    add_executable(db_test
        src/helpers/db_test.cpp
    )
    target_link_libraries(db_test PRIVATE ${PROJECT_NAME}_tools)
    target_include_directories(db_test PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src/tools"
    )

    # UFI/SFF-8070i command dispatcher self-check (no UDC/FunctionFS needed).
    add_executable(floppygadget_test
        src/helpers/floppygadget_test.cpp
        src/helpers/floppy_ufi.cpp
    )

    add_executable(redteam_install_test
        src/helpers/redteam_install_test.cpp
    )
    target_include_directories(redteam_install_test PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src/app"
    )

    add_executable(eapol_count_test
        src/helpers/eapol_count_test.cpp
    )
    target_include_directories(eapol_count_test PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src/app"
    )

    add_executable(wifi_pmf_test
        src/helpers/wifi_pmf_test.cpp
        src/platform/wifi_scan.cpp
    )
    target_link_libraries(wifi_pmf_test PRIVATE i18n)
    target_include_directories(wifi_pmf_test PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src/platform"
    )

    add_executable(capture_csv_test
        src/helpers/capture_csv_test.cpp
        src/platform/wifi_scan.cpp
    )
    target_link_libraries(capture_csv_test PRIVATE ${PROJECT_NAME}_tools i18n)
    target_include_directories(capture_csv_test PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src/platform"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/tools"
    )

    add_executable(cap_networks_test
        src/helpers/cap_networks_test.cpp
        src/app/cap_networks.cpp
    )
    target_include_directories(cap_networks_test PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src/app"
    )

    add_executable(uhf_frame_test
        src/helpers/uhf_frame_test.cpp
    )
    target_link_libraries(uhf_frame_test PRIVATE ${PROJECT_NAME}_tools)
    target_include_directories(uhf_frame_test PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src/tools"
    )

    add_executable(uhf_session_test
        src/helpers/uhf_session_test.cpp
    )
    target_link_libraries(uhf_session_test PRIVATE ${PROJECT_NAME}_platform ${PROJECT_NAME}_tools pthread)
    target_include_directories(uhf_session_test PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src/tools"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/platform"
    )
endif()

# Package deb


include(cmake/cm0-package.cmake)
