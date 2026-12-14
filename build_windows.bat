@echo off
REM Build with Visual Studio (x64 Native Tools Command Prompt) or portable MSVC.
REM Set DXC_EXE if dxc.exe is not on PATH.
cd /d "%~dp0"
if not exist build mkdir build
python tools\embed_shaders.py || exit /b 1
cl /nologo /utf-8 /std:c++20 /O2 /EHsc /MT /W3 /LD /DNOMINMAX /Ithird_party\reshade\include /Ithird_party\imgui ^
   src\addon.cpp /Fobuild\ /Febuild\NoUID.addon64 /link user32.lib || exit /b 1
echo Built build\NoUID.addon64
