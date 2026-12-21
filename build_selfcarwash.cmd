@echo off
setlocal
set "SDK=C:\Users\MSI\AppData\Local\Temp\opencode\vicehook-sdk\SDK"
set "INC=C:\Users\MSI\AppData\Local\Temp\opencode\selfcarwash"
set "OUT=E:\port\vodka-win64\mods"
call "C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars64.bat" >nul
if errorlevel 1 exit /b 1
cl /nologo /O2 /MT /std:c++17 /EHsc /LD /I"%SDK%\inc" /I"%INC%" "%INC%\selfcarwash.cpp" /Fo:"%INC%\selfcarwash.obj" /Fe:"%OUT%\SelfCarWash.asi" /link /LIBPATH:"%SDK%\lib" ViceHook.lib user32.lib
