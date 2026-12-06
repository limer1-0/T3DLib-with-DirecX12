// T3D_SURFACE.H - software replacement for DirectDraw surfaces
//
// A T3D_SURFACE is just a block of ordinary system memory that holds pixels.
// It does what IDirectDrawSurface7 used to do.
// The memory is a GDI DIB section, so TextOut can draw straight into it.

#pragma once

#include <windows.h>

#define T3D_BLT_KEYSRC   0x00008000

struct T3D_SURFACE
{
    int     width, height;  // size in pixels
    int     bpp;            // 8, 16 (5.6.5) or 32 (0xAARRGGBB)
    int     pitch;          
    UCHAR  *bits;           // first pixel of the top row
    HBITMAP dib;            // DIB section that owns 'bits'
    HDC     dc;             // memory DC with the DIB selected (for GDI text)
    HGDIOBJ old_bitmap;     // bitmap the DC had before, restored on destroy
    UINT    color_key;      // keyed blits skip source pixels equal to this
    RECT    clip;           // blits and fills into this surface are clipped to it

    HRESULT GetDC(HDC *hdc);
    HRESULT ReleaseDC(HDC hdc);
    HRESULT Blt(RECT *dest_rect, T3D_SURFACE *source, RECT *source_rect, DWORD flags, void *fx);
};

// create a surface; returns NULL on failure. Pixels start as 0 (black).
T3D_SURFACE *T3D_Create_Surface(int width, int height, int bpp);

// free a surface created by T3D_Create_Surface.
void T3D_Destroy_Surface(T3D_SURFACE *surface);

// fill a rectangle (fills the whole surface if NULL) with a colour in the surface's format
void T3D_Fill(T3D_SURFACE *surface, UINT color, const RECT *rect);

// copy source_rect of source into dest_rect of dest (the whole surface if NULL).
// If the rectangles differ in size the image is scaled (nearest neighbour).
// If use_key is non-zero, source pixels equal to source->color_key are skipped.
// Both surfaces must have the same bpp.
void T3D_Blit(T3D_SURFACE *dest, const RECT *dest_rect,
              T3D_SURFACE *source, const RECT *source_rect, int use_key);

// 8-bit surfaces only: give the DIB the palette, so GDI text gets the right colours
void T3D_Set_Palette(T3D_SURFACE *surface, const PALETTEENTRY *palette);
