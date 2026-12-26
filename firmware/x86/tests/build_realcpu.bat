@echo off
rem 32-bit build of realcpu.c with the installed Visual Studio 2019 build tools; result build\realcpu.exe
call "C:\Program Files (x86)\Microsoft Visual Studio\2019\BuildTools\VC\Auxiliary\Build\vcvars32.bat" >nul
cd /d %~dp0
if not exist build mkdir build
cl /nologo /O1 /W0 /GS- /Fo:build\ /Fe:build\realcpu.exe realcpu.c /link /SAFESEH:NO
