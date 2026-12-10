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
set "SW_LOADED="
set "SYS_LOADED="

if defined WINDRIVE goto :offline
if /i "%SystemDrive%"=="X:" goto :offline
if exist "%SystemRoot%\System32\config\SOFTWARE" goto :online
goto :offline

:online
echo [Howdy] Online mode (running Windows / Safe Mode).
reg add "HKLM\SOFTWARE\HowdyForWindows" /v Disabled /t REG_DWORD /d 1 /f /reg:64 || goto :onlinefail
reg query "HKLM\SOFTWARE\%CPKEY%" /reg:64 >nul 2>nul
if not errorlevel 1 (
  reg delete "HKLM\SOFTWARE\%CPKEY%" /f /reg:64
  if errorlevel 1 goto :onlinefail
)
sc query HowdyForWindows >nul 2>nul
if not errorlevel 1 (
  sc stop HowdyForWindows >nul 2>nul
  sc config HowdyForWindows start= disabled >nul
  if errorlevel 1 goto :onlinefail
)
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
set "SW_LOADED=1"
reg query "HKLM\HOWDY_SW\%CPKEY%" >nul 2>nul
if not errorlevel 1 (
  reg delete "HKLM\HOWDY_SW\%CPKEY%" /f
  if errorlevel 1 goto :offlinefail
)
reg add "HKLM\HOWDY_SW\HowdyForWindows" /v Disabled /t REG_DWORD /d 1 /f || goto :offlinefail
reg unload HKLM\HOWDY_SW || goto :unloadfail
set "SW_LOADED="
reg load HKLM\HOWDY_SYS "%WINDRIVE%\Windows\System32\config\SYSTEM" || goto :loadfail
set "SYS_LOADED=1"
set "CURRENT="
for /f "tokens=3" %%V in ('reg query HKLM\HOWDY_SYS\Select /v Current 2^>nul') do set "CURRENT=%%V"
if not defined CURRENT goto :controlfail
set /a CURRENT_DEC=%CURRENT%
if errorlevel 1 goto :controlfail
set "CURRENT_PAD=000%CURRENT_DEC%"
set "CURRENT_PAD=%CURRENT_PAD:~-3%"
reg query "HKLM\HOWDY_SYS\ControlSet%CURRENT_PAD%\Services\HowdyForWindows" >nul 2>nul
if errorlevel 1 (
  reg unload HKLM\HOWDY_SYS || goto :unloadfail
  set "SYS_LOADED="
  echo [Howdy] The provider was disabled. No Howdy service is registered in the active control set.
  goto :end
)
reg add "HKLM\HOWDY_SYS\ControlSet%CURRENT_PAD%\Services\HowdyForWindows" /v Start /t REG_DWORD /d 4 /f || goto :offlinefail
reg unload HKLM\HOWDY_SYS || goto :unloadfail
set "SYS_LOADED="
echo.
echo [Howdy] Done. Close this window and restart the PC ("Continue" to Windows).
goto :end

:controlfail
reg unload HKLM\HOWDY_SYS || goto :unloadfail
set "SYS_LOADED="
echo [Howdy] Could not determine the active Windows control set. No service startup setting was changed.
goto :end

:loadfail
echo [Howdy] Could not load the registry hive. If the drive is BitLocker-locked, unlock it first:
echo          manage-bde -unlock %WINDRIVE% -RecoveryPassword ^<your-recovery-key^>
goto :cleanup

:offlinefail
echo [Howdy] An offline registry update failed. Some settings may still need manual recovery.
goto :cleanup

:unloadfail
echo [Howdy] Could not unload a registry hive. Close this window only after checking the mount state.

:cleanup
if defined SYS_LOADED reg unload HKLM\HOWDY_SYS 2>nul
if defined SW_LOADED reg unload HKLM\HOWDY_SW 2>nul
goto :end

:onlinefail
echo [Howdy] One or more online disable operations failed. Check the registry and service state.
goto :end

:end
endlocal
