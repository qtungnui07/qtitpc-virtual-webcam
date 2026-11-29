# qtitpcwebcam — DirectShow virtual camera source filter (self-registered DLL).
set(QTW_DSHOW_SOURCES
  VcFilter.cpp
  Registration.cpp
  ../common/SharedFrameBuffer.cpp
)

# The .def file exports the standard self-registration entry points; CMake
# passes it to the MSVC linker as /DEF when listed in the sources.
set(QTW_DSHOW_LINK_DEF ${CMAKE_CURRENT_SOURCE_DIR}/qtitpcwebcam_vc.def)

add_library(qtitpcwebcam-vc-dshow SHARED ${QTW_DSHOW_SOURCES} ${QTW_DSHOW_LINK_DEF})

target_include_directories(qtitpcwebcam-vc-dshow PRIVATE
  ${CMAKE_CURRENT_SOURCE_DIR}/../common
  ${CMAKE_CURRENT_SOURCE_DIR}
)

target_compile_definitions(qtitpcwebcam-vc-dshow PRIVATE
  UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN
)

if(MSVC)
  target_compile_options(qtitpcwebcam-vc-dshow PRIVATE /W4 /permissive- /EHsc /utf-8)
endif()

target_link_libraries(qtitpcwebcam-vc-dshow PRIVATE
  user32 gdi32 ole32 oleaut32 uuid strmiids winmm
)
