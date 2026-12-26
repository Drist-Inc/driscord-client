# Pure-CMake resolver and verifier for the pinned desktop CEF binary SDK.
# Included by cmake/deps/CefActivities.cmake during configure, and also runnable
# standalone via:
#   cmake -DDRISCORD_CEF_TARGET=<linux|windows|mac> \
#         [-DDRISCORD_CEF_OUT_FILE=<path>] -P cmake/deps/CEFFetch.cmake

include_guard(GLOBAL)

set(_DRISCORD_CEF_DEFAULT_UPSTREAM_BASE_URL "https://cef-builds.spotifycdn.com")
set(_DRISCORD_CEF_DOWNLOAD_TIMEOUT 600)
set(_DRISCORD_CEF_INACTIVITY_TIMEOUT 60)
set(_DRISCORD_CEF_LOCK_TIMEOUT 720)
set(_DRISCORD_CEF_EVICT_MAX_AGE_SECONDS 2592000)

function(_driscord_cef_target_files target out_lib_var out_extra_var)
    if(target STREQUAL "linux")
        set(${out_lib_var} "libcef.so" PARENT_SCOPE)
        set(${out_extra_var}
            "Release/chrome-sandbox"
            "Release/v8_context_snapshot.bin"
            "Resources/icudtl.dat"
            "Resources/resources.pak"
            "Resources/chrome_100_percent.pak"
            "Resources/chrome_200_percent.pak"
            "Resources/locales/en-US.pak"
            PARENT_SCOPE)
    elseif(target STREQUAL "windows")
        set(${out_lib_var} "libcef.dll" PARENT_SCOPE)
        set(${out_extra_var}
            "Release/libcef.lib"
            "Release/bootstrap.exe"
            "Release/chrome_elf.dll"
            "Release/v8_context_snapshot.bin"
            "Resources/icudtl.dat"
            "Resources/resources.pak"
            "Resources/chrome_100_percent.pak"
            "Resources/chrome_200_percent.pak"
            "Resources/locales/en-US.pak"
            PARENT_SCOPE)
    elseif(target STREQUAL "mac")
        set(${out_lib_var} "Chromium Embedded Framework.framework/Chromium Embedded Framework" PARENT_SCOPE)
        set(${out_extra_var}
            "Release/Chromium Embedded Framework.framework/Resources/icudtl.dat"
            "Release/Chromium Embedded Framework.framework/Resources/resources.pak"
            "Release/Chromium Embedded Framework.framework/Resources/chrome_100_percent.pak"
            "Release/Chromium Embedded Framework.framework/Resources/chrome_200_percent.pak"
            "Release/Chromium Embedded Framework.framework/Resources/en.lproj/locale.pak"
            PARENT_SCOPE)
    else()
        message(FATAL_ERROR "Unsupported CEF target: ${target}")
    endif()
endfunction()

function(_driscord_cef_target_library target out_lib_var)
    _driscord_cef_target_files("${target}" _lib _unused_extra)
    set(${out_lib_var} "${_lib}" PARENT_SCOPE)
endfunction()

function(driscord_verify_cef_sdk sdk_dir target pin_json out_ok_var out_err_var)
    _driscord_cef_target_files("${target}" _library _platform_files)
    set(_header_path "${sdk_dir}/include/cef_version.h")
    if(NOT EXISTS "${_header_path}" OR IS_DIRECTORY "${_header_path}")
        set(${out_ok_var} FALSE PARENT_SCOPE)
        set(${out_err_var} "CEF SDK version header missing: ${_header_path}" PARENT_SCOPE)
        return()
    endif()

    string(JSON _expected_version GET "${pin_json}" "version")
    string(JSON _expected_commit GET "${pin_json}" "commit")
    file(READ "${_header_path}" _header_text)
    string(FIND "${_header_text}" "#define CEF_VERSION \"${_expected_version}\"" _ver_pos)
    string(FIND "${_header_text}" "#define CEF_COMMIT_HASH \"${_expected_commit}\"" _commit_pos)
    if(_ver_pos EQUAL -1 OR _commit_pos EQUAL -1)
        set(${out_ok_var} FALSE PARENT_SCOPE)
        set(${out_err_var} "CEF SDK version mismatch: ${sdk_dir} (expected ${_expected_version} / ${_expected_commit})" PARENT_SCOPE)
        return()
    endif()

    set(_required_files
        "cmake/FindCEF.cmake"
        "libcef_dll/CMakeLists.txt"
        "LICENSE.txt"
        "Release/${_library}"
        ${_platform_files})
    foreach(_rel IN LISTS _required_files)
        set(_full "${sdk_dir}/${_rel}")
        if(NOT EXISTS "${_full}" OR IS_DIRECTORY "${_full}")
            set(${out_ok_var} FALSE PARENT_SCOPE)
            set(${out_err_var} "CEF SDK is incomplete: ${_full}" PARENT_SCOPE)
            return()
        endif()
        file(SIZE "${_full}" _fsize)
        if(_fsize EQUAL 0)
            set(${out_ok_var} FALSE PARENT_SCOPE)
            set(${out_err_var} "CEF SDK file is empty: ${_full}" PARENT_SCOPE)
            return()
        endif()
    endforeach()

    string(JSON _expected_lib_sha GET "${pin_json}" "targets" "${target}" "library_sha256")
    string(LENGTH "${_expected_lib_sha}" _lib_sha_len)
    if(NOT _lib_sha_len EQUAL 64 OR NOT _expected_lib_sha MATCHES "^[a-f0-9]+$")
        set(${out_ok_var} FALSE PARENT_SCOPE)
        set(${out_err_var} "Invalid CEF library_sha256 pin for ${target}: ${_expected_lib_sha}" PARENT_SCOPE)
        return()
    endif()
    file(SHA256 "${sdk_dir}/Release/${_library}" _actual_lib_sha)
    if(NOT _actual_lib_sha STREQUAL _expected_lib_sha)
        set(${out_ok_var} FALSE PARENT_SCOPE)
        set(${out_err_var} "CEF SDK library checksum mismatch: ${sdk_dir}/Release/${_library} (expected ${_expected_lib_sha}, got ${_actual_lib_sha})" PARENT_SCOPE)
        return()
    endif()

    set(${out_ok_var} TRUE PARENT_SCOPE)
    set(${out_err_var} "" PARENT_SCOPE)
endfunction()

function(_driscord_evict_cef_cache cache_dir keep_name)
    string(TIMESTAMP _now "%s" UTC)
    if(NOT _now MATCHES "^[0-9]+$")
        return()
    endif()
    file(GLOB _entries LIST_DIRECTORIES true "${cache_dir}/*")
    foreach(_entry IN LISTS _entries)
        if(NOT IS_DIRECTORY "${_entry}")
            continue()
        endif()
        get_filename_component(_entry_name "${_entry}" NAME)
        if(_entry_name STREQUAL keep_name)
            continue()
        endif()
        if(NOT _entry_name MATCHES "^(linux|windows|mac)-([a-f0-9]+)$")
            continue()
        endif()
        string(LENGTH "${CMAKE_MATCH_2}" _hex_len)
        if(NOT _hex_len EQUAL 64)
            continue()
        endif()
        set(_evict_lock "${cache_dir}/${_entry_name}.lock")
        file(LOCK "${_evict_lock}" TIMEOUT 0 RESULT_VARIABLE _evict_lock_res)
        if(NOT _evict_lock_res EQUAL 0)
            continue()
        endif()
        if(EXISTS "${_entry}")
            file(TIMESTAMP "${_entry}" _mtime "%s" UTC)
            if(_mtime MATCHES "^[0-9]+$")
                math(EXPR _age "${_now} - ${_mtime}")
                if(_age GREATER ${_DRISCORD_CEF_EVICT_MAX_AGE_SECONDS})
                    file(REMOVE_RECURSE "${_entry}")
                endif()
            endif()
        endif()
        file(LOCK "${_evict_lock}" RELEASE)
    endforeach()
endfunction()

function(driscord_ensure_cef_sdk target out_sdk_var)
    if(DEFINED DRISCORD_CEF_REPO_ROOT AND NOT DRISCORD_CEF_REPO_ROOT STREQUAL "")
        set(_repo_root "${DRISCORD_CEF_REPO_ROOT}")
    else()
        get_filename_component(_repo_root "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/../.." ABSOLUTE)
    endif()

    set(_pin_file "${_repo_root}/third_party/cef.json")
    if(NOT EXISTS "${_pin_file}")
        message(FATAL_ERROR "CEF binary SDK pin is missing: ${_pin_file}")
    endif()
    file(READ "${_pin_file}" _pin_json)
    string(JSON _version GET "${_pin_json}" "version")
    string(JSON _platform GET "${_pin_json}" "targets" "${target}" "platform")
    string(JSON _archive_sha GET "${_pin_json}" "targets" "${target}" "sha256")
    string(LENGTH "${_archive_sha}" _sha_len)
    if(NOT _sha_len EQUAL 64 OR NOT _archive_sha MATCHES "^[a-f0-9]+$")
        message(FATAL_ERROR "Invalid CEF SDK sha256 pin for ${target}: ${_archive_sha}")
    endif()

    string(JSON _oci_sha ERROR_VARIABLE _oci_sha_err GET "${_pin_json}" "targets" "${target}" "oci_sha256")
    if(_oci_sha_err)
        set(_oci_sha "")
    else()
        string(LENGTH "${_oci_sha}" _oci_sha_len)
        if(NOT _oci_sha_len EQUAL 64 OR NOT _oci_sha MATCHES "^[a-f0-9]+$")
            message(FATAL_ERROR "Invalid CEF SDK oci_sha256 pin for ${target}: ${_oci_sha}")
        endif()
    endif()

    if(NOT "$ENV{DRISCORD_CEF_SDK_CACHE}" STREQUAL "")
        set(_cache "$ENV{DRISCORD_CEF_SDK_CACHE}/cmake-v1")
    else()
        set(_cache "${_repo_root}/.cache/cef-sdk/cmake-v1")
    endif()
    get_filename_component(_cache "${_cache}" ABSOLUTE)
    file(MAKE_DIRECTORY "${_cache}")

    set(_name "${target}-${_archive_sha}")
    set(_sdk "${_cache}/${_name}")

    # Primary: pinned Zot OCI supply blob (fast pre-packed tar.gz verified against oci_sha256).
    set(_supply "$ENV{DRISCORD_CEF_SDK_REGISTRY}")
    if(_supply STREQUAL "")
        set(_supply "$ENV{CI_SUPPLY_URL}")
    endif()
    string(STRIP "${_supply}" _supply)
    string(REGEX REPLACE "/+$" "" _supply "${_supply}")
    string(REGEX REPLACE "/blobs$" "" _supply "${_supply}")
    set(_oci_blob_url "")
    if(NOT _supply STREQUAL "" AND NOT _oci_sha STREQUAL "")
        set(_oci_blob_url "${_supply}/blobs/sha256:${_oci_sha}")
    endif()

    # Fallback: HTTP fetch mirror (CI_FETCH_URL) -> upstream Spotify CDN tar.bz2 verified against sha256.
    set(_filename "cef_binary_${_version}_${_platform}_minimal.tar.bz2")
    string(REPLACE "+" "%2B" _encoded_filename "${_filename}")
    set(_upstream_urls "")
    if(DEFINED ENV{DRISCORD_CEF_UPSTREAM_BASE_URL})
        set(_upstream_base "$ENV{DRISCORD_CEF_UPSTREAM_BASE_URL}")
    else()
        set(_upstream_base "${_DRISCORD_CEF_DEFAULT_UPSTREAM_BASE_URL}")
    endif()
    string(STRIP "${_upstream_base}" _upstream_base)
    string(REGEX REPLACE "/+$" "" _upstream_base "${_upstream_base}")
    if(NOT _upstream_base STREQUAL "")
        set(_direct_url "${_upstream_base}/${_encoded_filename}")
        set(_fetch_prefix "$ENV{CI_FETCH_URL}")
        string(STRIP "${_fetch_prefix}" _fetch_prefix)
        string(REGEX REPLACE "/+$" "" _fetch_prefix "${_fetch_prefix}")
        if(NOT _fetch_prefix STREQUAL "" AND _direct_url MATCHES "^https://(.+)$")
            list(APPEND _upstream_urls "${_fetch_prefix}/${CMAKE_MATCH_1}")
        endif()
        list(APPEND _upstream_urls "${_direct_url}")
    endif()

    set(_has_remote FALSE)
    if(NOT _oci_blob_url STREQUAL "" OR _upstream_urls)
        set(_has_remote TRUE)
    endif()

    # Keep lock files on disk so concurrent processes always lock the same inode.
    file(LOCK "${_cache}/${_name}.lock" GUARD FUNCTION
        TIMEOUT ${_DRISCORD_CEF_LOCK_TIMEOUT}
        RESULT_VARIABLE _lock_res)
    if(NOT _lock_res EQUAL 0)
        message(FATAL_ERROR
            "Timed out after ${_DRISCORD_CEF_LOCK_TIMEOUT}s waiting for CEF SDK cache lock "
            "${_cache}/${_name}.lock (${_lock_res}). Check for a stalled build process.")
    endif()

    # Remove any abandoned staging directories for this exact SDK left by an interrupted run.
    file(GLOB _stale_staging LIST_DIRECTORIES true "${_cache}/.cef-${_name}-*")
    foreach(_old_stage IN LISTS _stale_staging)
        file(REMOVE_RECURSE "${_old_stage}")
    endforeach()

    if(EXISTS "${_sdk}")
        driscord_verify_cef_sdk("${_sdk}" "${target}" "${_pin_json}" _ok _err)
        if(NOT _ok)
            if(NOT _has_remote)
                message(FATAL_ERROR "Cached CEF SDK at ${_sdk} is invalid (${_err}).")
            endif()
            message(STATUS "Repairing invalid cached CEF SDK ${_name}: ${_err}")
            file(REMOVE_RECURSE "${_sdk}")
        endif()
    endif()

    if(NOT EXISTS "${_sdk}")
        if(NOT _has_remote)
            message(FATAL_ERROR
                "CEF binary SDK ${_name} is not cached at ${_sdk} and no remote source is configured.")
        endif()

        string(RANDOM LENGTH 8 _rand)
        set(_tmp "${_cache}/.cef-${_name}-${_rand}")
        file(MAKE_DIRECTORY "${_tmp}")
        set(_staging "${_tmp}/sdk")
        set(_oci_hit FALSE)

        if(NOT _oci_blob_url STREQUAL "")
            set(_oci_archive "${_tmp}/sdk.tar.gz")
            message(STATUS "Fetching CEF SDK ${_name} from pinned OCI supply blob...")
            file(DOWNLOAD "${_oci_blob_url}" "${_oci_archive}"
                TLS_VERIFY ON
                TIMEOUT ${_DRISCORD_CEF_DOWNLOAD_TIMEOUT}
                INACTIVITY_TIMEOUT ${_DRISCORD_CEF_INACTIVITY_TIMEOUT}
                STATUS _oci_status
                LOG _oci_log)
            list(GET _oci_status 0 _oci_code)
            list(GET _oci_status 1 _oci_msg)
            if(_oci_code EQUAL 0)
                file(SHA256 "${_oci_archive}" _actual_oci_sha)
                if(NOT _actual_oci_sha STREQUAL _oci_sha)
                    file(REMOVE_RECURSE "${_tmp}")
                    message(FATAL_ERROR
                        "Downloaded CEF OCI archive sha256 mismatch for ${_name}: "
                        "expected ${_oci_sha}, got ${_actual_oci_sha}")
                endif()
                file(MAKE_DIRECTORY "${_staging}")
                execute_process(
                    COMMAND "${CMAKE_COMMAND}" -E tar xf "${_oci_archive}"
                    WORKING_DIRECTORY "${_staging}"
                    RESULT_VARIABLE _tar_rc
                    ERROR_VARIABLE _tar_err)
                file(REMOVE "${_oci_archive}")
                if(NOT _tar_rc EQUAL 0)
                    file(REMOVE_RECURSE "${_tmp}")
                    message(FATAL_ERROR "Failed to extract CEF OCI archive for ${_name}: ${_tar_err}")
                endif()
                set(_oci_hit TRUE)
            elseif(_oci_code EQUAL 22 AND _oci_log MATCHES "HTTP/[0-9.]+ 404")
                file(REMOVE "${_oci_archive}")
                if(_upstream_urls)
                    message(STATUS "CEF OCI supply miss (404) for ${_name}; falling back to archive mirror/upstream")
                endif()
            else()
                file(REMOVE_RECURSE "${_tmp}")
                message(FATAL_ERROR "CEF OCI supply download failed for ${_oci_blob_url}: ${_oci_msg} (code ${_oci_code})")
            endif()
        endif()

        if(NOT _oci_hit)
            if(NOT _upstream_urls)
                file(REMOVE_RECURSE "${_tmp}")
                message(FATAL_ERROR "CEF binary SDK ${_name} was not found in ${_oci_blob_url}.")
            endif()
            set(_bz2_archive "${_tmp}/source.tar.bz2")
            set(_downloaded FALSE)
            set(_errors "")
            foreach(_url IN LISTS _upstream_urls)
                message(STATUS "Fetching CEF binary SDK ${_name} from ${_url}...")
                file(DOWNLOAD "${_url}" "${_bz2_archive}"
                    TLS_VERIFY ON
                    TIMEOUT ${_DRISCORD_CEF_DOWNLOAD_TIMEOUT}
                    INACTIVITY_TIMEOUT ${_DRISCORD_CEF_INACTIVITY_TIMEOUT}
                    STATUS _dl_status
                    LOG _dl_log)
                list(GET _dl_status 0 _dl_code)
                list(GET _dl_status 1 _dl_msg)
                if(_dl_code EQUAL 0)
                    file(SHA256 "${_bz2_archive}" _actual_sha)
                    if(NOT _actual_sha STREQUAL _archive_sha)
                        file(REMOVE_RECURSE "${_tmp}")
                        message(FATAL_ERROR
                            "Downloaded CEF SDK sha256 mismatch from ${_url}: "
                            "expected ${_archive_sha}, got ${_actual_sha}")
                    endif()
                    set(_downloaded TRUE)
                    break()
                endif()
                file(REMOVE "${_bz2_archive}")
                list(APPEND _errors "${_url}: ${_dl_msg} (code ${_dl_code})")
            endforeach()
            if(NOT _downloaded)
                file(REMOVE_RECURSE "${_tmp}")
                string(JOIN "; " _err_str ${_errors})
                message(FATAL_ERROR "Failed to download CEF binary SDK ${_name}: ${_err_str}")
            endif()

            set(_unpack "${_tmp}/unpack")
            file(MAKE_DIRECTORY "${_unpack}")
            execute_process(
                COMMAND "${CMAKE_COMMAND}" -E tar xf "${_bz2_archive}"
                WORKING_DIRECTORY "${_unpack}"
                RESULT_VARIABLE _tar_rc
                ERROR_VARIABLE _tar_err)
            file(REMOVE "${_bz2_archive}")
            if(NOT _tar_rc EQUAL 0)
                file(REMOVE_RECURSE "${_tmp}")
                message(FATAL_ERROR "Failed to extract CEF archive ${_filename}: ${_tar_err}")
            endif()
            string(REGEX REPLACE "\\.tar\\.bz2$" "" _top_dir "${_filename}")
            if(NOT IS_DIRECTORY "${_unpack}/${_top_dir}")
                file(REMOVE_RECURSE "${_tmp}")
                message(FATAL_ERROR "Extracted CEF archive missing top-level directory ${_top_dir}")
            endif()
            file(RENAME "${_unpack}/${_top_dir}" "${_staging}")
        endif()

        driscord_verify_cef_sdk("${_staging}" "${target}" "${_pin_json}" _stage_ok _stage_err)
        if(NOT _stage_ok)
            file(REMOVE_RECURSE "${_tmp}")
            message(FATAL_ERROR "Downloaded CEF SDK failed verification: ${_stage_err}")
        endif()

        file(RENAME "${_staging}" "${_sdk}" RESULT _rename_res)
        if(NOT _rename_res STREQUAL "0")
            if(EXISTS "${_sdk}")
                driscord_verify_cef_sdk("${_sdk}" "${target}" "${_pin_json}" _race_ok _race_err)
                if(NOT _race_ok)
                    file(REMOVE_RECURSE "${_tmp}")
                    message(FATAL_ERROR
                        "Failed to install CEF SDK at ${_sdk} (${_rename_res}); existing target is invalid: ${_race_err}")
                endif()
            else()
                file(REMOVE_RECURSE "${_tmp}")
                message(FATAL_ERROR "Failed to install CEF SDK at ${_sdk}: ${_rename_res}")
            endif()
        endif()
        file(REMOVE_RECURSE "${_tmp}")
    endif()

    driscord_verify_cef_sdk("${_sdk}" "${target}" "${_pin_json}" _final_ok _final_err)
    if(NOT _final_ok)
        message(FATAL_ERROR "CEF SDK verification failed at ${_sdk}: ${_final_err}")
    endif()

    file(TOUCH_NOCREATE "${_sdk}")
    _driscord_evict_cef_cache("${_cache}" "${_name}")
    set(${out_sdk_var} "${_sdk}" PARENT_SCOPE)
endfunction()

if(CMAKE_SCRIPT_MODE_FILE)
    file(REAL_PATH "${CMAKE_SCRIPT_MODE_FILE}" _script_mode_real)
    file(REAL_PATH "${CMAKE_CURRENT_LIST_FILE}" _this_file_real)
    if(_script_mode_real STREQUAL _this_file_real)
        if(DEFINED DRISCORD_CEF_TARGET AND NOT DRISCORD_CEF_TARGET STREQUAL "")
            set(_target "${DRISCORD_CEF_TARGET}")
        elseif(NOT "$ENV{DRISCORD_CEF_TARGET}" STREQUAL "")
            set(_target "$ENV{DRISCORD_CEF_TARGET}")
        else()
            set(_target "linux")
        endif()
        driscord_ensure_cef_sdk("${_target}" _resolved_cef)
        if(DEFINED DRISCORD_CEF_OUT_FILE AND NOT DRISCORD_CEF_OUT_FILE STREQUAL "")
            file(WRITE "${DRISCORD_CEF_OUT_FILE}" "${_resolved_cef}\n")
        else()
            message(STATUS "${_resolved_cef}")
        endif()
    endif()
endif()
