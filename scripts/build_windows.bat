@echo off
setlocal enabledelayedexpansion
set "BUILD_TYPE=%~1"
if "%BUILD_TYPE%"=="" set "BUILD_TYPE=Release"
set "ROOT=%~dp0.."

where vcpkg >nul 2>nul
if %ERRORLEVEL% NEQ 0 (
    echo [ERROR] vcpkg is required. Install vcpkg and add it to PATH.
    exit /b 1
)

call vcpkg install --triplet x64-windows
if %ERRORLEVEL% NEQ 0 exit /b %ERRORLEVEL%

cmake -S "%ROOT%" -B "%ROOT%\build\host\%BUILD_TYPE%" ^
  -G "Visual Studio 17 2022" -A x64 ^
  -DCMAKE_TOOLCHAIN_FILE="%VCPKG_INSTALLATION_ROOT%\scripts\buildsystems\vcpkg.cmake" ^
  -DVCPKG_MANIFEST_MODE=ON ^
  -DVCPKG_TARGET_TRIPLET=x64-windows
if %ERRORLEVEL% NEQ 0 exit /b %ERRORLEVEL%

cmake --build "%ROOT%\build\host\%BUILD_TYPE%" --config %BUILD_TYPE% --parallel
if %ERRORLEVEL% NEQ 0 exit /b %ERRORLEVEL%

ctest --test-dir "%ROOT%\build\host\%BUILD_TYPE%" -C %BUILD_TYPE% --output-on-failure
if %ERRORLEVEL% NEQ 0 exit /b %ERRORLEVEL%

echo Windows %BUILD_TYPE% build and tests succeeded.