@echo off
chcp 65001 >nul
setlocal
REM NOTE: 'shift' moves %1 into %0, so %0 (and %~dp0) is no longer the script
REM       path after the arg loop below. Save the script dir BEFORE shifting.
set "SCRIPT_DIR=%~dp0"
REM ===================================================================
REM  memoc FULL build  [Target=all]
REM  memoc.exe + ag / agent_cli + webui frontend + runtime deps
REM
REM  NOTE: keep this file PURE ASCII. cmd.exe reads a .bat with the OEM
REM        code page (936 on zh-CN Windows). UTF-8 Chinese bytes get
REM        mis-decoded and some byte pairs turn into shell metacharacters
REM        (| ^ \) -> the batch file is torn into bogus commands.
REM        Chinese notes live in scripts\build.md instead.
REM        This file must also use CRLF line endings (goto :label needs it).
REM
REM  Extra args: -SkipWeb   -Clean   -Both   -Config <Release|Debug>
REM  Default: Release ONLY (fast). -Both builds Release AND Debug.
REM ===================================================================
echo ============================================
echo   memoc FULL build  [Target=all]
echo   memoc.exe + ag / agent_cli + webui + runtime deps
echo --------------------------------------------
echo   Extra args: -SkipWeb   -Clean   -Both
echo   Default: Release only
echo   Use -Both to build Release AND Debug
echo   Use -Config Release or -Config Debug for one config only
echo ============================================
REM ---------------------------------------------------------------------
REM Arg parsing. findstr (NOT find) is required: Windows "find" has NO
REM /i switch and leaves errorlevel=0 even when it errors out => every
REM "if not errorlevel 1" would be ALWAYS true (silent no-op).
REM /c: makes a leading "-" a literal string instead of a switch.
REM -Both belongs to this script only, so it is dropped from %REST%.
REM ---------------------------------------------------------------------
set "BOTH="
set "HASCFG="
set "REST="
:parse
if "%~1"=="" goto :parsed
if /i "%~1"=="-Both" goto :saw_both
if /i "%~1"=="-Config" goto :saw_config
set "REST=%REST% %1"
shift
goto :parse
:saw_both
set "BOTH=1"
shift
goto :parse
:saw_config
set "HASCFG=1"
set "REST=%REST% %1"
shift
goto :parse
:parsed
if defined BOTH if defined HASCFG goto :conflict
REM -SkipWeb is a switch: passing it twice makes PowerShell fail to bind.
REM The Debug round reuses the frontend built by the Release round.
set "SKIPWEB=-SkipWeb"
echo %REST%|findstr /i /c:"-SkipWeb">nul
if not errorlevel 1 set "SKIPWEB="
if defined BOTH goto :both
if defined HASCFG goto :one
powershell -NoProfile -ExecutionPolicy Bypass -File "%SCRIPT_DIR%build.ps1" -Target all -Config Release %REST%
if errorlevel 1 goto :fail
goto :done
:both
powershell -NoProfile -ExecutionPolicy Bypass -File "%SCRIPT_DIR%build.ps1" -Target all -Config Release %REST%
if errorlevel 1 goto :fail
powershell -NoProfile -ExecutionPolicy Bypass -File "%SCRIPT_DIR%build.ps1" -Target all -Config Debug %SKIPWEB% %REST%
if errorlevel 1 goto :fail
goto :done
:one
powershell -NoProfile -ExecutionPolicy Bypass -File "%SCRIPT_DIR%build.ps1" -Target all %REST%
if errorlevel 1 goto :fail
goto :done
:conflict
echo.
echo [!] -Both and -Config are mutually exclusive - use one or the other.
pause
exit /b 1
:fail
echo.
echo [!] BUILD FAILED - see the log above.
pause
exit /b 1
:done
echo.
pause
REM Explicit exit code: the findstr probes above leave errorlevel=1 when
REM nothing matches, and echo/pause do NOT reset it => without this line
REM the script would exit 1 even though both build rounds succeeded.
exit /b 0
