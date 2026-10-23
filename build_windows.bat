@echo off
REM Build with Visual Studio. Run from "x64 Native Tools Command Prompt for VS".
REM dxc.exe ships with the Windows SDK (or get it from the DirectXShaderCompiler releases).
cd /d "%~dp0"
if not exist build mkdir build
dxc -T ps_6_6 -E main -HV 2021 -O3 shaders\0x17D28934.ps_6_6.hlsl -Fo build\patched.cso || exit /b 1
python tools\embed_shader.py build\patched.cso src\patched_shader.h || exit /b 1
cl /nologo /std:c++20 /O2 /EHsc /MT /LD /DNOMINMAX /Ithird_party\reshade\include /Ithird_party\imgui ^
   src\addon.cpp /Fobuild\ /Febuild\NoUID.addon64 /link user32.lib || exit /b 1
echo Built build\NoUID.addon64
