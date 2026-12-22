#Requires -RunAsAdministrator
param(
    [switch]$RemoveUserData
)
$ErrorActionPreference = 'Stop'

$Clsid = '{A7C8E4B2-5F19-4D3A-9C61-2B8E4F7D0A15}'
$InstallDir = 'C:\Program Files\WinHowdy'
$DataDir = 'C:\ProgramData\WinHowdy'

Write-Host "Unregistering WinHowdy Credential Provider..." -ForegroundColor Cyan
$CpKey = "HKLM:\SOFTWARE\Microsoft\Windows\CurrentVersion\Authentication\Credential Providers\$Clsid"
$ClsidKey = "HKLM:\SOFTWARE\Classes\CLSID\$Clsid"

if (Test-Path $CpKey) { Remove-Item -Recurse -Force $CpKey }
if (Test-Path $ClsidKey) { Remove-Item -Recurse -Force $ClsidKey }

$ShortcutPath = Join-Path ([Environment]::GetFolderPath('CommonStartMenu')) 'Programs\WinHowdy.lnk'
if (Test-Path $ShortcutPath) { Remove-Item -Force $ShortcutPath }

if (Test-Path $InstallDir) {
    Remove-Item -Recurse -Force $InstallDir -ErrorAction SilentlyContinue
}

if ($RemoveUserData -and (Test-Path $DataDir)) {
    Remove-Item -Recurse -Force $DataDir
    Write-Host "Removed user data at $DataDir."
}

Write-Host "WinHowdy uninstalled cleanly. Your standard Password/PIN sign-in was never modified." -ForegroundColor Green
