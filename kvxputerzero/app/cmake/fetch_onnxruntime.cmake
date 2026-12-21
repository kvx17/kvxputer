# Bundle onnxruntime Python module for Vision (aarch64 package builds only).
# Same pin + slim layout as the known-good Cardputer Zero local-AI apps:
# Debian's python3-onnxruntime hits SIGILL on the CM0; the official cp313 wheel works.
set(KVX_ORT_VERSION "1.31.1" CACHE STRING "onnxruntime PyPI version for bundled Vision inference")
set(KVX_ORT_CACHE "${CMAKE_CURRENT_SOURCE_DIR}/.cache/onnxruntime/${KVX_ORT_VERSION}")
set(KVX_ORT_STAGING "${CMAKE_CURRENT_BINARY_DIR}/onnxruntime-stage")
set(KVX_ORT_VENDOR "${KVX_ORT_STAGING}/vendor")

function(kvx_fetch_onnxruntime_python)
    if(NOT CMAKE_SYSTEM_PROCESSOR MATCHES "aarch64|arm64")
        message(STATUS "onnxruntime bundle: skip (not aarch64)")
        return()
    endif()

    set(_wheel "onnxruntime-${KVX_ORT_VERSION}-cp313-cp313-manylinux_2_28_aarch64.whl")
    set(_url
        "https://files.pythonhosted.org/packages/e1/e1/633d4994db0620d31f34d9962119bc4ebd0b2ef4c9a030f91c7843fb9672/${_wheel}")
    set(_wheel_path "${KVX_ORT_CACHE}/${_wheel}")

    file(MAKE_DIRECTORY "${KVX_ORT_CACHE}")
    if(NOT EXISTS "${_wheel_path}")
        message(STATUS "Downloading onnxruntime ${KVX_ORT_VERSION} (aarch64 cp313)…")
        file(DOWNLOAD "${_url}" "${_wheel_path}" SHOW_PROGRESS STATUS _st)
        list(GET _st 0 _code)
        if(NOT _code EQUAL 0)
            message(WARNING "onnxruntime wheel download failed; Vision detection will need a system install")
            return()
        endif()
    endif()

    file(REMOVE_RECURSE "${KVX_ORT_STAGING}")
    file(MAKE_DIRECTORY "${KVX_ORT_STAGING}")
    execute_process(
        COMMAND ${CMAKE_COMMAND} -E tar xf "${_wheel_path}"
        WORKING_DIRECTORY "${KVX_ORT_STAGING}"
        RESULT_VARIABLE _tar_rc
    )
    if(NOT _tar_rc EQUAL 0)
        message(WARNING "onnxruntime wheel extract failed")
        return()
    endif()

    if(NOT EXISTS "${KVX_ORT_STAGING}/onnxruntime/__init__.py")
        message(WARNING "onnxruntime package dir missing in wheel")
        return()
    endif()

    # Slim vendor tree: PYTHONPATH=<prefix>/vendor → import onnxruntime
    # Drop the unused C API shared lib (~25 MB); the Python module does not load it.
    file(MAKE_DIRECTORY "${KVX_ORT_VENDOR}/onnxruntime")
    foreach(_part IN ITEMS __init__.py LICENSE ThirdPartyNotices.txt capi backend)
        if(EXISTS "${KVX_ORT_STAGING}/onnxruntime/${_part}")
            file(COPY "${KVX_ORT_STAGING}/onnxruntime/${_part}"
                DESTINATION "${KVX_ORT_VENDOR}/onnxruntime")
        endif()
    endforeach()
    file(GLOB _ort_capi_so "${KVX_ORT_VENDOR}/onnxruntime/capi/libonnxruntime.so.*")
    if(_ort_capi_so)
        file(REMOVE ${_ort_capi_so})
    endif()

    if(NOT EXISTS "${KVX_ORT_VENDOR}/onnxruntime/__init__.py")
        message(WARNING "onnxruntime vendor stage incomplete")
        return()
    endif()
    set(KVX_ORT_PYTHON_DIR "${KVX_ORT_VENDOR}" PARENT_SCOPE)
    message(STATUS "onnxruntime Python vendor staged at ${KVX_ORT_VENDOR}")
endfunction()

kvx_fetch_onnxruntime_python()

if(DEFINED KVX_ORT_PYTHON_DIR AND EXISTS "${KVX_ORT_PYTHON_DIR}/onnxruntime")
    install(DIRECTORY "${KVX_ORT_PYTHON_DIR}/"
        DESTINATION "${CMAKE_INSTALL_LIBDIR}/kvxputerzero/vendor"
        USE_SOURCE_PERMISSIONS
    )
endif()
