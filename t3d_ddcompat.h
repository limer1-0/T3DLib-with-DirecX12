// T3D_DDCOMPAT.H - lets the original DirectDraw-based code compile without ddraw.h
//
// Include this (through t3dlib1.h) instead of <ddraw.h>. Never include both
// in the same .cpp file to avoid defining LPDIRECTDRAWSURFACE7 twice.

#pragma once

#include "t3d_surface.h"

typedef T3D_SURFACE *LPDIRECTDRAWSURFACE7;
typedef RECT *LPDIRECTDRAWCLIPPER;

// constants for the demos(same values as in ddraw.h)
#define DDSCAPS_SYSTEMMEMORY   0x00000800   
#define DDSCAPS_VIDEOMEMORY    0x00004000  
#define DDBLT_WAIT             0x01000000  
#define DDBLT_KEYSRC           T3D_BLT_KEYSRC
