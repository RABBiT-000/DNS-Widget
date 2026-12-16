@echo off
rem Build with MinGW-w64 (g++ and windres on PATH)
windres app.rc -O coff -o app.res.o || exit /b 1
g++ -O2 -std=c++17 -municode -mwindows -static -static-libgcc -static-libstdc++ DnsWidget.cpp app.res.o -o DnsWidget.exe -lcomctl32 -lcomdlg32 -liphlpapi -lws2_32 -lshell32 -lgdi32 -luser32 -ladvapi32 -lole32
