<#
.SYNOPSIS  Downloads the ONNX Runtime NuGet package and extracts it to third_party\onnxruntime for CMake.
.PARAMETER DirectML  Fetch the DirectML build (+ DirectML.dll) instead of the CPU build. Experimental.
#>
[CmdletBinding()]
param(
    [string]$Version = '1.17.3',
    [string]$DirectMLVersion = '1.13.1',
    [string]$Dest = (Join-Path $PSScriptRoot '..\third_party\onnxruntime'),
    [string]$Sha256 = 'E7FECF6FE6AE54D5E43664C4E2354138B5B86D4F0CCF946FBAB1EF48650524E3',
    [string]$DirectMLRuntimeSha256 = 'E9FE071C1E80B8DA7A911F205774FCC8CF3495BFED86C24D88C21FEA766CF047',
    [string]$DirectMLSha256 = 'A38CEF0D59F314FBCC0CD6551C5A762DB7CFDAF8A977F85DF32A0B1E279D3BA7',
    [switch]$DirectML
)
$ErrorActionPreference = 'Stop'
[Net.ServicePointManager]::SecurityProtocol = [Net.SecurityProtocolType]::Tls12

function Get-NuGet([string]$Id, [string]$Ver, [string]$Target, [string]$ExpectedSha256) {
    $Target = [IO.Path]::GetFullPath($Target)
    $leaf = Split-Path -Leaf $Target
    if ($leaf -ne 'onnxruntime' -and $leaf -notmatch '^howdy-directml-[0-9a-f]{32}$') {
        throw "Refusing unexpected package destination '$Target'. Use a dedicated onnxruntime directory."
    }
    $root = [IO.Path]::GetPathRoot($Target).TrimEnd('\')
    if ([string]::Equals($Target.TrimEnd('\'), $root, [StringComparison]::OrdinalIgnoreCase)) {
        throw "Refusing to use a drive root as a package destination: $Target"
    }
    $windowsRoot = [IO.Path]::GetFullPath($env:windir).TrimEnd('\')
    if ($Target.StartsWith($windowsRoot + '\', [StringComparison]::OrdinalIgnoreCase)) {
        throw "Refusing a package destination under Windows: $Target"
    }
    $protectedRoots = @($env:ProgramFiles, [Environment]::GetEnvironmentVariable('ProgramFiles(x86)'), $env:ProgramData, $env:USERPROFILE) |
        Where-Object { $_ }
    foreach ($protected in $protectedRoots) {
        if ([string]::Equals($Target.TrimEnd('\'), [IO.Path]::GetFullPath($protected).TrimEnd('\'),
                [StringComparison]::OrdinalIgnoreCase)) {
            throw "Refusing a protected package destination: $Target"
        }
    }
    $ancestor = $Target
    while ($ancestor -and $ancestor -ne $root) {
        if (Test-Path -LiteralPath $ancestor) {
            $item = Get-Item -LiteralPath $ancestor -Force
            if ($item.Attributes -band [IO.FileAttributes]::ReparsePoint) {
                throw "Refusing a path containing a reparse point: $ancestor"
            }
        }
        $ancestor = Split-Path -Parent $ancestor
    }

    $token = [Guid]::NewGuid().ToString('N')
    $parent = Split-Path -Parent $Target
    if (-not (Test-Path -LiteralPath $parent)) { New-Item -ItemType Directory -Force -Path $parent | Out-Null }
    $stage = Join-Path $parent ".$leaf.$token.stage"
    $backup = "$Target.previous.$token"
    $zip = Join-Path $env:TEMP "$Id.$Ver.$token.zip"
    $oldMoved = $false
    Write-Host "Downloading $Id $Ver ..."
    try {
        Invoke-WebRequest "https://www.nuget.org/api/v2/package/$Id/$Ver" -OutFile $zip -UseBasicParsing
        if (-not $ExpectedSha256) { throw "Missing required SHA-256 pin for $Id $Ver." }
        $zipHash = (Get-FileHash -LiteralPath $zip -Algorithm SHA256).Hash.ToUpperInvariant()
        if ($zipHash -ne $ExpectedSha256.ToUpperInvariant()) {
            throw "SHA-256 mismatch for $Id $Ver package: got $zipHash"
        }
        New-Item -ItemType Directory -Force -Path $stage | Out-Null
        Expand-Archive -Path $zip -DestinationPath $stage -Force
        if (Test-Path -LiteralPath $Target) {
            if (-not (Get-Item -LiteralPath $Target -Force).PSIsContainer) {
                throw "Package destination exists but is not a directory: $Target"
            }
            Move-Item -LiteralPath $Target -Destination $backup
            $oldMoved = $true
        }
        try {
            Move-Item -LiteralPath $stage -Destination $Target
            $stage = $null
        }
        catch {
            if ($oldMoved -and -not (Test-Path -LiteralPath $Target)) {
                Move-Item -LiteralPath $backup -Destination $Target
                $oldMoved = $false
            }
            throw
        }
        if ($oldMoved) { Write-Warning "Previous package contents were preserved at '$backup'." }
    }
    finally {
        if (Test-Path -LiteralPath $zip) { Remove-Item -LiteralPath $zip -Force }
        if ($stage -and (Test-Path -LiteralPath $stage)) { Remove-Item -LiteralPath $stage -Recurse -Force }
    }
}

$id = if ($DirectML) { 'Microsoft.ML.OnnxRuntime.DirectML' } else { 'Microsoft.ML.OnnxRuntime' }
$packageSha = if ($DirectML) { $DirectMLRuntimeSha256 } else { $Sha256 }
Get-NuGet $id $Version $Dest $packageSha

if ($DirectML) {
    $tmp = Join-Path $env:TEMP ("howdy-directml-" + [Guid]::NewGuid().ToString('N'))
    try {
        Get-NuGet 'Microsoft.AI.DirectML' $DirectMLVersion $tmp $DirectMLSha256
        $directMlDll = Join-Path $tmp 'bin\x64-win\DirectML.dll'
        if (-not (Test-Path -LiteralPath $directMlDll)) { throw "NuGet package did not contain DirectML.dll: $directMlDll" }
        $nativeDir = Join-Path $Dest 'runtimes\win-x64\native'
        if (-not (Test-Path -LiteralPath $nativeDir)) { throw "ONNX Runtime native directory does not exist: $nativeDir" }
        Copy-Item -LiteralPath $directMlDll -Destination $nativeDir -Force
    }
    finally {
        if (Test-Path -LiteralPath $tmp) { Remove-Item -LiteralPath $tmp -Recurse -Force }
    }
}
Write-Host "ONNX Runtime ready in $Dest"
Write-Host "Configure with:  cmake -S . -B build -A x64 -DORT_ROOT=`"$((Resolve-Path $Dest).Path)`"$(if ($DirectML) { ' -DHOWDY_DIRECTML=ON' })"
