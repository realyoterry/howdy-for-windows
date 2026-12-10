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
$Clsid = '{E9F4D31C-5C94-41BF-8EDB-F64E8FC6EE15}'
$Svc = 'HowdyForWindows'
$DataDir = Join-Path $env:ProgramData 'HowdyForWindows'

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
if (Get-Service $Svc -ErrorAction SilentlyContinue) {
    Write-Host 'Stopping existing service...'
    Stop-Service $Svc -Force -ErrorAction SilentlyContinue
}

# --- files ---
New-Item -ItemType Directory -Force -Path $InstallDir | Out-Null
foreach ($f in Get-ChildItem $BinDir -File | Where-Object { $_.Extension -in '.exe', '.dll' }) {
    $dst = Join-Path $InstallDir $f.Name
    try { Copy-Item $f.FullName $dst -Force }
    catch {   # an old provider DLL may still be loaded by LogonUI: rename it out of the way
        if (Test-Path $dst) { Move-Item $dst "$dst.old.$([DateTime]::Now.Ticks)" -Force; Copy-Item $f.FullName $dst -Force } else { throw }
    }
}
Copy-Item (Join-Path $PSScriptRoot 'emergency-disable.bat') $InstallDir -Force
Copy-Item (Join-Path $PSScriptRoot 'emergency-disable.bat') (Join-Path $env:SystemDrive 'howdy-emergency-disable.bat') -Force
$manifest = @("$PSScriptRoot\..\models\models.json", "$PSScriptRoot\models.json") | Where-Object { Test-Path $_ } | Select-Object -First 1
New-Item -ItemType Directory -Force -Path (Join-Path $InstallDir 'models') | Out-Null
if ($manifest) { Copy-Item $manifest (Join-Path $InstallDir 'models\models.json') -Force }

# Program Files copy: SYSTEM/Admins full control, Users read+execute (SIDs keep this locale independent).
& icacls.exe $InstallDir /inheritance:r /grant:r '*S-1-5-18:(OI)(CI)F' '*S-1-5-32-544:(OI)(CI)F' '*S-1-5-32-545:(OI)(CI)RX' | Out-Null
# Data directory (templates, DPAPI blobs, config, logs): SYSTEM + Administrators only.
New-Item -ItemType Directory -Force -Path $DataDir | Out-Null
& icacls.exe $DataDir /inheritance:r /grant:r '*S-1-5-18:(OI)(CI)F' '*S-1-5-32-544:(OI)(CI)F' | Out-Null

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
& sc.exe failure $Svc reset= 86400 actions= restart/5000/restart/5000// | Out-Null
Start-Service $Svc
$ok = $false
for ($i = 0; $i -lt 30 -and -not $ok; $i++) { $ok = Test-Path '\\.\pipe\HowdyForWindows.Admin'; if (-not $ok) { Start-Sleep -Milliseconds 500 } }
if (-not $ok) { throw "Service did not come up. See $DataDir\logs\service.log. The lock screen was NOT modified." }
Write-Host 'Service is running.'

# --- Start Menu shortcut ---
$lnk = Join-Path $env:ProgramData 'Microsoft\Windows\Start Menu\Programs\Howdy for Windows.lnk'
$sh = New-Object -ComObject WScript.Shell
$s = $sh.CreateShortcut($lnk); $s.TargetPath = Join-Path $InstallDir 'howdy_app.exe'; $s.Description = 'Set up face unlock'; $s.Save()

# --- Credential Provider LAST, so a half-finished install never touches the lock screen ---
if (-not $NoProvider) {
    $p = Start-Process regsvr32.exe -ArgumentList '/s', "`"$(Join-Path $InstallDir 'howdy_provider.dll')`"" -Wait -PassThru
    $key = "HKLM:\SOFTWARE\Microsoft\Windows\CurrentVersion\Authentication\Credential Providers\$Clsid"
    if ($p.ExitCode -ne 0 -or -not (Test-Path $key)) { throw 'Registering the Credential Provider failed. Nothing changed on the lock screen.' }
    Write-Host 'Credential Provider registered.'
}

Write-Host @"

Done. Next:
  1. Open "Howdy for Windows" from the Start Menu and enroll your face.
  2. Press Win+L to try it. (Keep another admin session or a VM snapshot handy while testing.)
  Recovery: $($env:SystemDrive)\howdy-emergency-disable.bat   Logs: $DataDir\logs
"@ -ForegroundColor Green
