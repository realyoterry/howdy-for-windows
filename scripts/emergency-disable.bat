@echo off
rem ===========================================================================
rem  Howdy for Windows - EMERGENCY DISABLE
rem
rem  Removes the lock-screen Credential Provider registration and stops the
rem  service from starting, so the normal PIN/password sign-in is all that's left.
rem
rem  Works in three situations:
rem    * Normal Windows or Safe Mode  : run as Administrator.
rem    * Recovery Command Prompt (WinRE / "Troubleshoot > Advanced > Command Prompt")
rem      : edits the OFFLINE registry hives of the installed Windows.
rem  Usage:   emergency-disable.bat            (auto-detects)
rem           emergency-disable.bat D:         (force the Windows drive letter, offline mode)
rem ===========================================================================
setlocal EnableExtensions
set "CLSID={E9F4D31C-5C94-41BF-8EDB-F64E8FC6EE15}"
set "CPKEY=Microsoft\Windows\CurrentVersion\Authentication\Credential Providers\%CLSID%"
set "WINDRIVE=%~1"

if defined WINDRIVE goto :offline
if /i "%SystemDrive%"=="X:" goto :offline
if exist "%SystemRoot%\System32\config\SOFTWARE" goto :online
goto :offline

:online
echo [Howdy] Online mode (running Windows / Safe Mode).
reg add "HKLM\SOFTWARE\HowdyForWindows" /v Disabled /t REG_DWORD /d 1 /f /reg:64
reg delete "HKLM\SOFTWARE\%CPKEY%" /f /reg:64
sc stop HowdyForWindows
sc config HowdyForWindows start= disabled
echo.
echo [Howdy] Done. Lock or restart: only the normal sign-in options remain.
goto :end

:offline
if not defined WINDRIVE (
  for %%D in (C D E F G H I J K L M N O P Q R S T U V W Y Z) do (
    if exist "%%D:\Windows\System32\config\SOFTWARE" if not defined WINDRIVE set "WINDRIVE=%%D:"
  )
)
if not defined WINDRIVE (
  echo [Howdy] Could not find an installed Windows. Re-run as: %~nx0 D:
  goto :end
)
echo [Howdy] Offline mode: editing Windows on %WINDRIVE%
reg load HKLM\HOWDY_SW "%WINDRIVE%\Windows\System32\config\SOFTWARE" || goto :loadfail
reg delete "HKLM\HOWDY_SW\%CPKEY%" /f
reg add "HKLM\HOWDY_SW\HowdyForWindows" /v Disabled /t REG_DWORD /d 1 /f
reg unload HKLM\HOWDY_SW
reg load HKLM\HOWDY_SYS "%WINDRIVE%\Windows\System32\config\SYSTEM" || goto :loadfail
reg add "HKLM\HOWDY_SYS\ControlSet001\Services\HowdyForWindows" /v Start /t REG_DWORD /d 4 /f
reg unload HKLM\HOWDY_SYS
echo.
echo [Howdy] Done. Close this window and restart the PC ("Continue" to Windows).
goto :end

:loadfail
echo [Howdy] Could not load the registry hive. If the drive is BitLocker-locked, unlock it first:
echo          manage-bde -unlock %WINDRIVE% -RecoveryPassword ^<your-recovery-key^>
:end
endlocal
