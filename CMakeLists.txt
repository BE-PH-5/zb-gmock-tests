# zb-gmock-tests: googletest / gmock unit tests for zotbins firmware that run on a pc
# it builds and runs on linux, wsl or macos, nothing here gets flashed to a board
cmake_minimum_required(VERSION 3.22)
project(zb_gmock_tests CXX)

set(CMAKE_CXX_STANDARD 17)          # googletest 1.17 and newer need c++17
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

include(FetchContent)

# googletest + gmock, pinned to one version. cmake downloads it into build/_deps the first
# time, so there's nothing to install by hand
# if you already have a copy, configure with -DFETCHCONTENT_SOURCE_DIR_GOOGLETEST=/path/to/googletest
FetchContent_Declare(googletest
  GIT_REPOSITORY https://github.com/google/googletest.git
  GIT_TAG        v1.18.0           # commit 063de7e
  GIT_SHALLOW    TRUE)
set(INSTALL_GTEST OFF CACHE BOOL "" FORCE)
set(gtest_force_shared_crt ON CACHE BOOL "" FORCE)  # only matters for msvc on windows

# esp32-camera, the same version my camera branch pins in dependencies.lock
# (zb-camera-module pins 2.2.0, but its tests mock cam_source so they never use these headers)
# i only use its headers, so the tests get the real camera_config_t and camera_fb_t and
# can't drift from the driver's actual structs
# SOURCE_SUBDIR points at a folder with no CMakeLists.txt, so it gets downloaded but not built
FetchContent_Declare(esp32_camera
  GIT_REPOSITORY https://github.com/espressif/esp32-camera.git
  GIT_TAG        v2.1.8
  GIT_SHALLOW    TRUE
  SOURCE_SUBDIR  headers-only-not-built)

FetchContent_MakeAvailable(googletest esp32_camera)

enable_testing()
include(GoogleTest)

set(UT ${CMAKE_CURRENT_SOURCE_DIR}/under_test)
set(FAKES ${CMAKE_CURRENT_SOURCE_DIR}/fakes)

# fake freertos, esp_timer, esp_log, arduino and so on, so the firmware compiles on a pc
add_library(fakes STATIC fakes/fake_rtos.cpp)
target_include_directories(fakes PUBLIC ${FAKES})
target_compile_options(fakes PRIVATE -Wall -Wextra)

function(zb_test name)
  cmake_parse_arguments(T "" "" "SOURCES;INCLUDES" ${ARGN})
  add_executable(${name} ${T_SOURCES})
  # fakes go first so <freertos/FreeRTOS.h> and friends find the fake versions
  target_include_directories(${name} PRIVATE ${FAKES} ${T_INCLUDES})
  target_link_libraries(${name} PRIVATE fakes GTest::gmock_main)
  # -Wno-unused-parameter because the firmware's task functions take a void* they don't use
  target_compile_options(${name} PRIVATE -Wall -Wextra -Wno-unused-parameter)
  gtest_discover_tests(${name})
endfunction()

# Mcp23017Hal: SonarMcp.cpp compiled as is, Mcp23017.cpp replaced by the test (link seam)
zb_test(test_sonar_mcp
  SOURCES  tests/test_sonar_mcp.cpp ${UT}/mcp23017hal/SonarMcp.cpp
  INCLUDES ${UT}/mcp23017hal)

# zb-camera-module main.cpp: the test #includes it, its components get replaced by gmock
zb_test(test_camera_module
  SOURCES  tests/test_camera_module.cpp
  INCLUDES ${UT}/zb_camera_module ${UT}/zb_camera_module/include)

# my camera program before the refactor (ZotbinsCore ben-zotbins-board-camera main.cpp):
# the test #includes it, the esp32-camera driver gets replaced by gmock, and the real driver
# headers are used for the structs
zb_test(test_camera_bench
  SOURCES  tests/test_camera_bench.cpp
  INCLUDES ${UT}/zbcore_cam ${esp32_camera_SOURCE_DIR}/driver/include)

# ---------------------------------------------------------------------------
# my camera program after the refactor (under_test/zbcore_cam_refactored/, branch
# ben-camera-refactor): the same program split into camera_pins.h, camera_app.h/.cpp and a
# main.cpp that only has app_main()
set(REF ${UT}/zbcore_cam_refactored)
# the same warning flags esp-idf v6.1.1 builds components with (tools/cmake/build.cmake),
# so a warning that would stop idf.py build stops this build too
set_source_files_properties(${REF}/camera_app.cpp ${REF}/main.cpp PROPERTIES COMPILE_OPTIONS
  "-Wall;-Werror;-Wno-error=unused-function;-Wno-error=unused-variable;-Wno-error=unused-but-set-variable;-Wno-error=deprecated-declarations;-Wextra;-Wno-error=extra;-Wno-unused-parameter;-Wno-sign-compare")

# normal unit tests: camera_app.cpp gets linked like any other file, no #include of
# main.cpp and no exception trick
zb_test(test_camera_bench_refactored
  SOURCES  tests/test_camera_bench_refactored.cpp ${REF}/camera_app.cpp ${REF}/main.cpp
  INCLUDES ${REF} ${esp32_camera_SOURCE_DIR}/driver/include)

# old vs new: the same scripted scenarios through both versions have to print exactly the
# same thing (driver calls, configs, logs, serial bytes, timing)
add_executable(trace_original tests/trace_camera.cpp)
target_compile_definitions(trace_original PRIVATE TRACE_ORIGINAL)
target_include_directories(trace_original PRIVATE ${FAKES} ${UT}/zbcore_cam ${esp32_camera_SOURCE_DIR}/driver/include)
target_link_libraries(trace_original PRIVATE fakes)

add_executable(trace_refactored tests/trace_camera.cpp ${REF}/camera_app.cpp)
target_include_directories(trace_refactored PRIVATE ${FAKES} ${REF} ${esp32_camera_SOURCE_DIR}/driver/include)
target_link_libraries(trace_refactored PRIVATE fakes)

add_test(NAME refactor_matches_original
  COMMAND ${CMAKE_COMMAND} -DA=$<TARGET_FILE:trace_original> -DB=$<TARGET_FILE:trace_refactored>
          -DOUT_DIR=${CMAKE_CURRENT_BINARY_DIR} -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/compare_traces.cmake)
