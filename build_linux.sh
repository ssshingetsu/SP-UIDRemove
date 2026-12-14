#!/usr/bin/env bash
# Cross-compile on Linux with MinGW-w64.  Needs: g++-mingw-w64, python3, and DXC
# (https://github.com/microsoft/DirectXShaderCompiler/releases, linux_dxc_*.tar.gz).
# Set DXC_DIR to the extracted folder (containing bin/ and lib/).
set -euo pipefail
cd "$(dirname "$0")"
DXC_DIR="${DXC_DIR:-$HOME/dxc}"
mkdir -p build
DXC_EXE="$DXC_DIR/bin/dxc" LD_LIBRARY_PATH="$DXC_DIR/lib" python3 tools/embed_shaders.py
x86_64-w64-mingw32-g++-posix -std=c++20 -O2 -fpermissive -shared -static -static-libgcc -static-libstdc++ \
  -Icompat -Ithird_party/reshade/include -Ithird_party/imgui -DNOMINMAX \
  src/addon.cpp -o build/NoUID.addon64 -s
echo "Built build/NoUID.addon64"
