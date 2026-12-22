#Requires -RunAsAdministrator
$ErrorActionPreference = 'Stop'

# Verify 64-bit Windows 10 or Windows 11
if (-not [Environment]::Is64BitOperatingSystem) {
    throw "WinHowdy requires 64-bit Windows 10 or Windows 11."
}
$osVer = [Environment]::OSVersion.Version
if ($osVer.Major -lt 10) {
    throw "WinHowdy requires Windows 10 or Windows 11 (detected $($osVer.ToString()))."
}

$Clsid = '{A7C8E4B2-5F19-4D3A-9C61-2B8E4F7D0A15}'
$ScriptDir = Split-Path -Parent $MyInvocation.MyCommand.Path
$RootDir = Split-Path -Parent $ScriptDir

# Support both:
#   1) Running from a source checkout (build\Release + models\)
#   2) Running from an extracted GitHub Release zip (binaries right in root or next to script)
$CandidateDirs = @(
    (Join-Path $RootDir 'build\Release'),
    $RootDir,
    $ScriptDir
)

$SourceDir = $null
foreach ($d in $CandidateDirs) {
    if (Test-Path (Join-Path $d 'WinHowdyCP.dll')) {
        $SourceDir = $d
        break
    }
}
if (-not $SourceDir) {
    throw "WinHowdyCP.dll not found. Download a release package or run scripts\Build.ps1 first."
}

$ModelDir = $null
foreach ($md in @((Join-Path $SourceDir 'models'), (Join-Path $RootDir 'models'))) {
    if ((Test-Path (Join-Path $md 'yunet.onnx')) -and (Test-Path (Join-Path $md 'sface.onnx'))) {
        $ModelDir = $md
        break
    }
}
if (-not $ModelDir) {
    throw "ONNX models (yunet.onnx, sface.onnx) not found. Download a release package or run scripts\DownloadDeps.ps1."
}

$InstallDir = Join-Path $env:ProgramFiles 'WinHowdy'
$DataDir = Join-Path $env:ProgramData 'WinHowdy'

Write-Host "Installing WinHowdy from $SourceDir to $InstallDir..." -ForegroundColor Cyan
New-Item -ItemType Directory -Force -Path $InstallDir, "$InstallDir\models", "$InstallDir\scripts", $DataDir | Out-Null

# Copy binaries, runtime DLL, models, and scripts
Copy-Item -Force (Join-Path $SourceDir 'WinHowdyCP.dll') $InstallDir
Copy-Item -Force (Join-Path $SourceDir 'WinHowdyUI.exe') $InstallDir
Copy-Item -Force (Join-Path $SourceDir 'WinHowdyCLI.exe') $InstallDir
Copy-Item -Force (Join-Path $SourceDir 'onnxruntime.dll') $InstallDir
Copy-Item -Force (Join-Path $ModelDir 'yunet.onnx') "$InstallDir\models\"
Copy-Item -Force (Join-Path $ModelDir 'sface.onnx') "$InstallDir\models\"
Copy-Item -Force (Join-Path $ScriptDir 'Install.ps1') "$InstallDir\scripts\"
Copy-Item -Force (Join-Path $ScriptDir 'Uninstall.ps1') "$InstallDir\scripts\"

$DllPath = Join-Path $InstallDir 'WinHowdyCP.dll'

# Register Credential Provider
$CpKey = "HKLM:\SOFTWARE\Microsoft\Windows\CurrentVersion\Authentication\Credential Providers\$Clsid"
New-Item -Path $CpKey -Force | Out-Null
Set-ItemProperty -Path $CpKey -Name '(Default)' -Value 'WinHowdy Face Unlock Provider'

# Register COM CLSID
$ClsidKey = "HKLM:\SOFTWARE\Classes\CLSID\$Clsid"
$InprocKey = "$ClsidKey\InprocServer32"
New-Item -Path $InprocKey -Force | Out-Null
Set-ItemProperty -Path $ClsidKey -Name '(Default)' -Value 'WinHowdy Face Unlock Provider'
Set-ItemProperty -Path $InprocKey -Name '(Default)' -Value $DllPath
Set-ItemProperty -Path $InprocKey -Name 'ThreadingModel' -Value 'Apartment'

# Configure ProgramData ACLs (Users can save config/profiles; vault.dat is further restricted by DPAPI + ACL)
icacls $DataDir /grant "SYSTEM:(OI)(CI)F" /grant "Administrators:(OI)(CI)F" /grant "Users:(OI)(CI)M" | Out-Null

# Create Start Menu shortcut
$StartMenu = [Environment]::GetFolderPath('CommonStartMenu')
$ShortcutPath = Join-Path $StartMenu 'Programs\WinHowdy.lnk'
$Wsh = New-Object -ComObject WScript.Shell
$Sc = $Wsh.CreateShortcut($ShortcutPath)
$Sc.TargetPath = Join-Path $InstallDir 'WinHowdyUI.exe'
$Sc.WorkingDirectory = $InstallDir
$Sc.Description = 'WinHowdy RGB Face Unlock Manager'
$Sc.Save()

Write-Host ""
Write-Host "WinHowdy installed and registered successfully!" -ForegroundColor Green
Write-Host "  Compatible with Windows 10 (64-bit) & Windows 11 (64-bit)."
Write-Host "  Next steps:"
Write-Host "    1. Open WinHowdy from the Start Menu (or run '$InstallDir\WinHowdyUI.exe')"
Write-Host "    2. Enroll your face in the 'Enroll Face' tab"
Write-Host "    3. Save your Windows password in the 'Sign-In Vault' tab"
Write-Host "    4. Press Win+L to test!"
