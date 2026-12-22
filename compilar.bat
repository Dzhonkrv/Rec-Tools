@echo off
rem Requiere MinGW-w64 (g++) en el PATH.
g++ -std=c++17 -O2 -municode -mwindows -static -s main.cpp -o GrabadoraLigera.exe -ld2d1 -ldwrite -lmfplat -lmfreadwrite -lmfuuid -lmf -ld3d11 -ldxgi -ldxguid -lstrmiids -lole32 -loleaut32 -luuid -ldwmapi -lshell32
pause
