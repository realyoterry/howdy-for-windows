#Requires -Version 5.1
$ErrorActionPreference = 'Stop'

$ScriptDir = Split-Path -Parent $MyInvocation.MyCommand.Path
$RootDir = Split-Path -Parent $ScriptDir

New-Item -ItemType Directory -Force -Path `
    (Join-Path $RootDir 'third_party\nlohmann'), `
    (Join-Path $RootDir 'models') | Out-Null

# 1. YuNet face detector (~230 KB) & SFace recognizer (~37 MB) from OpenCV Zoo
$yunetPath = Join-Path $RootDir 'models\yunet.onnx'
$sfacePath = Join-Path $RootDir 'models\sface.onnx'

if (!(Test-Path $yunetPath)) {
    Write-Host "Downloading YuNet face detector..." -ForegroundColor Cyan
    Invoke-WebRequest `
        -Uri 'https://github.com/opencv/opencv_zoo/raw/main/models/face_detection_yunet/face_detection_yunet_2023mar.onnx' `
        -OutFile $yunetPath -UseBasicParsing
}

if (!(Test-Path $sfacePath)) {
    Write-Host "Downloading SFace face recognizer..." -ForegroundColor Cyan
    Invoke-WebRequest `
        -Uri 'https://github.com/opencv/opencv_zoo/raw/main/models/face_recognition_sface/face_recognition_sface_2021dec.onnx' `
        -OutFile $sfacePath -UseBasicParsing
}

# 2. nlohmann/json single header
$jsonPath = Join-Path $RootDir 'third_party\nlohmann\json.hpp'
if (!(Test-Path $jsonPath)) {
    Write-Host "Downloading nlohmann/json v3.11.3..." -ForegroundColor Cyan
    Invoke-WebRequest `
        -Uri 'https://github.com/nlohmann/json/releases/download/v3.11.3/json.hpp' `
        -OutFile $jsonPath -UseBasicParsing
}

# 3. Microsoft ONNX Runtime C++ SDK (win-x64)
$ortVer = '1.20.1'
$ortDir = Join-Path $RootDir 'third_party\onnxruntime'
if (!(Test-Path (Join-Path $ortDir 'include\onnxruntime_cxx_api.h'))) {
    $ortZip = Join-Path $RootDir "third_party\onnxruntime-win-x64-$ortVer.zip"
    Write-Host "Downloading ONNX Runtime $ortVer (win-x64)..." -ForegroundColor Cyan
    Invoke-WebRequest `
        -Uri "https://github.com/microsoft/onnxruntime/releases/download/v$ortVer/onnxruntime-win-x64-$ortVer.zip" `
        -OutFile $ortZip -UseBasicParsing
    Write-Host "Extracting ONNX Runtime..." -ForegroundColor Cyan
    Expand-Archive -Path $ortZip -DestinationPath (Join-Path $RootDir 'third_party') -Force
    if (Test-Path $ortDir) { Remove-Item -Recurse -Force $ortDir }
    Rename-Item -Path (Join-Path $RootDir "third_party\onnxruntime-win-x64-$ortVer") -NewName 'onnxruntime'
    Remove-Item -Force $ortZip
}

Write-Host "All dependencies ready." -ForegroundColor Green
