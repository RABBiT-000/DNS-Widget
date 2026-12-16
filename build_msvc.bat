@echo off
rem Run from a "x64 Native Tools Command Prompt for VS"
rc /nologo app.rc || exit /b 1
cl /nologo /O2 /EHsc /std:c++17 /DUNICODE /D_UNICODE DnsWidget.cpp app.res /link /MANIFEST:NO /SUBSYSTEM:WINDOWS /OUT:DnsWidget.exe
