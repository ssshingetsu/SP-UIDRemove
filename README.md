# NoUID

A ReShade add-on (D3D12, Unreal Engine 5) that hides the full-screen diagonal watermark and the
UID line while leaving all other UI text alone. It patches the game's Slate **text** pixel shader
(CRC32 `0x17D28934`) at runtime.

## Folder layout

| Path | What it is |
|---|---|
| `src/addon.cpp` | The add-on: shader swap, settings UI, F10 hotkey |
| `src/patched_shader.h` | Compiled patched shader as a byte array (generated, see below) |
| `shaders/0x17D28934.ps_6_6.hlsl` | Patched shader source (edit this) |
| `shaders/shared.h` | Layout of the settings the add-on sends to the shader |
| `original/0x17D28934.ps_6_6.cso` | The original shader dumped from the game (reference) |
| `tools/embed_shader.py` | Converts a `.cso` into `patched_shader.h` |
| `third_party/` | ReShade 6.7.3 add-on headers + Dear ImGui 1.92.5 (docking) header |
| `compat/Windows.h` | Case shim so MinGW finds `<Windows.h>` |

## How it works

1. **Root signatures.** Every D3D12 root signature the game creates gets 12 extra root constants
   at `b13, space50` (skipped if it would exceed the 64-DWORD limit).
2. **Shader swap.** When the game creates a pipeline whose pixel shader has CRC32 `0x17D28934`,
   the bytecode is replaced with the patched shader.
3. **Settings.** Before every draw that uses a patched pipeline, the current settings and screen size
   are pushed into those root constants, so changes apply instantly.
4. **The shader** discards a text pixel when:
   - *Watermark:* the glyph is drawn at an angle (atlas UV derivatives are not axis-aligned).
   - *UID:* the pixel lies inside the UID box (fractions of screen width/height).
   - With *Debug* on, those pixels are painted magenta instead.

## Building

### Windows (Visual Studio) - recommended
Open "x64 Native Tools Command Prompt for VS", make sure `dxc` and `python` are on PATH, then run:
```
build_windows.bat
```

### Linux (MinGW cross-compile)
```
sudo apt install g++-mingw-w64 python3
# download linux_dxc_*.tar.gz from github.com/microsoft/DirectXShaderCompiler/releases, extract to ~/dxc
DXC_DIR=~/dxc ./build_linux.sh
```
Output: `build/NoUID.addon64`.

> **MinGW caveat:** MinGW returns small structs from C++ member functions differently from MSVC
> (which ReShade is built with). **Never call ReShade methods that return a struct by value**
> (e.g. `get_current_back_buffer()`, `get_resource_desc()`) in a MinGW build. That's why the
> screen size comes from `GetClientRect(get_hwnd())`. MSVC builds don't have this problem.

## Installing

- ReShade **6.7.3+ with full add-on support**, installed for the game with DirectX 12.
- Put `NoUID.addon64` next to ReShade's `dxgi.dll` (usually `...\Binaries\Win64\`).
- Settings: ReShade overlay → Add-ons → NoUID. **F10** toggles everything. Settings save to `ReShade.ini`.
- Log lines starting with `NoUID:` appear in `ReShade.log`.

UID box used for this game (bottom-left line), in % of screen:
- Whole line (UID + ping + test-version notice): Left 0, Right 47, Top 96.5, Bottom 100
- UID only: Left 0, Right 11, Top 96.5, Bottom 100

## Reusing for another shader or game

1. Dump the shader with the RenoDX devkit and note its CRC32 (the hex in the file name).
2. Decompile it to HLSL. Keep the **same inputs, outputs and registers** as the original.
   Add `#include "./shared.h"` and your checks at the top of `main`.
3. Change `kTargetCrc` in `src/addon.cpp` and the shader file name in the build scripts.
4. To patch **several** shaders: embed each one (`embed_shader.py` with a different array name) and
   turn the CRC check in `OnCreatePipeline` into a lookup table of CRC → bytecode.
5. To send more settings: add fields to `shaders/shared.h` and to the `values[]` array in
   `PushIfPatched`, and keep `kConstantCount` ≥ the number of floats (a multiple of 4).

If a game update changes the shader, its CRC changes and the patch silently stops applying.
The overlay then shows "Patched text pipelines: 0". Dump the shader again and update it.

## Caveats

- Online games with anti-cheat may block add-on builds of ReShade. Use at your own risk.
- The extra root constants are added to every root signature. Most UE5 games accept this. If a
  game crashes at startup, check `ReShade.log` for the cause.

## Licenses

ReShade headers: BSD 3-Clause (`third_party/reshade/LICENSE.md`).
Dear ImGui: MIT (`third_party/imgui/LICENSE.txt`).
