@echo off
setlocal
cd /d "%~dp0"
if not exist build mkdir build
cl /nologo /W4 /EHsc /std:c++17 /utf-8 /DUNICODE /D_UNICODE main.cpp /Fo:build\main.obj /Fe:build\PR2.exe /link /SUBSYSTEM:WINDOWS user32.lib gdi32.lib comdlg32.lib shell32.lib
exit /b %errorlevel%

