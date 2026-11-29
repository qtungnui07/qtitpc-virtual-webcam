# qtitpcwebcam Desktop — native Windows receiver.
set(QTW_DESKTOP_SOURCES
  src/main.cpp
  src/App.cpp
  src/Json.cpp
  src/Crypto.cpp
  src/Decoder.cpp
  src/Discovery.cpp
  src/MainWindow.cpp
  src/NetServer.cpp
  src/Settings.cpp
  ../virtual-camera/common/SharedFrameBuffer.cpp
)

add_executable(qtitpcwebcam-desktop WIN32 ${QTW_DESKTOP_SOURCES})

target_include_directories(qtitpcwebcam-desktop PRIVATE
  ${CMAKE_CURRENT_SOURCE_DIR}/include
  ${CMAKE_CURRENT_SOURCE_DIR}/../virtual-camera/common
)

target_compile_definitions(qtitpcwebcam-desktop PRIVATE
  UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN
)

if(MSVC)
  target_compile_options(qtitpcwebcam-desktop PRIVATE /W4 /permissive- /EHsc /utf-8)
else()
  target_compile_options(qtitpcwebcam-desktop PRIVATE -Wall -Wextra)
endif()

target_link_libraries(qtitpcwebcam-desktop PRIVATE
  user32 gdi32 shell32 ws2_32 winmm
  mfplat mfuuid mf
  bcrypt crypt32
)
