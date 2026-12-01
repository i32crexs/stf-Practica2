@echo off
rem Compila y ejecuta las pruebas del nucleo y el simulador de dispositivo en el PC.
rem Requiere gcc (MinGW). Uso:  host\build.bat test | sim
setlocal
set CORE=..\src\crc32.c ..\src\flashlog.c ..\src\protocol.c ..\src\fwd.c ..\src\sensor_model.c
set CFLAGS=-std=gnu11 -Wall -Wextra -O1 -I..\include -I.
pushd "%~dp0"
if "%1"=="sim" goto sim
gcc %CFLAGS% -o test_core.exe test_core.c hal_file.c %CORE% -lm || goto fail
test_core.exe
popd
exit /b %errorlevel%
:sim
gcc %CFLAGS% -o sim_device.exe sim_device.c hal_file.c %CORE% -lm -lws2_32 || goto fail
echo sim_device.exe compilado
popd
exit /b 0
:fail
popd
exit /b 1
