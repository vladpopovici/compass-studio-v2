cmake_minimum_required(VERSION 3.25)
project(compass-studio VERSION 2.0.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_AUTOMOC ON)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE RelWithDebInfo)
endif()

find_package(Qt6 6.8 REQUIRED COMPONENTS Core Gui Widgets OpenGL OpenGLWidgets Test)
find_package(SQLite3 REQUIRED)
find_package(Threads REQUIRED)
set(SQLITE_TARGET SQLite::SQLite3)
if(TARGET SQLite3::SQLite3)  # the name since CMake 4.3
  set(SQLITE_TARGET SQLite3::SQLite3)
endif()

include(FetchContent)
# Reads the Blosc-compressed chunks of the image store; bundles zstd and LZ4.
set(CMAKE_POLICY_VERSION_MINIMUM 3.5)  # c-blosc 1.21.6 asks for an older CMake
set(BUILD_SHARED OFF CACHE BOOL "" FORCE)
set(BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(BUILD_FUZZERS OFF CACHE BOOL "" FORCE)
set(BUILD_BENCHMARKS OFF CACHE BOOL "" FORCE)
set(BLOSC_INSTALL OFF CACHE BOOL "" FORCE)
FetchContent_Declare(blosc GIT_REPOSITORY https://github.com/Blosc/c-blosc GIT_TAG v1.21.6 GIT_SHALLOW ON
                     EXCLUDE_FROM_ALL)
FetchContent_MakeAvailable(blosc)
# Header-only triangulation, used by the GPU renderer for polygon fills.
FetchContent_Declare(earcut GIT_REPOSITORY https://github.com/mapbox/earcut.hpp GIT_TAG v2.2.4 GIT_SHALLOW ON
                     SOURCE_SUBDIR none)
FetchContent_MakeAvailable(earcut)

add_library(compass_studio_core STATIC
  src/core/parallel.cpp
  src/image/zarr_pyramid.cpp src/image/tile_cache.cpp src/image/label_map.cpp
  src/annot/polygon_set.cpp src/annot/annotation_store.cpp
  src/annot/geometry.cpp src/annot/database.cpp src/annot/sidecar.cpp src/annot/geojson.cpp src/annot/object_scan.cpp
  src/convert/mask_tracer.cpp src/convert/layer_to_mask.cpp
  src/render/tile_plan.cpp src/render/marks.cpp src/render/cpu_renderer.cpp src/render/gpu_renderer.cpp)
target_include_directories(compass_studio_core PUBLIC src
  PRIVATE ${blosc_SOURCE_DIR}/blosc ${earcut_SOURCE_DIR}/include)
target_link_libraries(compass_studio_core PUBLIC Qt6::Core Qt6::Gui Qt6::OpenGL Threads::Threads
  PRIVATE blosc_static ${SQLITE_TARGET})
target_compile_options(compass_studio_core PRIVATE -Wall -Wextra)

add_library(compass_studio_ui STATIC
  src/ui/canvas.cpp src/ui/map_widgets.cpp src/ui/mask_panel.cpp src/ui/annotation_panel.cpp src/ui/annotation_actions.cpp src/ui/editor.cpp src/ui/tools.cpp src/ui/object_list.cpp
  src/ui/inspector.cpp src/ui/edit_bar.cpp src/ui/icons.cpp src/ui/image_dialog.cpp src/ui/settings.cpp src/ui/settings_dialog.cpp
  src/ui/about_dialog.cpp src/ui/display_panel.cpp src/ui/help_window.cpp src/ui/theme.cpp src/ui/main_window.cpp)
target_link_libraries(compass_studio_ui PUBLIC compass_studio_core Qt6::Widgets Qt6::OpenGLWidgets)
target_compile_options(compass_studio_ui PRIVATE -Wall -Wextra)
# The user guide is the help of the application.
file(GLOB guide CONFIGURE_DEPENDS docs/user/*.md docs/user/images/*.png)
qt_add_resources(compass_studio_ui guide PREFIX /help BASE docs/user FILES ${guide})

add_executable(compass-studio-v2 src/app/main.cpp src/app/bench.cpp src/app/command_line.cpp)
target_compile_definitions(compass-studio-v2 PRIVATE COMPASS_STUDIO_VERSION="${PROJECT_VERSION}-test")
target_link_libraries(compass-studio-v2 PRIVATE compass_studio_ui)
qt_add_resources(compass-studio-v2 icon PREFIX / BASE packaging FILES packaging/compass-studio-v2.png)
target_compile_options(compass-studio-v2 PRIVATE -Wall -Wextra)

enable_testing()
add_executable(core_tests tests/core_tests.cpp)
target_link_libraries(core_tests PRIVATE compass_studio_core ${SQLITE_TARGET})
add_test(NAME core_tests COMMAND core_tests)
add_executable(ui_tests tests/ui_tests.cpp)
target_link_libraries(ui_tests PRIVATE compass_studio_ui Qt6::Test ${SQLITE_TARGET})
add_test(NAME ui_tests COMMAND ui_tests)
set_tests_properties(ui_tests PROPERTIES ENVIRONMENT QT_QPA_PLATFORM=offscreen)
# Whether the guides still match the application.
add_executable(docs_tests tests/docs_tests.cpp src/app/command_line.cpp)
target_link_libraries(docs_tests PRIVATE compass_studio_ui Qt6::Test)
target_compile_definitions(docs_tests PRIVATE SOURCE_FOLDER="${CMAKE_SOURCE_DIR}")
add_test(NAME docs_tests COMMAND docs_tests)
set_tests_properties(docs_tests PROPERTIES ENVIRONMENT QT_QPA_PLATFORM=offscreen)

# `cmake --build build --target pictures` makes the pictures of the guides again, from a
# computer-generated slide.
add_executable(make_pictures EXCLUDE_FROM_ALL tools/make_pictures.cpp)
target_link_libraries(make_pictures PRIVATE compass_studio_ui Qt6::Test blosc_static)
target_include_directories(make_pictures PRIVATE ${blosc_SOURCE_DIR}/blosc)
add_custom_target(pictures COMMAND ${CMAKE_COMMAND} -E env QT_QPA_PLATFORM=offscreen $<TARGET_FILE:make_pictures> ${CMAKE_SOURCE_DIR}/docs
                  DEPENDS make_pictures VERBATIM)

add_subdirectory(packaging)
