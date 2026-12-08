@echo off
setlocal enabledelayedexpansion
title NOVA-LuminaRT Auto Build (Release)

set "ROOT=%~dp0"
if "%ROOT:~-1%"=="\" set "ROOT=%ROOT:~0,-1%"
set "BUILD_DIR=%ROOT%\build\windows-msvc"
set "STUDIO_EXE=%BUILD_DIR%\apps\guerrilla\Release\nova_guerrilla.exe"

echo ============================================================
echo   NOVA-LuminaRT Auto Build (Release)
echo ============================================================
echo.

:: 1. Close NOVA Studio if running so linker never fails with LNK1104
tasklist /FI "IMAGENAME eq nova_guerrilla.exe" 2>nul | find /I "nova_guerrilla.exe" >nul
if "%ERRORLEVEL%"=="0" (
    echo [1/4] Closing running nova_guerrilla.exe...
    taskkill /F /IM nova_guerrilla.exe >nul 2>&1
    timeout /t 1 /nobreak >nul
) else (
    echo [1/4] nova_guerrilla.exe is not running.
)

:: 2. Detect updated .slang includes (modules/ or bsdf/) and touch world.slang
echo [2/4] Checking Slang shader dependencies...
powershell -NoProfile -ExecutionPolicy Bypass -Command ^
  "$spvPath = '%BUILD_DIR%\engine\renderer\shaders\world_rt_spv.spv'; " ^
  "if (Test-Path $spvPath) { " ^
  "  $spvTime = (Get-Item $spvPath).LastWriteTime; " ^
  "  $newer = Get-ChildItem '%ROOT%\engine\renderer\shaders\modules','%ROOT%\engine\renderer\shaders\bsdf' -Filter '*.slang' -ErrorAction SilentlyContinue | Where-Object { $_.LastWriteTime -gt $spvTime }; " ^
  "  if ($newer) { " ^
  "    Write-Host ('      Updated shaders: ' + (($newer | ForEach-Object Name) -join ', ')); " ^
  "    (Get-Item '%ROOT%\engine\renderer\shaders\world.slang').LastWriteTime = Get-Date; " ^
  "  } " ^
  "}"

:: 3. Locate Visual Studio 2022 vcvars64.bat
set "VCVARS="
for %%E in (Professional Enterprise Community BuildTools) do (
    if not defined VCVARS (
        if exist "C:\Program Files\Microsoft Visual Studio\2022\%%E\VC\Auxiliary\Build\vcvars64.bat" (
            set "VCVARS=C:\Program Files\Microsoft Visual Studio\2022\%%E\VC\Auxiliary\Build\vcvars64.bat"
        )
    )
)
if not defined VCVARS (
    echo [ERROR] Visual Studio 2022 vcvars64.bat not found!
    pause
    exit /b 1
)

echo [3/4] Loading MSVC x64 environment...
call "%VCVARS%" >nul

:: 4. Build (default: all Release targets, or pass a specific target like: build_release.bat nova_guerrilla)
set "TARGET_ARG="
set "AUTO_RUN=0"
for %%A in (%*) do (
    if /I "%%A"=="--run" (
        set "AUTO_RUN=1"
    ) else (
        set "TARGET_ARG=--target %%A"
    )
)

echo [4/4] Building Release %TARGET_ARG%...
cmake --build "%BUILD_DIR%" --config Release %TARGET_ARG%
if errorlevel 1 (
    echo.
    echo ============================================================
    echo   BUILD FAILED!
    echo ============================================================
    pause
    exit /b 1
)

echo.
echo ============================================================
echo   BUILD SUCCEEDED!
echo   Studio: %STUDIO_EXE%
echo ============================================================

if "%AUTO_RUN%"=="1" (
    if exist "%STUDIO_EXE%" (
        echo Launching NOVA Studio...
        start "" "%STUDIO_EXE%"
    )
) else (
    echo.
    choice /C YN /T 5 /D N /M "Launch NOVA Studio now (auto-close in 5s)"
    if errorlevel 2 goto :done
    if errorlevel 1 (
        if exist "%STUDIO_EXE%" start "" "%STUDIO_EXE%"
    )
)

:done
endlocal
exit /b 0
