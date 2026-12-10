#Requires -RunAsAdministrator
<#
.SYNOPSIS  Removes Howdy for Windows (provider registration, service, files and - unless -KeepData - all stored templates/passwords).
#>
[CmdletBinding()]
param(
    [string]$InstallDir = (Join-Path $env:ProgramFiles 'HowdyForWindows'),
    [switch]$KeepData
)
$Clsid = '{E9F4D31C-5C94-41BF-8EDB-F64E8FC6EE15}'
$Svc = 'HowdyForWindows'
$DataDir = Join-Path $env:ProgramData 'HowdyForWindows'

# 1. Lock screen first: unregister the provider (belt and braces: regsvr32 AND direct registry removal).
$dll = Join-Path $InstallDir 'howdy_provider.dll'
if (Test-Path $dll) { Start-Process regsvr32.exe -ArgumentList '/u', '/s', "`"$dll`"" -Wait | Out-Null }
& reg.exe delete "HKLM\SOFTWARE\Microsoft\Windows\CurrentVersion\Authentication\Credential Providers\$Clsid" /f /reg:64 2>$null | Out-Null
& reg.exe delete "HKLM\SOFTWARE\Classes\CLSID\$Clsid" /f /reg:64 2>$null | Out-Null
& reg.exe delete "HKLM\SOFTWARE\HowdyForWindows" /f /reg:64 2>$null | Out-Null
Write-Host 'Credential Provider unregistered.'

# 2. Service
if (Get-Service $Svc -ErrorAction SilentlyContinue) {
    Stop-Service $Svc -Force -ErrorAction SilentlyContinue
    & sc.exe delete $Svc | Out-Null
    Write-Host 'Service removed.'
}

# 3. Shortcuts / helpers
Remove-Item (Join-Path $env:ProgramData 'Microsoft\Windows\Start Menu\Programs\Howdy for Windows.lnk') -Force -ErrorAction SilentlyContinue
Remove-Item (Join-Path $env:SystemDrive 'howdy-emergency-disable.bat') -Force -ErrorAction SilentlyContinue

# 4. Files. LogonUI.exe may still have the DLL loaded until the next lock/sign-out: fall back to delete-at-next-boot.
try { if (Test-Path $InstallDir) { Remove-Item $InstallDir -Recurse -Force -ErrorAction Stop } }
catch {
    Write-Warning 'Some files are in use; they will be removed at the next restart.'
    New-ItemProperty -Path 'HKLM:\SOFTWARE\Microsoft\Windows\CurrentVersion\RunOnce' -Name 'HowdyCleanup' -PropertyType String `
        -Value "cmd.exe /c rmdir /s /q `"$InstallDir`"" -Force | Out-Null
}

# 5. Data (face templates + DPAPI-protected passwords)
if (-not $KeepData -and (Test-Path $DataDir)) {
    Remove-Item $DataDir -Recurse -Force -ErrorAction SilentlyContinue
    Write-Host 'Stored templates, passwords and logs deleted.'
}
Write-Host 'Howdy for Windows has been uninstalled.' -ForegroundColor Green
