# Download a pinned llama.cpp Ubuntu arm64 release and stage llama-server + libs
# for install into /usr/lib/kvxputerzero/llama/. Used only when packaging for the
# Cardputer (aarch64). Desktop x86 builds skip this; Chat explains the engine is
# missing unless KVX_LLAMA_SERVER / PATH provides one.

# Prebuilt armv8.0 CPU backend that runs on the CM0 (same pin used by Cardputer AI apps).
set(KVX_LLAMA_BUILD "b12319" CACHE STRING "llama.cpp GitHub release tag for bundled llama-server")
set(KVX_LLAMA_CACHE "${CMAKE_CURRENT_SOURCE_DIR}/.cache/llama/${KVX_LLAMA_BUILD}")
set(KVX_LLAMA_STAGING "${CMAKE_CURRENT_BINARY_DIR}/llama-server-stage")

function(kvx_fetch_llama_server)
    if(NOT CMAKE_SYSTEM_PROCESSOR MATCHES "aarch64|arm64")
        message(STATUS "llama-server bundle: skip (not aarch64)")
        return()
    endif()

    set(_tarball "${KVX_LLAMA_CACHE}/llama-${KVX_LLAMA_BUILD}-bin-ubuntu-arm64.tar.gz")
    set(_url "https://github.com/ggml-org/llama.cpp/releases/download/${KVX_LLAMA_BUILD}/llama-${KVX_LLAMA_BUILD}-bin-ubuntu-arm64.tar.gz")

    file(MAKE_DIRECTORY "${KVX_LLAMA_CACHE}")
    if(NOT EXISTS "${_tarball}")
        message(STATUS "Downloading llama-server ${KVX_LLAMA_BUILD}…")
        file(DOWNLOAD "${_url}" "${_tarball}" SHOW_PROGRESS STATUS _st)
        list(GET _st 0 _code)
        if(NOT _code EQUAL 0)
            message(WARNING "llama-server download failed; package will omit local inference engine")
            return()
        endif()
    endif()

    file(REMOVE_RECURSE "${KVX_LLAMA_STAGING}")
    file(MAKE_DIRECTORY "${KVX_LLAMA_STAGING}")
    execute_process(
        COMMAND ${CMAKE_COMMAND} -E tar xzf "${_tarball}"
        WORKING_DIRECTORY "${KVX_LLAMA_STAGING}"
        RESULT_VARIABLE _tar_rc
    )
    if(NOT _tar_rc EQUAL 0)
        message(WARNING "llama-server extract failed")
        return()
    endif()

    # Tarball layout varies; find llama-server and copy it with sibling libs.
    file(GLOB_RECURSE _server "${KVX_LLAMA_STAGING}/*/llama-server" "${KVX_LLAMA_STAGING}/llama-server")
    if(NOT _server)
        message(WARNING "llama-server binary not found in tarball")
        return()
    endif()
    list(GET _server 0 _server_bin)
    get_filename_component(_server_dir "${_server_bin}" DIRECTORY)
    set(KVX_LLAMA_INSTALL_DIR "${_server_dir}" PARENT_SCOPE)
    message(STATUS "llama-server staged from ${_server_dir}")
endfunction()

kvx_fetch_llama_server()

if(DEFINED KVX_LLAMA_INSTALL_DIR AND EXISTS "${KVX_LLAMA_INSTALL_DIR}/llama-server")
    install(DIRECTORY "${KVX_LLAMA_INSTALL_DIR}/"
        DESTINATION "${CMAKE_INSTALL_LIBDIR}/kvxputerzero/llama"
        USE_SOURCE_PERMISSIONS
        FILES_MATCHING
        PATTERN "llama-server"
        PATTERN "lib*.so*"
        PATTERN "LICENSE*"
    )
endif()
