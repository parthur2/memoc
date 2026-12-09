@echo off
chcp 65001 >nul
setlocal
REM PURE ASCII ONLY - see scripts\build.md (cmd.exe reads .bat with the
REM OEM code page; UTF-8 Chinese bytes can turn into shell metacharacters).
echo ============================================
echo   ag / agent_cli build  [Target=ag]
echo   ag.exe + agent_cli.exe -^> build\release\
echo --------------------------------------------
echo   Extra args: -Config Debug   -Clean
echo ============================================
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0build.ps1" -Target ag %*
if errorlevel 1 (
    echo.
    echo [!] BUILD FAILED - see the log above.
    pause
    exit /b 1
)
echo.
pause
