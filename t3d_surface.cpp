// T3D_SURFACE.CPP - software replacement for DirectDraw surfaces

#define WIN32_LEAN_AND_MEAN

#include <windows.h>
#include <stdlib.h>
#include <string.h>

#include "t3d_surface.h"

#pragma comment(lib, "gdi32.lib")

///////////////////////////////////////////////////////////////////////////////

T3D_SURFACE *T3D_Create_Surface(int width, int height, int bpp)
{
    if (width <= 0 || height <= 0 || (bpp != 8 && bpp != 16 && bpp != 32))
       return(NULL);

    T3D_SURFACE *surface = (T3D_SURFACE *)calloc(1, sizeof(T3D_SURFACE));
    if (!surface)
       return(NULL);

    // room for a 256-colour table or three 16-bit masks
    DWORD info_mem[(sizeof(BITMAPINFOHEADER) + 256 * sizeof(RGBQUAD)) / sizeof(DWORD)];
    memset(info_mem, 0, sizeof(info_mem));
    BITMAPINFO *info = (BITMAPINFO *)info_mem;

    info->bmiHeader.biSize        = sizeof(BITMAPINFOHEADER);
    info->bmiHeader.biWidth       = width;
    info->bmiHeader.biHeight      = -height;      // top-down, like DirectDraw surfaces
    info->bmiHeader.biPlanes      = 1;
    info->bmiHeader.biBitCount    = (WORD)bpp;
    info->bmiHeader.biCompression = (bpp == 16) ? BI_BITFIELDS : BI_RGB;

    if (bpp == 16){
       // 5.6.5, the engine's 16-bit format
       DWORD *masks = (DWORD *)info->bmiColors;
       masks[0] = 0xF800;
       masks[1] = 0x07E0;
       masks[2] = 0x001F;
    }
    else
    if (bpp == 8)
       info->bmiHeader.biClrUsed = 256;           // colours set by T3D_Set_Palette

    void *bits = NULL;
    surface->dib = CreateDIBSection(NULL, info, DIB_RGB_COLORS, &bits, NULL, 0);
    if (!surface->dib){
       free(surface);
       return(NULL);
    }

    surface->dc = CreateCompatibleDC(NULL);
    if (!surface->dc){
       DeleteObject(surface->dib);
       free(surface);
       return(NULL);
    }

    surface->old_bitmap = SelectObject(surface->dc, surface->dib);

    surface->width     = width;
    surface->height    = height;
    surface->bpp       = bpp;
    surface->pitch     = ((width * bpp + 31) / 32) * 4;   // DIB rows are DWORD aligned
    surface->bits      = (UCHAR *)bits;
    surface->color_key = 0;
    SetRect(&surface->clip, 0, 0, width, height);

    return(surface);

}

///////////////////////////////////////////////////////////////////////////////

void T3D_Destroy_Surface(T3D_SURFACE *surface)
{
    if (!surface)
       return;

    if (surface->dc){
       SelectObject(surface->dc, surface->old_bitmap);
       DeleteDC(surface->dc);
    }

    if (surface->dib)
       DeleteObject(surface->dib);

    free(surface);

}

///////////////////////////////////////////////////////////////////////////////

void T3D_Fill(T3D_SURFACE *surface, UINT color, const RECT *rect)
{
    if (!surface)
       return;

    RECT area;
    if (rect)
       area = *rect;
    else
       SetRect(&area, 0, 0, surface->width, surface->height);

    if (!IntersectRect(&area, &area, &surface->clip))
       return;

    GdiFlush();   // finish pending GDI text first

    int count = area.right - area.left;

    for (int y = area.top; y < area.bottom; y++){
        UCHAR *row = surface->bits + y * surface->pitch;

        if (surface->bpp == 8)
           memset(row + area.left, (UCHAR)color, count);
        else
        if (surface->bpp == 16){
           USHORT *p = (USHORT *)row + area.left;
           for (int x = 0; x < count; x++)
               p[x] = (USHORT)color;
        }
        else{
           UINT *p = (UINT *)row + area.left;
           for (int x = 0; x < count; x++)
               p[x] = color;
        }
    }

}

///////////////////////////////////////////////////////////////////////////////

// keyed, nearest-neighbour copy into vis, the visible part of dest_rect
template <typename PIXEL>
static void Blit_Pixels(T3D_SURFACE *dest, const RECT &dest_rect, const RECT &vis,
                        T3D_SURFACE *source, const RECT &source_rect, int use_key)
{
    int sw = source_rect.right - source_rect.left;
    int sh = source_rect.bottom - source_rect.top;
    int dw = dest_rect.right - dest_rect.left;
    int dh = dest_rect.bottom - dest_rect.top;

    // 32-bit: the colour key ignores alpha
    const UINT mask = (sizeof(PIXEL) == 4) ? 0x00FFFFFFu : 0xFFFFFFFFu;
    const UINT key  = source->color_key & mask;

    for (int y = vis.top; y < vis.bottom; y++){
        int sy = source_rect.top + (int)((__int64)(y - dest_rect.top) * sh / dh);

        PIXEL       *drow = (PIXEL *)(dest->bits + y * dest->pitch);
        const PIXEL *srow = (const PIXEL *)(source->bits + sy * source->pitch);

        for (int x = vis.left; x < vis.right; x++){
            int sx = source_rect.left + (int)((__int64)(x - dest_rect.left) * sw / dw);
            PIXEL p = srow[sx];

            if (!use_key || ((UINT)p & mask) != key)
               drow[x] = p;
        }
    }

}

///////////////////////////////////////////////////////////////////////////////

void T3D_Blit(T3D_SURFACE *dest, const RECT *dest_rect,
              T3D_SURFACE *source, const RECT *source_rect, int use_key)
{
    if (!dest || !source || dest->bpp != source->bpp)
       return;

    RECT drect, srect;

    if (dest_rect)
       drect = *dest_rect;
    else
       SetRect(&drect, 0, 0, dest->width, dest->height);

    if (source_rect)
       srect = *source_rect;
    else
       SetRect(&srect, 0, 0, source->width, source->height);

    RECT whole_source;
    SetRect(&whole_source, 0, 0, source->width, source->height);
    if (!IntersectRect(&srect, &srect, &whole_source))
       return;

    if (drect.right <= drect.left || drect.bottom <= drect.top)
       return;

    RECT vis;
    if (!IntersectRect(&vis, &drect, &dest->clip))
       return;

    GdiFlush();

    if (dest->bpp == 8)
       Blit_Pixels<UCHAR>(dest, drect, vis, source, srect, use_key);
    else
    if (dest->bpp == 16)
       Blit_Pixels<USHORT>(dest, drect, vis, source, srect, use_key);
    else
       Blit_Pixels<UINT>(dest, drect, vis, source, srect, use_key);

}

///////////////////////////////////////////////////////////////////////////////

void T3D_Set_Palette(T3D_SURFACE *surface, const PALETTEENTRY *palette)
{
    if (!surface || !palette || surface->bpp != 8)
       return;

    RGBQUAD colors[256];
    for (int i = 0; i < 256; i++){
        colors[i].rgbRed      = palette[i].peRed;
        colors[i].rgbGreen    = palette[i].peGreen;
        colors[i].rgbBlue     = palette[i].peBlue;
        colors[i].rgbReserved = 0;
    }

    SetDIBColorTable(surface->dc, 0, 256, colors);

}

///////////////////////////////////////////////////////////////////////////////
// IDirectDrawSurface7-style methods used by the engine and demos

HRESULT T3D_SURFACE::GetDC(HDC *hdc)
{
    if (!hdc)
       return(E_POINTER);
    *hdc = dc;
    return(S_OK);
}

HRESULT T3D_SURFACE::ReleaseDC(HDC hdc)
{
    (void)hdc;
    GdiFlush();   // text must be in bits before anyone reads them
    return(S_OK);
}

HRESULT T3D_SURFACE::Blt(RECT *dest_rect, T3D_SURFACE *source, RECT *source_rect, DWORD flags, void *fx)
{
    (void)fx;
    T3D_Blit(this, dest_rect, source, source_rect, (flags & T3D_BLT_KEYSRC) != 0);
    return(S_OK);
}
