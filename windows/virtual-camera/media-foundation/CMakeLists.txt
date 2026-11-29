# qtitpcwebcam — Media Foundation virtual camera provider (Windows 11 22H2+).
# Builds as a console process that registers the virtual camera and stays alive
# while the desktop app runs. On Windows 10 it exits with a clear message.
set(QTW_MFCAM_SOURCES
  MfCamMain.cpp
  VcMediaSource.cpp
  ../common/SharedFrameBuffer.cpp
)

add_executable(qtitpcwebcam-mfcam ${QTW_MFCAM_SOURCES})

target_include_directories(qtitpcwebcam-mfcam PRIVATE
  ${CMAKE_CURRENT_SOURCE_DIR}/../common
)

target_compile_definitions(qtitpcwebcam-mfcam PRIVATE
  UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN
)

if(MSVC)
  target_compile_options(qtitpcwebcam-mfcam PRIVATE /W4 /permissive- /EHsc /utf-8)
endif()

target_link_libraries(qtitpcwebcam-mfcam PRIVATE
  mfplat mfuuid mf mfsensorgroup
  ole32
)
