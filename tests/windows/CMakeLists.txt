# qtitpcwebcam — Windows tests (console binaries).
# qtitpcwebcam-tests: unit tests (JSON, CRC, crypto, framing, shared buffer).
# qtitpcwebcam-test-device: integration test — enumerates DirectShow capture
# devices and expects the registered virtual camera (run after registration).
add_executable(qtitpcwebcam-tests
  test_protocol.cpp
  ../../windows/desktop/src/Json.cpp
  ../../windows/desktop/src/Crypto.cpp
  ../../windows/virtual-camera/common/SharedFrameBuffer.cpp
)

target_include_directories(qtitpcwebcam-tests PRIVATE
  ${CMAKE_CURRENT_SOURCE_DIR}/../../windows/desktop/include
  ${CMAKE_CURRENT_SOURCE_DIR}/../../windows/virtual-camera/common
)

target_compile_definitions(qtitpcwebcam-tests PRIVATE
  UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN QTW_CRYPTO_DEBUG
)

if(MSVC)
  target_compile_options(qtitpcwebcam-tests PRIVATE /W4 /EHsc /utf-8)
endif()

target_link_libraries(qtitpcwebcam-tests PRIVATE bcrypt crypt32)

add_executable(qtitpcwebcam-test-device test_device_enum.cpp)
target_compile_definitions(qtitpcwebcam-test-device PRIVATE
  UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN
)
if(MSVC)
  target_compile_options(qtitpcwebcam-test-device PRIVATE /W4 /EHsc /utf-8)
endif()
target_link_libraries(qtitpcwebcam-test-device PRIVATE ole32 strmiids)

# Runs a real DirectShow graph through the virtual camera (frames must flow).
add_executable(qtitpcwebcam-test-vcam test_vcam_graph.cpp)
target_compile_definitions(qtitpcwebcam-test-vcam PRIVATE
  UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN
)
if(MSVC)
  target_compile_options(qtitpcwebcam-test-vcam PRIVATE /W4 /EHsc /utf-8)
endif()
target_link_libraries(qtitpcwebcam-test-vcam PRIVATE ole32 strmiids)
