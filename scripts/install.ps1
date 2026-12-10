#Requires -RunAsAdministrator
<#
.SYNOPSIS  Installs Howdy for Windows: files, models, SYSTEM service and (last) the lock-screen Credential Provider.
.NOTES
  TEST IN A VIRTUAL MACHINE FIRST. A broken Credential Provider can make sign-in awkward.
  Recovery: scripts\emergency-disable.bat (a copy is placed at %SystemDrive%\howdy-emergency-disable.bat).
#>
[CmdletBinding()]
param(
    [string]$BinDir,
    [string]$InstallDir = (Join-Path $env:ProgramFiles 'HowdyForWindows'),
    [switch]$SkipModels,
    [switch]$NoProvider,
    [switch]$CreateRestorePoint,
    [switch]$Force
)
$ErrorActionPreference = 'Stop'
if (-not [Environment]::Is64BitOperatingSystem) { throw 'Howdy for Windows requires 64-bit Windows.' }
$InstallDir = [IO.Path]::GetFullPath($InstallDir)
$installPath = $InstallDir.TrimEnd('\')
$driveRoot = [IO.Path]::GetPathRoot($InstallDir).TrimEnd('\')
if ([string]::Equals($installPath, $driveRoot, [StringComparison]::OrdinalIgnoreCase)) {
    throw "Refusing to install into a drive root: $InstallDir"
}
if ($InstallDir.StartsWith('\\')) { throw 'The installation directory must be on a local drive.' }
$protectedRoots = @(
    $env:windir,
    $env:ProgramFiles,
    [Environment]::GetEnvironmentVariable('ProgramFiles(x86)'),
    $env:ProgramData,
    $env:USERPROFILE,
    (Join-Path $env:SystemDrive 'Users')
) | Where-Object { $_ }
foreach ($root in $protectedRoots) {
    $fullRoot = [IO.Path]::GetFullPath($root).TrimEnd('\')
    if ([string]::Equals($installPath, $fullRoot, [StringComparison]::OrdinalIgnoreCase)) {
        throw "Refusing to use a protected system or user directory: $InstallDir"
    }
}
$windowsRoot = [IO.Path]::GetFullPath($env:windir).TrimEnd('\')
if ($installPath.StartsWith($windowsRoot + '\', [StringComparison]::OrdinalIgnoreCase)) {
    throw "Refusing to install under the Windows directory: $InstallDir"
}
$secureInstallRoots = @(
    $env:ProgramFiles,
    [Environment]::GetEnvironmentVariable('ProgramFiles(x86)'),
    $env:ProgramData
) | Where-Object { $_ } | Select-Object -Unique
$underSecureInstallRoot = $false
foreach ($root in $secureInstallRoots) {
    $root = [IO.Path]::GetFullPath($root).TrimEnd('\')
    if ([string]::Equals($installPath, $root, [StringComparison]::OrdinalIgnoreCase) -or
        $installPath.StartsWith($root + '\', [StringComparison]::OrdinalIgnoreCase)) {
        $underSecureInstallRoot = $true
        break
    }
}
if (-not $underSecureInstallRoot) {
    throw "Refusing to install outside protected Program Files or ProgramData locations: $InstallDir"
}
$ancestor = $installPath
while ($ancestor -and $ancestor -ne $driveRoot) {
    if (Test-Path -LiteralPath $ancestor) {
        $item = Get-Item -LiteralPath $ancestor -Force
        if ($item.Attributes -band [IO.FileAttributes]::ReparsePoint) {
            throw "Refusing to use a path containing a reparse point: $ancestor"
        }
    }
    $ancestor = Split-Path -Parent $ancestor
}
$RegSvr32 = Join-Path $env:windir 'System32\regsvr32.exe'
if (-not [Environment]::Is64BitProcess) { $RegSvr32 = Join-Path $env:windir 'Sysnative\regsvr32.exe' }
$Clsid = '{E9F4D31C-5C94-41BF-8EDB-F64E8FC6EE15}'
$Svc = 'HowdyForWindows'
$DataDir = Join-Path $env:ProgramData 'HowdyForWindows'
$markerPath = Join-Path $InstallDir '.howdy-install.json'
$emergencySource = Join-Path $PSScriptRoot 'emergency-disable.bat'
$emergencyRoot = Join-Path $env:SystemDrive 'howdy-emergency-disable.bat'
$emergencyHash = (Get-FileHash -LiteralPath $emergencySource -Algorithm SHA256).Hash.ToLowerInvariant()
$existingMarker = $null

if (Test-Path -LiteralPath $InstallDir) {
    if (-not (Get-Item -LiteralPath $InstallDir -Force).PSIsContainer) {
        throw "Installation path is not a directory: $InstallDir"
    }
    if (Test-Path -LiteralPath $markerPath) {
        try { $existingMarker = Get-Content -LiteralPath $markerPath -Raw | ConvertFrom-Json }
        catch { throw "The Howdy installation marker is invalid: $markerPath" }
        if ($existingMarker.productId -ne 'HowdyForWindows' -or
            -not [string]::Equals([IO.Path]::GetFullPath([string]$existingMarker.installDir).TrimEnd('\'),
                $installPath, [StringComparison]::OrdinalIgnoreCase)) {
            throw "The existing installation marker does not belong to this path: $InstallDir"
        }
    }
    else {
        $legacyFiles = @('howdy_service.exe', 'howdy_provider.dll', 'howdy_app.exe') |
            Where-Object { Test-Path -LiteralPath (Join-Path $InstallDir $_) }
        $isDefaultInstall = [string]::Equals(
            $installPath,
            [IO.Path]::GetFullPath((Join-Path $env:ProgramFiles 'HowdyForWindows')).TrimEnd('\'),
            [StringComparison]::OrdinalIgnoreCase)
        if (-not $isDefaultInstall -and $legacyFiles.Count -ne 3) {
            throw "Refusing to install into a non-empty, unmarked directory: $InstallDir"
        }
        if ($isDefaultInstall -and $legacyFiles.Count -eq 0 -and
            @(Get-ChildItem -LiteralPath $InstallDir -Force).Count -ne 0) {
            throw "Refusing to install into a non-empty, unmarked default directory: $InstallDir"
        }
        if ($isDefaultInstall -and $legacyFiles.Count -ne 0 -and $legacyFiles.Count -ne 3) {
            throw "The existing default installation directory is incomplete and has no valid marker: $InstallDir"
        }
    }
}

if (Test-Path -LiteralPath $emergencyRoot) {
    $existingEmergencyHash = (Get-FileHash -LiteralPath $emergencyRoot -Algorithm SHA256).Hash.ToLowerInvariant()
    $ownedEmergencyHashes = @($emergencyHash)
    if ($existingMarker -and $existingMarker.emergencyDisableSha256) {
        $ownedEmergencyHashes += [string]$existingMarker.emergencyDisableSha256
    }
    $legacyEmergency = Join-Path $InstallDir 'emergency-disable.bat'
    if (Test-Path -LiteralPath $legacyEmergency) {
        $ownedEmergencyHashes += (Get-FileHash -LiteralPath $legacyEmergency -Algorithm SHA256).Hash.ToLowerInvariant()
    }
    if ($existingEmergencyHash -notin $ownedEmergencyHashes) {
        throw "Refusing to overwrite '$emergencyRoot' because it does not match the current or previous Howdy recovery script."
    }
}

# --- locate the binaries (release package layout, or a local CMake build) ---
if (-not $BinDir) {
    $cands = @("$PSScriptRoot\..\bin", "$PSScriptRoot\bin", "$PSScriptRoot\..\build\bin\Release", "$PSScriptRoot\..\build\bin")
    $BinDir = $cands | Where-Object { Test-Path (Join-Path $_ 'howdy_service.exe') } | Select-Object -First 1
}
if (-not $BinDir -or -not (Test-Path (Join-Path $BinDir 'howdy_service.exe'))) { throw "Could not find the built binaries. Pass -BinDir." }
foreach ($f in 'howdy_provider.dll', 'howdy_service.exe', 'howdy_app.exe') {
    if (-not (Test-Path (Join-Path $BinDir $f))) { throw "Missing $f in $BinDir" }
}

if (-not $Force) {
    Write-Host @"

  Howdy for Windows
  This installs a lock-screen Credential Provider and a SYSTEM service.

   * Face unlock from a normal webcam is WEAKER than Windows Hello (IR). Photos/videos may fool it.
   * Your PIN / password keep working. If anything goes wrong, run emergency-disable.bat
     (from Safe Mode or the Recovery Command Prompt).
   * Have you tested this in a VM first? You should.

"@ -ForegroundColor Yellow
    if ((Read-Host "Type 'yes' to continue") -ne 'yes') { Write-Host 'Aborted.'; exit 1 }
}

if ($CreateRestorePoint) {
    try { Checkpoint-Computer -Description 'Before Howdy for Windows' -RestorePointType MODIFY_SETTINGS } catch { Write-Warning "Restore point failed: $_" }
}

# --- stop an existing install ---
if ($existingService = Get-Service $Svc -ErrorAction SilentlyContinue) {
    Write-Host 'Stopping existing service...'
    if ($existingService.Status -ne [System.ServiceProcess.ServiceControllerStatus]::Stopped) {
        Stop-Service $Svc -Force -ErrorAction Stop
        for ($i = 0; $i -lt 40; $i++) {
            $existingService = Get-Service $Svc -ErrorAction SilentlyContinue
            if (-not $existingService -or $existingService.Status -eq [System.ServiceProcess.ServiceControllerStatus]::Stopped) { break }
            Start-Sleep -Milliseconds 250
        }
    }
    $existingService = Get-Service $Svc -ErrorAction SilentlyContinue
    if ($existingService -and $existingService.Status -ne [System.ServiceProcess.ServiceControllerStatus]::Stopped) {
        throw "The '$Svc' service did not stop; installation has been aborted."
    }
}

# --- files ---
New-Item -ItemType Directory -Force -Path $InstallDir | Out-Null
New-Item -ItemType Directory -Force -Path $DataDir | Out-Null
$installAclArgs = @($InstallDir, '/inheritance:r', '/grant:r',
    '*S-1-5-18:(OI)(CI)F', '*S-1-5-32-544:(OI)(CI)F', '*S-1-5-32-545:(OI)(CI)RX', '/T', '/C')
& icacls.exe @installAclArgs | Out-Null
if ($LASTEXITCODE -ne 0) { throw "Could not apply the protected installation ACL to '$InstallDir'." }
$dataAclArgs = @($DataDir, '/inheritance:r', '/grant:r',
    '*S-1-5-18:(OI)(CI)F', '*S-1-5-32-544:(OI)(CI)F', '/T', '/C')
& icacls.exe @dataAclArgs | Out-Null
if ($LASTEXITCODE -ne 0) { throw "Could not apply the protected data ACL to '$DataDir'." }

$marker = [ordered]@{
    productId = 'HowdyForWindows'
    installDir = $InstallDir
    emergencyDisableSha256 = $emergencyHash
}
$marker | ConvertTo-Json | Set-Content -LiteralPath $markerPath -Encoding UTF8

foreach ($f in Get-ChildItem $BinDir -File | Where-Object { $_.Extension -in '.exe', '.dll' }) {
    $dst = Join-Path $InstallDir $f.Name
    try { Copy-Item $f.FullName $dst -Force }
    catch {   # an old provider DLL may still be loaded by LogonUI: rename it out of the way
        if (Test-Path $dst) { Move-Item $dst "$dst.old.$([DateTime]::Now.Ticks)" -Force; Copy-Item $f.FullName $dst -Force } else { throw }
    }
}
Copy-Item -LiteralPath $emergencySource -Destination $InstallDir -Force
if (-not (Test-Path -LiteralPath $emergencyRoot)) {
    Copy-Item -LiteralPath $emergencySource -Destination $emergencyRoot
}
$manifest = @("$PSScriptRoot\..\models\models.json", "$PSScriptRoot\models.json") | Where-Object { Test-Path $_ } | Select-Object -First 1
New-Item -ItemType Directory -Force -Path (Join-Path $InstallDir 'models') | Out-Null
if ($manifest) { Copy-Item $manifest (Join-Path $InstallDir 'models\models.json') -Force }

# --- models ---
if (-not $SkipModels) {
    & (Join-Path $PSScriptRoot 'fetch-models.ps1') -Dest (Join-Path $InstallDir 'models') -Manifest (Join-Path $InstallDir 'models\models.json') -RequirePinned
    if ($LASTEXITCODE) { throw 'Model download failed; nothing was registered on the lock screen.' }
}

# --- service ---
$exe = Join-Path $InstallDir 'howdy_service.exe'
if (-not (Get-Service $Svc -ErrorAction SilentlyContinue)) {
    New-Service -Name $Svc -BinaryPathName "`"$exe`"" -DisplayName 'Howdy for Windows' `
        -Description 'Face recognition for the Windows lock screen (idle unless the PC is locked).' -StartupType Automatic | Out-Null
}
else {
    & sc.exe config $Svc binPath= "`"$exe`"" start= auto | Out-Null
    if ($LASTEXITCODE -ne 0) { throw 'Could not update the existing service path or startup type.' }
}
& sc.exe failure $Svc reset= 86400 actions= restart/5000/restart/5000// | Out-Null
if ($LASTEXITCODE -ne 0) { throw 'Could not configure the service recovery policy.' }
Start-Service $Svc
$ok = $false
$app = Join-Path $InstallDir 'howdy_app.exe'
for ($i = 0; $i -lt 30 -and -not $ok; $i++) {
    & $app status *> $null
    $ok = $LASTEXITCODE -eq 0
    if (-not $ok) { Start-Sleep -Milliseconds 500 }
}
if (-not $ok) { throw "Service did not answer an admin-pipe health check. See $DataDir\logs\service.log. The lock screen was NOT modified." }
Write-Host 'Service is running and answered the health check.'

# --- Start Menu shortcut ---
$lnk = Join-Path $env:ProgramData 'Microsoft\Windows\Start Menu\Programs\Howdy for Windows.lnk'
$sh = New-Object -ComObject WScript.Shell
if (Test-Path -LiteralPath $lnk) {
    $existingShortcut = $sh.CreateShortcut($lnk)
    if ($existingShortcut.TargetPath -and
        -not [string]::Equals([IO.Path]::GetFullPath($existingShortcut.TargetPath),
            [IO.Path]::GetFullPath((Join-Path $InstallDir 'howdy_app.exe')), [StringComparison]::OrdinalIgnoreCase)) {
        throw "Refusing to overwrite an unrelated Start Menu shortcut: $lnk"
    }
}
$s = $sh.CreateShortcut($lnk); $s.TargetPath = Join-Path $InstallDir 'howdy_app.exe'; $s.Description = 'Set up face unlock'; $s.Save()

# --- Credential Provider LAST, so a half-finished install never touches the lock screen ---
if (-not $NoProvider) {
    $providerDll = Join-Path $InstallDir 'howdy_provider.dll'
    $p = Start-Process -FilePath $RegSvr32 -ArgumentList '/s', "`"$providerDll`"" -Wait -PassThru
    if ($p.ExitCode -ne 0) { throw "Registering the Credential Provider failed (regsvr32 exit code $($p.ExitCode))." }

    $registry = [Microsoft.Win32.RegistryKey]::OpenBaseKey(
        [Microsoft.Win32.RegistryHive]::LocalMachine, [Microsoft.Win32.RegistryView]::Registry64)
    try {
        $providerKey = $registry.OpenSubKey("SOFTWARE\Microsoft\Windows\CurrentVersion\Authentication\Credential Providers\$Clsid")
        $inprocKey = $registry.OpenSubKey("SOFTWARE\Classes\CLSID\$Clsid\InprocServer32")
        $registeredDll = if ($inprocKey) { [string]$inprocKey.GetValue('') } else { '' }
        if (-not $providerKey -or -not $inprocKey -or
            -not [string]::Equals([IO.Path]::GetFullPath($registeredDll), [IO.Path]::GetFullPath($providerDll),
                [StringComparison]::OrdinalIgnoreCase)) {
            throw "Credential Provider registration did not point to '$providerDll'."
        }
        $settingsKey = $registry.OpenSubKey('SOFTWARE\HowdyForWindows', $true)
        if ($settingsKey) {
            try { $settingsKey.DeleteValue('Disabled', $false) }
            finally { $settingsKey.Dispose() }
        }
    }
    finally {
        if ($inprocKey) { $inprocKey.Dispose() }
        if ($providerKey) { $providerKey.Dispose() }
        $registry.Dispose()
    }
    Write-Host 'Credential Provider registered.'
}

Write-Host @"

Done. Next:
  1. Open "Howdy for Windows" from the Start Menu and enroll your face.
  2. Press Win+L to try it. (Keep another admin session or a VM snapshot handy while testing.)
  Recovery: $($env:SystemDrive)\howdy-emergency-disable.bat   Logs: $DataDir\logs
"@ -ForegroundColor Green
