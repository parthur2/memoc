@echo off
cd /d "%~dp0"
echo ============================================
echo  memoc one-click installer build
echo  Prereq: Inno Setup 6 installed
echo ============================================

echo [1/4] Building release (scripts\build.ps1)...
powershell -NoProfile -ExecutionPolicy Bypass -File "scripts\build.ps1"
if errorlevel 1 (
    echo   [!] Build failed. Check the compile output above.
    pause
    exit /b 1
)

echo [2/4] Pre-release antivirus gate (scripts\check_release_av.ps1)...
powershell -NoProfile -ExecutionPolicy Bypass -File "scripts\check_release_av.ps1" -Dir "build\release"
if errorlevel 1 (
    echo   [!] AV gate failed: Defender flags a binary in build\release.
    echo       Shipping this build means every user loses the exe to quarantine.
    echo       Fix: code-sign the binaries, then resubmit to Microsoft.
    pause
    exit /b 1
)

echo [3/4] Locating Inno Setup compiler...
set "ISCC="
if exist "%ProgramFiles%\Inno Setup 6\ISCC.exe" set "ISCC=%ProgramFiles%\Inno Setup 6\ISCC.exe"
if not defined ISCC if exist "%ProgramFiles(x86)%\Inno Setup 6\ISCC.exe" set "ISCC=%ProgramFiles(x86)%\Inno Setup 6\ISCC.exe"
if not defined ISCC (
    echo   [!] ISCC.exe not found. Install Inno Setup 6 first.
    pause
    exit /b 1
)

echo [4/4] Generating installer with install.iss...
"%ISCC%" install.iss
if errorlevel 1 (
    echo   [!] Packaging failed. Check install.iss.
    pause
    exit /b 1
)

echo.
echo Done. Installer: installer\memoc-Setup.exe
echo.
pause
