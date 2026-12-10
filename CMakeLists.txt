cmake_minimum_required(VERSION 3.25)
project(FrameGrab VERSION 1.0.2 LANGUAGES CXX RC)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(NOT WIN32)
  message(FATAL_ERROR "FrameGrab is Windows-only")
endif()

set(LIBMPV_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/third_party/libmpv/extract" CACHE PATH "libmpv package root")
set(LIBMPV_INCLUDE "${LIBMPV_ROOT}/include")
set(LIBMPV_IMPORT "${LIBMPV_ROOT}/libmpv.dll.a")

if(NOT EXISTS "${LIBMPV_IMPORT}")
  message(FATAL_ERROR "libmpv import library not found: ${LIBMPV_IMPORT}. Run scripts/bootstrap.ps1 first.")
endif()

add_library(video_auto_screenshot_core STATIC
  src/utils.cpp
)
target_include_directories(video_auto_screenshot_core PUBLIC src)
target_compile_definitions(video_auto_screenshot_core PUBLIC UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX WINVER=0x0A00 _WIN32_WINNT=0x0A00)

add_executable(FrameGrab WIN32
  src/main.cpp
  src/app.cpp
  resources/app.rc
)
target_include_directories(FrameGrab PRIVATE "${LIBMPV_INCLUDE}")
target_link_libraries(FrameGrab PRIVATE
  video_auto_screenshot_core
  "${LIBMPV_IMPORT}"
  d2d1
  dwrite
  dwmapi
  comctl32
  comdlg32
  shell32
  shlwapi
  ole32
  uuid
  uxtheme
  gdi32
  user32
  advapi32
)
target_compile_definitions(FrameGrab PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX WINVER=0x0A00 _WIN32_WINNT=0x0A00)
target_compile_options(FrameGrab PRIVATE -Wall -Wextra -Wpedantic -Wno-cast-function-type)
target_link_options(FrameGrab PRIVATE -municode -mwindows -static -static-libgcc -static-libstdc++ -Wl,--gc-sections -s)
set_target_properties(FrameGrab PROPERTIES OUTPUT_NAME "FrameGrab")

enable_testing()
add_executable(core_tests tests/core_tests.cpp)
target_link_libraries(core_tests PRIVATE video_auto_screenshot_core)
target_compile_definitions(core_tests PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX WINVER=0x0A00 _WIN32_WINNT=0x0A00)
target_link_options(core_tests PRIVATE -static -static-libgcc -static-libstdc++ -Wl,--gc-sections -s)
add_test(NAME core_tests COMMAND core_tests)

install(TARGETS FrameGrab RUNTIME DESTINATION .)
install(FILES "${LIBMPV_ROOT}/libmpv-2.dll" "${LIBMPV_ROOT}/LICENSE.LGPL" DESTINATION .)
