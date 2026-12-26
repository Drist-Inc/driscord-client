cmake_minimum_required(VERSION 3.25)
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    project(driscord_spaces_foundation LANGUAGES CXX)
    set(CMAKE_CXX_STANDARD 23)
    set(CMAKE_CXX_STANDARD_REQUIRED ON)
    enable_testing()
endif()

add_library(driscord_spaces STATIC
    scene/appearance.cpp
    scene/catalog.cpp
    scene/catalog.hpp
    scene/changes.cpp
    scene/changes.hpp
    scene/coordinates.cpp
    scene/coordinates.hpp
    scene/document.hpp
    scene/movement.cpp
    scene/movement.hpp
    scene/objects.cpp
    scene/rooms.cpp
    scene/scene.cpp
    scene/scene.hpp
    scene/terrain.cpp
    scene/video_router.cpp
    scene/video_router.hpp
    scene/wall_regions.cpp
    scene/wall_regions.hpp
    scene/wall_rooms.cpp
    scene/wall_rooms.hpp
    scene/walls.cpp

    editor/editor.cpp
    editor/editor.hpp
    editor/layout.cpp
    editor/layout.hpp
    editor/objects.cpp
    editor/objects.hpp
    editor/rebase.cpp
    editor/rebase.hpp
    editor/room_save.cpp
    editor/room_save.hpp

    render/builtin.cpp
    render/builtin.hpp
    render/depth.cpp
    render/depth.hpp
    render/floor_layout.cpp
    render/floor_layout.hpp
    render/geometry.cpp
    render/geometry.hpp
    render/groups.cpp
    render/picking.cpp
    render/picking.hpp
    render/pixels.hpp
    render/projection.cpp
    render/projection.hpp
    render/surfaces.cpp
    render/surfaces.hpp
    render/wall_surfaces.cpp
    render/walls.cpp
    render/walls.hpp)
target_include_directories(driscord_spaces PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/../..")
target_compile_features(driscord_spaces PUBLIC cxx_std_23)
if(MSVC)
    target_compile_options(driscord_spaces PRIVATE /W4)
else()
    target_compile_options(driscord_spaces PRIVATE -Wall -Wextra -Wpedantic)
endif()

if(PROJECT_NAME STREQUAL "driscord_spaces_foundation" OR BUILD_TESTS)
    foreach(component IN ITEMS scene walls movement video_router editor render)
        set(test_name "test_spaces_${component}")
        add_executable(${test_name} "../../tests/api/unit/${test_name}.cpp")
        target_link_libraries(${test_name} PRIVATE driscord_spaces)
        if(MSVC)
            target_compile_options(${test_name} PRIVATE /EHsc)
        endif()
        add_test(NAME ${test_name} COMMAND ${test_name})
        set_tests_properties(${test_name} PROPERTIES LABELS "unit;spaces")
        if(BUILD_TESTS AND CMAKE_CROSSCOMPILING_EMULATOR MATCHES "wine")
            set_tests_properties(${test_name} PROPERTIES FIXTURES_REQUIRED wine_prefix)
        endif()
    endforeach()
endif()

option(DRISCORD_BUILD_SPACES_PREVIEW "Build the isolated native Qt Spaces preview" OFF)
if(DRISCORD_BUILD_SPACES_PREVIEW)
    add_subdirectory(preview)
endif()
