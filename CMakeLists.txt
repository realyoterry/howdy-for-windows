cmake_minimum_required(VERSION 3.21)
project(HowdyForWindows VERSION 0.2.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

option(HOWDY_BUILD_TESTS "Build the portable unit tests" ON)
option(HOWDY_DIRECTML "Link against the DirectML build of ONNX Runtime (experimental)" OFF)
option(HOWDY_ENABLE_TEST_SOURCES
       "DEV/VM ONLY: allow a video file instead of a camera and any SYSTEM pipe client. Never ship this." OFF)
option(HOWDY_RELEASE_BUILD "Reject test-only source modes and require a normal release configuration" OFF)
set(ORT_ROOT "${CMAKE_SOURCE_DIR}/third_party/onnxruntime" CACHE PATH "Extracted Microsoft.ML.OnnxRuntime NuGet package (see scripts/fetch-ort.ps1)")

if(HOWDY_RELEASE_BUILD AND HOWDY_ENABLE_TEST_SOURCES)
  message(FATAL_ERROR "HOWDY_ENABLE_TEST_SOURCES must remain OFF for release builds.")
endif()

if(MSVC)
  add_compile_options(/W4 /permissive- /utf-8 /EHsc)
  # Static CRT everywhere: the provider DLL is loaded into LogonUI.exe and must not depend on a VC++ redistributable.
  set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
else()
  add_compile_options(-Wall -Wextra)
endif()

set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")

# ---------------------------------------------------------------------------------------------
# Portable unit tests (protocol, matching math, image ops, config, liveness heuristic)
# ---------------------------------------------------------------------------------------------
if(HOWDY_BUILD_TESTS)
  enable_testing()
  add_executable(howdy_tests tests/test_core.cpp src/common/config.cpp)
  add_test(NAME core COMMAND howdy_tests)
endif()

if(NOT WIN32)
  message(STATUS "Non-Windows host: only the portable unit tests are built.")
  return()
endif()

# ---------------------------------------------------------------------------------------------
# Windows components
# ---------------------------------------------------------------------------------------------
add_compile_definitions(UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN _WIN32_WINNT=0x0A00 WINVER=0x0A00)
if(HOWDY_ENABLE_TEST_SOURCES)
  message(WARNING "HOWDY_ENABLE_TEST_SOURCES is ON: this build is for VM testing only and weakens security.")
  add_compile_definitions(HOWDY_ENABLE_TEST_SOURCES)
endif()

find_path(ORT_INCLUDE_DIR onnxruntime_cxx_api.h PATHS "${ORT_ROOT}/build/native/include" NO_DEFAULT_PATH)
find_library(ORT_LIB onnxruntime PATHS "${ORT_ROOT}/runtimes/win-x64/native" NO_DEFAULT_PATH)
if(NOT ORT_INCLUDE_DIR OR NOT ORT_LIB)
  message(FATAL_ERROR "ONNX Runtime not found under ORT_ROOT='${ORT_ROOT}'. Run scripts/fetch-ort.ps1 first.")
endif()
file(GLOB ORT_RUNTIME_DLLS "${ORT_ROOT}/runtimes/win-x64/native/*.dll")

# Base: config, logging, pipes, DPAPI/ACL helpers, admin client. No ONNX / Media Foundation.
add_library(howdy_base STATIC
  src/common/config.cpp src/common/win_util.cpp src/common/log.cpp src/common/pipe.cpp src/common/admin_client.cpp)
target_include_directories(howdy_base PUBLIC src/common)
target_link_libraries(howdy_base PUBLIC advapi32 shell32 ole32 bcrypt crypt32 user32)

# ML: camera capture + ONNX Runtime models.
add_library(howdy_ml STATIC src/common/camera.cpp src/common/models.cpp)
target_include_directories(howdy_ml PUBLIC src/common "${ORT_INCLUDE_DIR}")
target_link_libraries(howdy_ml PUBLIC howdy_base "${ORT_LIB}" mf mfplat mfreadwrite mfuuid propsys)
if(HOWDY_DIRECTML)
  target_compile_definitions(howdy_ml PUBLIC HOWDY_DIRECTML)
endif()

# 1) Credential Provider (loaded by LogonUI.exe).
add_library(howdy_provider SHARED
  src/provider/dllmain.cpp src/provider/provider.cpp src/provider/credential.cpp src/provider/provider.def)
target_link_libraries(howdy_provider PRIVATE howdy_base shlwapi secur32 gdi32 oleaut32)

# 2) Recognition service (SYSTEM).
add_executable(howdy_service src/service/main.cpp src/service/auth.cpp src/service/admin.cpp src/service/store.cpp)
target_link_libraries(howdy_service PRIVATE howdy_ml wtsapi32)

# 3) Enrollment & settings app (GUI + CLI).
add_executable(howdy_app WIN32 src/app/main.cpp src/app/gui.cpp src/app/cli.cpp)
target_link_libraries(howdy_app PRIVATE howdy_ml comctl32 dwmapi)

foreach(t howdy_service howdy_app)
  foreach(dll ${ORT_RUNTIME_DLLS})
    add_custom_command(TARGET ${t} POST_BUILD COMMAND ${CMAKE_COMMAND} -E copy_if_different "${dll}" "$<TARGET_FILE_DIR:${t}>")
  endforeach()
endforeach()

# ---------------------------------------------------------------------------------------------
# Packaging layout:  <prefix>/{bin,scripts,models,docs}
# ---------------------------------------------------------------------------------------------
install(TARGETS howdy_provider howdy_service howdy_app RUNTIME DESTINATION bin)
install(FILES ${ORT_RUNTIME_DLLS} DESTINATION bin)
install(DIRECTORY scripts/ DESTINATION scripts)
install(FILES models/models.json DESTINATION models)
install(FILES LICENSE README.md SECURITY.md CHANGELOG.md DESTINATION .)
