@echo off
chcp 65001 >nul
setlocal
REM PURE ASCII ONLY - see scripts\build.md (cmd.exe reads .bat with the
REM OEM code page; UTF-8 Chinese bytes can turn into shell metacharacters).
echo ============================================
echo   memoc main program build  [Target=memoc]
echo   memoc.exe + runtime deps -^> build\release\
echo --------------------------------------------
echo   Extra args: -Config Debug   -SkipWeb   -Clean
echo ============================================
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0build.ps1" -Target memoc %*
if errorlevel 1 (
    echo.
    echo [!] BUILD FAILED - see the log above.
    pause
    exit /b 1
)
echo.
pause
