#Requires -Version 5.1
param(
    [ValidateSet('Release', 'Debug')]
    [string]$Configuration = 'Release',
    [string]$Generator = ''
)
$ErrorActionPreference = 'Stop'

$ScriptDir = Split-Path -Parent $MyInvocation.MyCommand.Path
$RootDir = Split-Path -Parent $ScriptDir
$BuildDir = Join-Path $RootDir 'build'

# Download dependencies automatically if missing
if (!(Test-Path (Join-Path $RootDir 'third_party\onnxruntime\include\onnxruntime_cxx_api.h')) -or
    !(Test-Path (Join-Path $RootDir 'models\yunet.onnx')) -or
    !(Test-Path (Join-Path $RootDir 'third_party\nlohmann\json.hpp'))) {
    Write-Host "Missing dependencies detected - running DownloadDeps.ps1..." -ForegroundColor Yellow
    & (Join-Path $ScriptDir 'DownloadDeps.ps1')
}

# Auto-detect installed Visual Studio CMake generator if not specified
if ([string]::IsNullOrWhiteSpace($Generator)) {
    $vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
    if (Test-Path $vswhere) {
        $ver = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationVersion
        if ($ver -match '^18\.') { $Generator = 'Visual Studio 18 2026' }
        elseif ($ver -match '^17\.') { $Generator = 'Visual Studio 17 2022' }
        elseif ($ver -match '^16\.') { $Generator = 'Visual Studio 16 2019' }
    }
}

$cmakeArgs = @('-S', $RootDir, '-B', $BuildDir, '-A', 'x64')
if (![string]::IsNullOrWhiteSpace($Generator)) {
    Write-Host "Using CMake generator: $Generator" -ForegroundColor Cyan
    $cmakeArgs += @('-G', $Generator)
} else {
    Write-Host "Using default CMake generator" -ForegroundColor Cyan
}

cmake @cmakeArgs
if ($LASTEXITCODE -ne 0) { throw "CMake configure failed." }

cmake --build $BuildDir --config $Configuration --parallel
if ($LASTEXITCODE -ne 0) { throw "CMake build failed." }

Write-Host ""
Write-Host "Build complete! Outputs in $BuildDir\$Configuration" -ForegroundColor Green
