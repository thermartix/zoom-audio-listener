cmake_minimum_required(VERSION 3.21)

project(zoom_audio_listener VERSION 0.1.0 LANGUAGES CXX)

option(ZOOM_AUDIO_LISTENER_BUILD_BOT "Build the Zoom Meeting SDK executable" ON)
option(ZOOM_AUDIO_LISTENER_BUILD_TESTS "Build unit tests" ON)

add_library(audio_level_meter src/audio_level_meter.cpp)
target_include_directories(audio_level_meter PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")
target_compile_features(audio_level_meter PUBLIC cxx_std_20)

if(MSVC)
  target_compile_options(audio_level_meter PRIVATE /W4 /permissive-)
else()
  target_compile_options(audio_level_meter PRIVATE -Wall -Wextra -Wpedantic)
endif()

if(ZOOM_AUDIO_LISTENER_BUILD_BOT)
  if(NOT WIN32)
    message(FATAL_ERROR "The bot uses the Zoom Meeting SDK for Windows and must be built on Windows.")
  endif()

  set(ZOOM_SDK_PATH "${CMAKE_CURRENT_SOURCE_DIR}/SDK" CACHE PATH
      "Path containing the Zoom Meeting SDK x64/h, x64/lib and x64/bin folders")

  if(CMAKE_SIZEOF_VOID_P EQUAL 8)
    set(ZOOM_SDK_ARCH x64)
  else()
    set(ZOOM_SDK_ARCH x86)
  endif()

  set(ZOOM_SDK_ARCH_PATH "${ZOOM_SDK_PATH}/${ZOOM_SDK_ARCH}")
  if(NOT EXISTS "${ZOOM_SDK_ARCH_PATH}/h/zoom_sdk.h" OR
     NOT EXISTS "${ZOOM_SDK_ARCH_PATH}/lib/sdk.lib")
    message(FATAL_ERROR
      "Zoom Meeting SDK not found at ${ZOOM_SDK_ARCH_PATH}. "
      "Download the wrapperless Windows SDK and set -DZOOM_SDK_PATH=<folder>.")
  endif()

  add_executable(zoom_audio_listener src/main.cpp)
  target_compile_features(zoom_audio_listener PRIVATE cxx_std_20)
  target_compile_definitions(zoom_audio_listener PRIVATE
    UNICODE _UNICODE
    ZOOM_AUDIO_LISTENER_VERSION="${PROJECT_VERSION}")
  target_include_directories(zoom_audio_listener PRIVATE "${ZOOM_SDK_ARCH_PATH}/h")
  target_link_libraries(zoom_audio_listener PRIVATE
    audio_level_meter
    "${ZOOM_SDK_ARCH_PATH}/lib/sdk.lib")

  if(MSVC)
    target_compile_options(zoom_audio_listener PRIVATE /W4 /permissive- /EHsc)
  endif()

  add_custom_command(TARGET zoom_audio_listener POST_BUILD
    COMMAND "${CMAKE_COMMAND}" -E copy_directory
            "${ZOOM_SDK_ARCH_PATH}/bin"
            "$<TARGET_FILE_DIR:zoom_audio_listener>"
    COMMENT "Copying Zoom Meeting SDK runtime files")
endif()

if(ZOOM_AUDIO_LISTENER_BUILD_TESTS)
  enable_testing()
  add_executable(audio_level_meter_test tests/audio_level_meter_test.cpp)
  target_link_libraries(audio_level_meter_test PRIVATE audio_level_meter)
  add_test(NAME audio_level_meter_test COMMAND audio_level_meter_test)
endif()
