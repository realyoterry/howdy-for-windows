<#
.SYNOPSIS  Downloads the ONNX Runtime NuGet package and extracts it to third_party\onnxruntime for CMake.
.PARAMETER DirectML  Fetch the DirectML build (+ DirectML.dll) instead of the CPU build. Experimental.
#>
[CmdletBinding()]
param(
    [string]$Version = '1.17.3',
    [string]$DirectMLVersion = '1.13.1',
    [string]$Dest = (Join-Path $PSScriptRoot '..\third_party\onnxruntime'),
    [switch]$DirectML
)
$ErrorActionPreference = 'Stop'
[Net.ServicePointManager]::SecurityProtocol = [Net.SecurityProtocolType]::Tls12

function Get-NuGet([string]$Id, [string]$Ver, [string]$Target) {
    $zip = Join-Path $env:TEMP "$Id.$Ver.zip"
    Write-Host "Downloading $Id $Ver ..."
    Invoke-WebRequest "https://www.nuget.org/api/v2/package/$Id/$Ver" -OutFile $zip -UseBasicParsing
    if (Test-Path $Target) { Remove-Item $Target -Recurse -Force }
    Expand-Archive -Path $zip -DestinationPath $Target -Force
    Remove-Item $zip
}

$id = if ($DirectML) { 'Microsoft.ML.OnnxRuntime.DirectML' } else { 'Microsoft.ML.OnnxRuntime' }
Get-NuGet $id $Version $Dest

if ($DirectML) {
    $tmp = Join-Path $env:TEMP 'howdy-directml'
    Get-NuGet 'Microsoft.AI.DirectML' $DirectMLVersion $tmp
    Copy-Item (Join-Path $tmp 'bin\x64-win\DirectML.dll') (Join-Path $Dest 'runtimes\win-x64\native') -Force
    Remove-Item $tmp -Recurse -Force
}
Write-Host "ONNX Runtime ready in $Dest"
Write-Host "Configure with:  cmake -S . -B build -A x64 -DORT_ROOT=`"$((Resolve-Path $Dest).Path)`"$(if ($DirectML) { ' -DHOWDY_DIRECTML=ON' })"
