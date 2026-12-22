@echo off
rem Requiere MinGW-w64 (g++ y windres) en el PATH.
cd /d "%~dp0"
if not exist build mkdir build
windres -I recursos recursos\app.rc -O coff -o build\app.o || goto error
g++ -std=c++17 -O2 -municode -mwindows -static -s src\main.cpp build\app.o -o build\GrabadoraLigera.exe -ld2d1 -ldwrite -lmfplat -lmfreadwrite -lmfuuid -lmf -ld3d11 -ldxgi -ldxguid -lstrmiids -lole32 -loleaut32 -luuid -ldwmapi -lshell32 || goto error
echo.
echo Listo: build\GrabadoraLigera.exe
pause
exit /b 0
:error
echo.
echo No se pudo compilar. Revisa el mensaje de arriba.
pause
exit /b 1
