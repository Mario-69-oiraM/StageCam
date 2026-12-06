# StageCam for Windows.
#
#   cmake -S . -B build -G "Visual Studio 17 2022" -A x64      (or -A ARM64)
#   cmake --build build --config Release
#
# Produces build/Release/StageCam.exe with everything it needs beside it:
# StageCamSource.dll (the virtual camera), ONNX Runtime + DirectML, and the segmentation model.

cmake_minimum_required(VERSION 3.24)
project(StageCam VERSION 0.1.0 LANGUAGES CXX)

if(NOT MSVC)
    message(FATAL_ERROR "StageCam for Windows builds with Visual Studio 2022 (MSVC) and the Windows 11 SDK.")
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
# Static CRT: the camera DLL is loaded by the Frame Server service, which can't find a CRT next to it.
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

if(CMAKE_GENERATOR_PLATFORM MATCHES "^[Aa][Rr][Mm]64$" OR CMAKE_SYSTEM_PROCESSOR MATCHES "^(ARM64|arm64|aarch64)$")
    set(STAGECAM_ARCH arm64)
else()
    set(STAGECAM_ARCH x64)
endif()

# No _WIN32_WINNT: the SDK's default (latest) exposes the Windows 11 declarations. Windows 11-only APIs
# (MFCreateVirtualCamera, borderless capture) are looked up or tried at run time, so Windows 10 still starts.
add_compile_definitions(UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX)
# C++ only: rc.exe rejects these switches.
add_compile_options("$<$<COMPILE_LANGUAGE:CXX>:/W4;/permissive-;/utf-8;/Zc:__cplusplus;/EHsc;/MP>")

# ---------------------------------------------------------------------------------------------
# Third-party downloads (pinned by hash): ONNX Runtime with DirectML, DirectML, and the model.
# ---------------------------------------------------------------------------------------------
include(FetchContent)
FetchContent_Declare(onnxruntime
    URL https://api.nuget.org/v3-flatcontainer/microsoft.ml.onnxruntime.directml/1.24.4/microsoft.ml.onnxruntime.directml.1.24.4.nupkg
    URL_HASH SHA256=57e9f11b73437bef7a309496135d4c1f96b1a8e9ddba60013fa27bfc1d788681
    DOWNLOAD_NAME onnxruntime.zip
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE)
FetchContent_Declare(directml
    URL https://api.nuget.org/v3-flatcontainer/microsoft.ai.directml/1.15.4/microsoft.ai.directml.1.15.4.nupkg
    URL_HASH SHA256=4e7cb7ddce8cf837a7a75dc029209b520ca0101470fcdf275c1f49736a3615b9
    DOWNLOAD_NAME directml.zip
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE)
FetchContent_MakeAvailable(onnxruntime directml)

set(ORT_DIR ${onnxruntime_SOURCE_DIR})
set(ORT_NATIVE ${ORT_DIR}/runtimes/win-${STAGECAM_ARCH}/native)
set(DML_BIN ${directml_SOURCE_DIR}/bin/${STAGECAM_ARCH}-win)

# MediaPipe selfie segmentation (Apache-2.0), ONNX export from huggingface.co/onnx-community.
set(MODEL_FILE ${CMAKE_BINARY_DIR}/models/selfie_segmentation.onnx)
if(NOT EXISTS ${MODEL_FILE})
    file(DOWNLOAD
        https://huggingface.co/onnx-community/mediapipe_selfie_segmentation/resolve/main/onnx/model.onnx
        ${MODEL_FILE}
        EXPECTED_HASH SHA256=3241ac4ad8aa35bdaf33946776db29f7c283a413aa0b0dacb9483594b4531aad
        SHOW_PROGRESS)
endif()

# ---------------------------------------------------------------------------------------------
# StageCamSource.dll — the virtual camera (Media Foundation media source)
# ---------------------------------------------------------------------------------------------
add_library(StageCamSource SHARED
    VirtualCamera/dllmain.cpp
    VirtualCamera/SourceActivate.cpp
    VirtualCamera/MediaSource.cpp
    VirtualCamera/MediaSource.h
    VirtualCamera/FrameSource.cpp
    VirtualCamera/FrameSource.h
    VirtualCamera/StageCamSource.def
    Shared/StageCamShared.h)
target_link_libraries(StageCamSource PRIVATE mfplat mfuuid gdi32 advapi32 runtimeobject)

# ---------------------------------------------------------------------------------------------
# StageCam.exe — capture, segmentation, compositing, preview and controls
# ---------------------------------------------------------------------------------------------
add_executable(StageCam WIN32
    App/main.cpp
    App/Settings.cpp App/Settings.h
    App/CameraCapture.cpp App/CameraCapture.h
    App/PersonSegmenter.cpp App/PersonSegmenter.h
    App/ScreenCapture.cpp App/ScreenCapture.h
    App/RegionSelector.cpp App/RegionSelector.h
    App/Compositor.cpp App/Compositor.h
    App/Pipeline.cpp App/Pipeline.h
    App/PreviewView.cpp App/PreviewView.h
    App/VirtualCameraSink.cpp App/VirtualCameraSink.h
    App/VirtualCameraInstaller.cpp App/VirtualCameraInstaller.h
    App/StageCam.rc
    App/StageCam.manifest
    Shared/StageCamShared.h)
target_include_directories(StageCam PRIVATE ${ORT_DIR}/build/native/include)
target_compile_options(StageCam PRIVATE /bigobj)
target_link_libraries(StageCam PRIVATE
    ${ORT_NATIVE}/onnxruntime.lib
    mfplat mf mfreadwrite mfuuid
    d3d11 dxgi d2d1 dwrite dxguid windowscodecs
    dwmapi comctl32 comdlg32 shell32 shlwapi ole32 user32 gdi32 advapi32
    windowsapp)
add_dependencies(StageCam StageCamSource)

# Everything StageCam.exe needs goes next to it.
add_custom_command(TARGET StageCam POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different $<TARGET_FILE:StageCamSource> $<TARGET_FILE_DIR:StageCam>
    COMMAND ${CMAKE_COMMAND} -E copy_if_different ${ORT_NATIVE}/onnxruntime.dll $<TARGET_FILE_DIR:StageCam>
    COMMAND ${CMAKE_COMMAND} -E copy_if_different ${ORT_NATIVE}/onnxruntime_providers_shared.dll $<TARGET_FILE_DIR:StageCam>
    COMMAND ${CMAKE_COMMAND} -E copy_if_different ${DML_BIN}/DirectML.dll $<TARGET_FILE_DIR:StageCam>
    COMMAND ${CMAKE_COMMAND} -E make_directory $<TARGET_FILE_DIR:StageCam>/models
    COMMAND ${CMAKE_COMMAND} -E copy_if_different ${MODEL_FILE} $<TARGET_FILE_DIR:StageCam>/models/
    VERBATIM)

set_property(DIRECTORY PROPERTY VS_STARTUP_PROJECT StageCam)
