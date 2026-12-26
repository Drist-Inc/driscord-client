# Compiles the specialized zero-branch Qt6 RHI video shaders (.vert / .frag)
# with Qt6's qsb into a single reusable static library (`driscord_video_shaders`).
# Each (pixel_format x color_matrix x range) variant is compiled with preprocessor
# constants so the fragment shader contains zero dynamic format/matrix branching.

function(driscord_add_video_shaders)
    if(TARGET driscord_video_shaders)
        return()
    endif()

    find_package(Qt6 REQUIRED COMPONENTS ShaderTools Quick Multimedia)

    set(_shader_src_dir "${CMAKE_SOURCE_DIR}/client/app/media/shaders")
    set(_shader_out_dir "${CMAKE_BINARY_DIR}/generated/video_shaders")
    file(MAKE_DIRECTORY "${_shader_out_dir}")

    set(_qsb_targets --glsl "100es,120,150")
    if(NOT EMSCRIPTEN)
        list(APPEND _qsb_targets --hlsl 50 --msl 12)
    endif()

    set(_generated_qsb "")

    # 1. Shared batchable vertex shader
    set(_vert_out "${_shader_out_dir}/video.vert.qsb")
    add_custom_command(
        OUTPUT "${_vert_out}"
        COMMAND $<TARGET_FILE:Qt6::qsb> ${_qsb_targets} -b -o "${_vert_out}" "${_shader_src_dir}/video.vert"
        DEPENDS "${_shader_src_dir}/video.vert"
        COMMENT "Compiling Qt6 RHI video vertex shader (video.vert.qsb)"
        VERBATIM
    )
    list(APPEND _generated_qsb "${_vert_out}")

    # Helper to compile one specialized fragment shader variant
    macro(_driscord_frag_variant out_name src_file)
        set(_frag_out "${_shader_out_dir}/${out_name}.frag.qsb")
        set(_def_flags "")
        foreach(_def ${ARGN})
            list(APPEND _def_flags -D "${_def}")
        endforeach()
        add_custom_command(
            OUTPUT "${_frag_out}"
            COMMAND $<TARGET_FILE:Qt6::qsb> ${_qsb_targets} ${_def_flags} -o "${_frag_out}" "${_shader_src_dir}/${src_file}"
            DEPENDS "${_shader_src_dir}/${src_file}"
            COMMENT "Compiling specialized Qt6 RHI shader (${out_name}.frag.qsb)"
            VERBATIM
        )
        list(APPEND _generated_qsb "${_frag_out}")
    endmacro()

    # 2. NV12 8-bit specialized variants (6)
    _driscord_frag_variant(video_nv12_bt709_limited  video_nv12.frag MATRIX_BT709  RANGE_LIMITED)
    _driscord_frag_variant(video_nv12_bt709_full     video_nv12.frag MATRIX_BT709  RANGE_FULL)
    _driscord_frag_variant(video_nv12_bt601_limited  video_nv12.frag MATRIX_BT601  RANGE_LIMITED)
    _driscord_frag_variant(video_nv12_bt601_full     video_nv12.frag MATRIX_BT601  RANGE_FULL)
    _driscord_frag_variant(video_nv12_bt2020_limited video_nv12.frag MATRIX_BT2020 RANGE_LIMITED)
    _driscord_frag_variant(video_nv12_bt2020_full    video_nv12.frag MATRIX_BT2020 RANGE_FULL)

    # 3. P010 10-bit specialized variants (4)
    _driscord_frag_variant(video_p010_bt709_limited  video_nv12.frag BITS_10 MATRIX_BT709  RANGE_LIMITED)
    _driscord_frag_variant(video_p010_bt709_full     video_nv12.frag BITS_10 MATRIX_BT709  RANGE_FULL)
    _driscord_frag_variant(video_p010_bt2020_limited video_nv12.frag BITS_10 MATRIX_BT2020 RANGE_LIMITED)
    _driscord_frag_variant(video_p010_bt2020_full    video_nv12.frag BITS_10 MATRIX_BT2020 RANGE_FULL)

    # 4. I420 (YUV420P) 8-bit specialized variants (6)
    _driscord_frag_variant(video_i420_bt709_limited  video_i420.frag MATRIX_BT709  RANGE_LIMITED)
    _driscord_frag_variant(video_i420_bt709_full     video_i420.frag MATRIX_BT709  RANGE_FULL)
    _driscord_frag_variant(video_i420_bt601_limited  video_i420.frag MATRIX_BT601  RANGE_LIMITED)
    _driscord_frag_variant(video_i420_bt601_full     video_i420.frag MATRIX_BT601  RANGE_FULL)
    _driscord_frag_variant(video_i420_bt2020_limited video_i420.frag MATRIX_BT2020 RANGE_LIMITED)
    _driscord_frag_variant(video_i420_bt2020_full    video_i420.frag MATRIX_BT2020 RANGE_FULL)

    # 5. Packed RGB / BGR passthrough variants (4)
    _driscord_frag_variant(video_bgra video_rgb.frag SWIZZLE_BGRA)
    _driscord_frag_variant(video_bgrx video_rgb.frag SWIZZLE_BGRA OPAQUE_ALPHA)
    _driscord_frag_variant(video_rgba video_rgb.frag)
    _driscord_frag_variant(video_rgbx video_rgb.frag OPAQUE_ALPHA)

    # 6. Camera Fast Guided Filter GPU compositor (256x144 RG16F (a,b) + background texture)
    _driscord_frag_variant(camera_guided_composite camera_guided_composite.frag)

    add_library(driscord_video_shaders STATIC
        "${CMAKE_SOURCE_DIR}/client/app/media/VideoShaderCatalog.h"
        "${CMAKE_SOURCE_DIR}/client/app/media/VideoShaderCatalog.cpp"
    )
    target_include_directories(driscord_video_shaders PUBLIC
        "${CMAKE_SOURCE_DIR}/client/app"
    )
    target_link_libraries(driscord_video_shaders PUBLIC
        Qt6::Core
        Qt6::Gui
        Qt6::Multimedia
        Qt6::MultimediaPrivate
    )
    if(MSVC)
        target_compile_options(driscord_video_shaders PRIVATE /W4)
    else()
        target_compile_options(driscord_video_shaders PRIVATE -Wall -Wextra)
    endif()

    qt_add_resources(driscord_video_shaders "driscord_video_shaders"
        PREFIX "/driscord/shaders"
        BASE "${_shader_out_dir}"
        FILES ${_generated_qsb}
    )
endfunction()
