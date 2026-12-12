@echo off
rem Builds DAOManualDraw.dll (32-bit). Needs Visual Studio with the C++ workload (and its bundled vcpkg)
rem and a DAOLib source tree: by default ..\DAOLib, or set DAOLIB_DIR before running.
call "C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvarsall.bat" amd64_x86 >nul || exit /b 1
if not defined VCPKG_ROOT set "VCPKG_ROOT=C:\Program Files\Microsoft Visual Studio\18\Community\VC\vcpkg"
set "DAO_GAME_DIR="
cd /d "%~dp0"
if not defined DAOLIB_DIR set "DAOLIB_DIR=%~dp0..\DAOLib"
set "DAOLIB_DIR=%DAOLIB_DIR:\=/%"
cmake --preset release -DDAOLIB_DIR="%DAOLIB_DIR%" || exit /b 2
cmake --build --preset release --target DAOManualDraw || exit /b 3
echo BUILD_OK
