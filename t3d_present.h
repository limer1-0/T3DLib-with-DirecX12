// T3D_PRESENT.H - shows the engine's software-rendered frames with Direct3D 12
//
// The engine still draws every pixel itself into a CPU back buffer.
// Present_Frame() converts that buffer to 32-bit and has the GPU copy it to
// the window. If Direct3D 12 is not available, it falls back to GDI.

#pragma once

#include <windows.h>

// call once after the window exists. 
int  Present_Init(HWND hwnd, int width, int height, int bpp, int windowed);

// show one frame. pixels/pitch describe the CPU back buffer (pitch in bytes).
// palette is only used when bpp == 8 (pass NULL otherwise).
int  Present_Frame(const void *pixels, int pitch, const PALETTEENTRY *palette);

// release everything
void Present_Shutdown(void);

// 1 if frames go through Direct3D 12, 0 if the GDI fallback is in use
int  Present_Using_D3D12(void);
