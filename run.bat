@echo off
REM Build (if needed) and launch fluid3D in normal mode (no capture).
REM Usage:  run.bat          -> GPU path (default)
REM         run.bat cpu      -> force CPU path (FLUIDS_CPU=1)
setlocal
set "QT=C:\Qt\6.11.1\mingw_64\bin"
set "MINGW=C:\Qt\Tools\mingw1310_64\bin"
set "BUILD=%~dp0build"
set "PATH=%QT%;%MINGW%;%PATH%"

REM make sure we never run in capture (screenshot-and-quit) mode
set "FLUIDS_CAPTURE_DIR="
if /i "%~1"=="cpu" ( set "FLUIDS_CPU=1" ) else ( set "FLUIDS_CPU=" )

if not exist "%BUILD%" mkdir "%BUILD%"
pushd "%BUILD%"
qmake "%~dp0fluid3D.pro" -spec win32-g++ "CONFIG+=debug"
mingw32-make -j8
if errorlevel 1 ( echo Build failed & popd & exit /b 1 )
popd

set "EXE=%BUILD%\debug\fluid3D.exe"
if not exist "%EXE%" ( echo fluid3D.exe not found at "%EXE%" & exit /b 1 )
echo Launching %EXE%
"%EXE%"
endlocal
