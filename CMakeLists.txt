cmake_minimum_required(VERSION 3.24)
project(qtitpcwebcam LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)

if(NOT WIN32)
  message(FATAL_ERROR "qtitpcwebcam Windows components require Windows")
endif()

add_subdirectory(windows/desktop)
add_subdirectory(windows/virtual-camera/directshow)
add_subdirectory(windows/virtual-camera/media-foundation)

# Unit/integration tests (windows only, console binaries).
add_subdirectory(tests/windows)
