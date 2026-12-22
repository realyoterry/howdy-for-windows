cmake_minimum_required(VERSION 3.20)
project(WinHowdy LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

add_definitions(-DUNICODE -D_UNICODE -DWIN32_LEAN_AND_MEAN -DNOMINMAX -D_CRT_SECURE_NO_WARNINGS -D_WIN32_WINNT=0x0A00 -DWINVER=0x0A00)
if (MSVC)
    add_compile_options(/utf-8)
endif()

set(ORT_DIR "${CMAKE_CURRENT_SOURCE_DIR}/third_party/onnxruntime")
set(JSON_DIR "${CMAKE_CURRENT_SOURCE_DIR}/third_party")

# Static core library shared by Credential Provider DLL, UI, and CLI
add_library(WinHowdyCore STATIC
    src/core/paths.cpp
    src/core/logger.cpp
    src/core/config.cpp
    src/core/vault.cpp
    src/core/camera.cpp
    src/core/face_engine.cpp
)

target_include_directories(WinHowdyCore PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
    "${ORT_DIR}/include"
    "${JSON_DIR}"
)

target_link_libraries(WinHowdyCore PUBLIC
    "${ORT_DIR}/lib/onnxruntime.lib"
    mf
    mfplat
    mfreadwrite
    mfuuid
    ole32
    oleaut32
    uuid
    crypt32
    advapi32
    shlwapi
    shell32
    user32
    gdi32
)

# Windows Credential Provider V2 COM DLL
add_library(WinHowdyCP SHARED
    src/cp/dllmain.cpp
    src/cp/provider.cpp
    src/cp/credential.cpp
    src/cp/WinHowdyCP.def
)

target_link_libraries(WinHowdyCP PRIVATE
    WinHowdyCore
    credui
    secur32
    netapi32
    wtsapi32
    userenv
)

set_target_properties(WinHowdyCP PROPERTIES
    OUTPUT_NAME "WinHowdyCP"
    PREFIX ""
)

# Native Dark-Mode Win32 UI
add_executable(WinHowdyUI WIN32
    src/ui/main.cpp
    src/ui/app.manifest
)

target_link_libraries(WinHowdyUI PRIVATE
    WinHowdyCore
    comctl32
    dwmapi
    uxtheme
    gdiplus
    shlwapi
    shell32
)

# Diagnostic CLI utility
add_executable(WinHowdyCLI
    src/cli/main.cpp
)

target_link_libraries(WinHowdyCLI PRIVATE
    WinHowdyCore
)

# Copy runtime DLL and ONNX models next to build outputs for local testing
foreach(target WinHowdyUI WinHowdyCLI WinHowdyCP)
    add_custom_command(TARGET ${target} POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${ORT_DIR}/lib/onnxruntime.dll"
            "$<TARGET_FILE_DIR:${target}>/onnxruntime.dll"
    )
endforeach()

add_custom_command(TARGET WinHowdyUI POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:WinHowdyUI>/models"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${CMAKE_CURRENT_SOURCE_DIR}/models/yunet.onnx"
        "$<TARGET_FILE_DIR:WinHowdyUI>/models/yunet.onnx"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${CMAKE_CURRENT_SOURCE_DIR}/models/sface.onnx"
        "$<TARGET_FILE_DIR:WinHowdyUI>/models/sface.onnx"
)
