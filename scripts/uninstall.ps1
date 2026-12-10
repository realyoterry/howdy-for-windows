#Requires -RunAsAdministrator
<#
.SYNOPSIS  Removes Howdy for Windows (provider registration, service, files and - unless -KeepData - all stored templates/passwords).
.NOTES
  A restore point made with install.ps1 -CreateRestorePoint is intentionally retained.
  Windows cannot safely remove one restore point without deleting other restore points too.
#>
[CmdletBinding(SupportsShouldProcess = $true, ConfirmImpact = 'High')]
param(
    [string]$InstallDir = (Join-Path $env:ProgramFiles 'HowdyForWindows'),
    [switch]$KeepData,
    [switch]$AllowUnmarkedInstallDir
)
$ErrorActionPreference = 'Stop'
if (-not [Environment]::Is64BitOperatingSystem) { throw 'Howdy for Windows requires 64-bit Windows.' }
$InstallDir = [IO.Path]::GetFullPath($InstallDir)
$installPath = $InstallDir.TrimEnd('\')
$driveRoot = [IO.Path]::GetPathRoot($InstallDir).TrimEnd('\')
if ([string]::Equals($installPath, $driveRoot, [StringComparison]::OrdinalIgnoreCase)) {
    throw "Refusing to remove a drive root: $InstallDir"
}
if ($InstallDir.StartsWith('\\')) { throw 'Refusing to uninstall from a network path.' }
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
        throw "Refusing to remove a protected system or user directory: $InstallDir"
    }
}
$windowsRoot = [IO.Path]::GetFullPath($env:windir).TrimEnd('\')
if ($installPath.StartsWith($windowsRoot + '\', [StringComparison]::OrdinalIgnoreCase)) {
    throw "Refusing to remove a directory under Windows: $InstallDir"
}
$ancestor = $installPath
while ($ancestor -and $ancestor -ne $driveRoot) {
    if (Test-Path -LiteralPath $ancestor) {
        $item = Get-Item -LiteralPath $ancestor -Force
        if ($item.Attributes -band [IO.FileAttributes]::ReparsePoint) {
            throw "Refusing to remove a path containing a reparse point: $ancestor"
        }
    }
    $ancestor = Split-Path -Parent $ancestor
}
$defaultInstallDir = [IO.Path]::GetFullPath((Join-Path $env:ProgramFiles 'HowdyForWindows')).TrimEnd('\')
$isDefaultInstall = [string]::Equals($installPath, $defaultInstallDir, [StringComparison]::OrdinalIgnoreCase)
$markerPath = Join-Path $InstallDir '.howdy-install.json'
$marker = $null
if (Test-Path -LiteralPath $markerPath) {
    try { $marker = Get-Content -LiteralPath $markerPath -Raw | ConvertFrom-Json }
    catch { throw "The Howdy installation marker is invalid: $markerPath" }
    if ($marker.productId -ne 'HowdyForWindows' -or
        -not [string]::Equals([IO.Path]::GetFullPath([string]$marker.installDir).TrimEnd('\'),
            $installPath, [StringComparison]::OrdinalIgnoreCase)) {
        throw "The installation marker does not identify this Howdy installation: $InstallDir"
    }
}
elseif (-not $isDefaultInstall -and -not $AllowUnmarkedInstallDir) {
    throw "Custom installation path has no Howdy marker. Verify it and rerun with -AllowUnmarkedInstallDir if it is a legacy install: $InstallDir"
}
elseif ($isDefaultInstall -and (Test-Path -LiteralPath $InstallDir)) {
    $legacyFiles = @('howdy_service.exe', 'howdy_provider.dll', 'howdy_app.exe') |
        Where-Object { Test-Path -LiteralPath (Join-Path $InstallDir $_) }
    if ($legacyFiles.Count -ne 3 -and @(Get-ChildItem -LiteralPath $InstallDir -Force).Count -ne 0) {
        throw "The default directory is non-empty but is not a complete legacy Howdy installation: $InstallDir"
    }
}
$Clsid = '{E9F4D31C-5C94-41BF-8EDB-F64E8FC6EE15}'
$Svc = 'HowdyForWindows'
$DataDir = Join-Path $env:ProgramData 'HowdyForWindows'
$shortcut = Join-Path $env:ProgramData 'Microsoft\Windows\Start Menu\Programs\Howdy for Windows.lnk'
$emergencyScript = Join-Path $env:SystemDrive 'howdy-emergency-disable.bat'
$emergencyInInstall = Join-Path $InstallDir 'emergency-disable.bat'
if (-not $PSCmdlet.ShouldProcess(
    "Howdy registration, service, '$InstallDir', and '$DataDir'",
    'Uninstall Howdy for Windows')) { return }
$RegSvr32 = Join-Path $env:windir 'System32\regsvr32.exe'
if ([Environment]::Is64BitOperatingSystem -and -not [Environment]::Is64BitProcess) {
    $RegSvr32 = Join-Path $env:windir 'Sysnative\regsvr32.exe'
}

# Cancel any deferred cleanup from an earlier uninstall attempt before operating on this path.
$registry = [Microsoft.Win32.RegistryKey]::OpenBaseKey(
    [Microsoft.Win32.RegistryHive]::LocalMachine, [Microsoft.Win32.RegistryView]::Registry64)
try {
    $runOnce = $registry.OpenSubKey('SOFTWARE\Microsoft\Windows\CurrentVersion\RunOnce', $true)
    if ($runOnce) {
        $runOnce.DeleteValue('HowdyCleanup', $false)
        $runOnce.DeleteValue('HowdyForWindowsCleanup', $false)
        $runOnce.Dispose()
    }
}
finally { $registry.Dispose() }

# 1. Lock screen first: unregister the provider and remove only this product's registry trees.
$dll = Join-Path $InstallDir 'howdy_provider.dll'
if (Test-Path $dll) {
    $p = Start-Process -FilePath $RegSvr32 -ArgumentList '/u', '/s', "`"$dll`"" -Wait -PassThru
    if ($p.ExitCode -ne 0) { Write-Warning "COM unregistration failed (regsvr32 exit code $($p.ExitCode)); removing registry keys directly." }
}
$registry = [Microsoft.Win32.RegistryKey]::OpenBaseKey(
    [Microsoft.Win32.RegistryHive]::LocalMachine, [Microsoft.Win32.RegistryView]::Registry64)
try {
    foreach ($key in @(
        "SOFTWARE\Microsoft\Windows\CurrentVersion\Authentication\Credential Providers\$Clsid",
        "SOFTWARE\Classes\CLSID\$Clsid",
        'SOFTWARE\HowdyForWindows'
    )) {
        $registry.DeleteSubKeyTree($key, $false)
    }
}
finally { $registry.Dispose() }
Write-Host 'Credential Provider unregistered.'

# 2. Service
if ($service = Get-Service $Svc -ErrorAction SilentlyContinue) {
    if ($service.Status -ne [System.ServiceProcess.ServiceControllerStatus]::Stopped) {
        Stop-Service $Svc -Force
    }
    & sc.exe delete $Svc | Out-Null
    if ($LASTEXITCODE -ne 0) { throw "Could not delete the '$Svc' service (sc.exe exit code $LASTEXITCODE)." }
    for ($i = 0; $i -lt 20 -and (Get-Service $Svc -ErrorAction SilentlyContinue); $i++) {
        Start-Sleep -Milliseconds 250
    }
    if (Get-Service $Svc -ErrorAction SilentlyContinue) {
        throw "The '$Svc' service is still pending deletion. Restart Windows, then run uninstall.ps1 again."
    }
    Write-Host 'Service removed.'
}
$registry = [Microsoft.Win32.RegistryKey]::OpenBaseKey(
    [Microsoft.Win32.RegistryHive]::LocalMachine, [Microsoft.Win32.RegistryView]::Registry64)
try {
    $systemKey = $registry.OpenSubKey('SYSTEM')
    try {
        foreach ($controlSet in $systemKey.GetSubKeyNames() | Where-Object { $_ -match '^ControlSet\d{3}$' }) {
            $registry.DeleteSubKeyTree("SYSTEM\$controlSet\Services\$Svc", $false)
        }
    }
    finally { $systemKey.Dispose() }
}
finally { $registry.Dispose() }

# 3. Shortcuts / helpers. Only remove files that identify this installation.
if (Test-Path -LiteralPath $shortcut) {
    $shell = New-Object -ComObject WScript.Shell
    try {
        $shortcutTarget = $shell.CreateShortcut($shortcut).TargetPath
        $expectedTarget = Join-Path $InstallDir 'howdy_app.exe'
        if ($shortcutTarget -and [string]::Equals([IO.Path]::GetFullPath($shortcutTarget),
                [IO.Path]::GetFullPath($expectedTarget), [StringComparison]::OrdinalIgnoreCase)) {
            Remove-Item -LiteralPath $shortcut -Force
        }
        else { Write-Warning "Leaving an unrelated or unrecognized shortcut in place: $shortcut" }
    }
    finally { [void][Runtime.InteropServices.Marshal]::ReleaseComObject($shell) }
}
if (Test-Path -LiteralPath $emergencyScript) {
    $expectedEmergencyHash = if ($marker -and $marker.emergencyDisableSha256) {
        [string]$marker.emergencyDisableSha256
    }
    elseif (Test-Path -LiteralPath $emergencyInInstall) {
        (Get-FileHash -LiteralPath $emergencyInInstall -Algorithm SHA256).Hash.ToLowerInvariant()
    }
    else { '' }
    $actualEmergencyHash = (Get-FileHash -LiteralPath $emergencyScript -Algorithm SHA256).Hash.ToLowerInvariant()
    if ($expectedEmergencyHash -and $actualEmergencyHash -eq $expectedEmergencyHash.ToLowerInvariant()) {
        Remove-Item -LiteralPath $emergencyScript -Force
    }
    else { Write-Warning "Leaving an unrecognized recovery file in place: $emergencyScript" }
}

# 4. Files, model downloads, and any renamed provider DLL backups.
try {
    if (Test-Path -LiteralPath $InstallDir) { Remove-Item -LiteralPath $InstallDir -Recurse -Force -ErrorAction Stop }
}
catch {
    Write-Warning "Could not remove '$InstallDir' now; scheduling cleanup at the next sign-in. Details: $_"
    $registry = [Microsoft.Win32.RegistryKey]::OpenBaseKey(
        [Microsoft.Win32.RegistryHive]::LocalMachine, [Microsoft.Win32.RegistryView]::Registry64)
    try {
        $runOnce = $registry.CreateSubKey('SOFTWARE\Microsoft\Windows\CurrentVersion\RunOnce')
        try {
            $runOnce.SetValue('HowdyForWindowsCleanup', "cmd.exe /c rmdir /s /q `"$InstallDir`"",
                [Microsoft.Win32.RegistryValueKind]::String)
        }
        finally { $runOnce.Dispose() }
    }
    finally { $registry.Dispose() }
}

# 5. Data (face templates + DPAPI-protected passwords)
if (-not $KeepData -and (Test-Path -LiteralPath $DataDir)) {
    Remove-Item -LiteralPath $DataDir -Recurse -Force
    Write-Host 'Stored templates, passwords and logs deleted.'
}
elseif ($KeepData) { Write-Host "Keeping user data at '$DataDir' (-KeepData was specified)." }
Write-Host 'Howdy for Windows has been uninstalled.' -ForegroundColor Green
