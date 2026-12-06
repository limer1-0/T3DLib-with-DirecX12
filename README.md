# T3D Engine for Direct3D 12

This port brings André LaMothe’s T3D engine to 64-bit Windows. The original software rasterizer renders each frame, and Direct3D 12 presents it. 
LaMothe wrote the engine and demos for *Tricks of the 3D Game Programming Gurus: Advanced 3D Graphics and Rasterization* (Sams, 2003).

## Engine changes

- **Display.** `T3D_SURFACE` replaces DirectDraw surfaces with memory buffers in the original 8-, 16-, and 32-bit pixel formats. `DDraw_Flip` passes the completed frame to a presenter, which converts it to 32-bit colour and displays it with Direct3D 12. 
- **Input and audio.** The `DMusic_*` functions play MIDI through the Windows MCI sequencer. The engine uses DirectInput for input and DirectSound for sound effects.
- **C++ and x64 support.** Compiler intrinsics replace x86 inline assembly. The port also updates standard library headers, loop variable declarations, and string types for modern C++ compilers.

## New files

| Files | Purpose |
| --- | --- |
| `t3d_surface.h`, `t3d_surface.cpp` | Define and implement `T3D_SURFACE`. |
| `t3d_present.h`, `t3d_present.cpp` | Present completed frames using Direct3D 12 or GDI. |
| `t3d_ddcompat.h` | Maps legacy DirectDraw names to `T3D_SURFACE`. |

## Building

Use the Windows 10 SDK or later. The legacy DirectX SDK is optional.

| Visual Studio project setting | Configuration |
| --- | --- |
| Character Set | Select **Use Multi-Byte Character Set**. |
| Preprocessor Definitions | Add `_CRT_SECURE_NO_WARNINGS` and `_CRT_NONSTDC_NO_DEPRECATE`. |

## Building the original demos

1. Remove `#include <ddraw.h>`. The header conflicts with `T3DLIB1.h`.
2. Remove the DirectMusic headers `dmksctrl.h`, `dmusici.h`, `dmusicc.h`, and `dmusicf.h`.
3. Replace `<iostream.h>` with `<iostream>`.
4. Where needed, use `const char*` for string table entries, declare loop counters in each `for` statement that needs them, and use `INT_PTR CALLBACK` in the `DialogProc` declaration.