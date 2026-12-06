// T3D_PRESENT.CPP - replaces DirectDraw's primary surface and Flip().
// Under DirectX 7 the engine drew into locked DirectDraw surfaces, in 8, 16 or
// 32-bit display modes, and flipped them. A Direct3D 12 swap chain can't be
// locked and only takes 32-bit (or wider) formats, so the engine still renders
// in software, but into its own memory; each frame is then converted to 32-bit
// and copied to the window. GDI is used if Direct3D 12 is unavailable.

#define WIN32_LEAN_AND_MEAN

#include <windows.h>
#include <d3d12.h>
#include <dxgi1_4.h>
#include <stdlib.h>
#include <string.h>

#include "t3d_present.h"

#pragma comment(lib, "d3d12.lib")
#pragma comment(lib, "dxgi.lib")
#pragma comment(lib, "gdi32.lib")
#pragma comment(lib, "user32.lib")

#define FRAME_COUNT 2   // double buffering

///////////////////////////////////////////////////////////////////////////////
// state

static HWND   g_hwnd;
static int    g_width, g_height, g_bpp;
static int    g_use_d3d12;

// Direct3D 12 objects
static IDXGIFactory4             *g_factory;
static ID3D12Device              *g_device;
static ID3D12CommandQueue        *g_queue;
static IDXGISwapChain3           *g_swapchain;
static ID3D12Resource            *g_backbuffer[FRAME_COUNT];
static ID3D12CommandAllocator    *g_allocator[FRAME_COUNT];
static ID3D12GraphicsCommandList *g_list;
static ID3D12Resource            *g_upload[FRAME_COUNT];      // the converted frames
static UINT8                     *g_upload_ptr[FRAME_COUNT];
static UINT                       g_row_pitch;
static ID3D12Fence               *g_fence;
static UINT64                     g_fence_value[FRAME_COUNT];
static UINT64                     g_fence_counter;
static HANDLE                     g_fence_event;

// colour conversion tables
static UINT32  g_lut16[65536];   // 5.6.5 -> 0xFFRRGGBB
static UINT32  g_lut8[256];      // palette index -> 0xFFRRGGBB

// GDI fallback
static UINT32 *g_gdi_frame;

///////////////////////////////////////////////////////////////////////////////

static void Log(const char *text)
{
    OutputDebugStringA("T3D_PRESENT: ");
    OutputDebugStringA(text);
    OutputDebugStringA("\n");
}

// replaces DirectDraw's SetDisplayMode: fullscreen is a borderless window,
// so the display mode never changes
static void Make_Borderless_Fullscreen(HWND hwnd)
{
    MONITORINFO mi = {};
    mi.cbSize = sizeof(mi);
    GetMonitorInfo(MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST), &mi);

    SetWindowLongPtr(hwnd, GWL_STYLE, WS_POPUP | WS_VISIBLE);
    SetWindowPos(hwnd, HWND_TOP,
                 mi.rcMonitor.left, mi.rcMonitor.top,
                 mi.rcMonitor.right - mi.rcMonitor.left,
                 mi.rcMonitor.bottom - mi.rcMonitor.top,
                 SWP_FRAMECHANGED | SWP_SHOWWINDOW);
}

template <class T> static void Safe_Release(T *&p)
{
    if (p){
       p->Release();
       p = NULL;
    }
}

///////////////////////////////////////////////////////////////////////////////
// colour conversion

static void Build_LUT16(void)
{
    for (UINT v = 0; v < 65536; v++){
        UINT r = (v >> 11) & 31;
        UINT g = (v >> 5)  & 63;
        UINT b =  v        & 31;

        // widen to 8 bits so white stays 255
        r = (r << 3) | (r >> 2);
        g = (g << 2) | (g >> 4);
        b = (b << 3) | (b >> 2);

        g_lut16[v] = 0xFF000000u | (r << 16) | (g << 8) | b;
    }
}

static void Build_LUT8(const PALETTEENTRY *palette)
{
    // rebuilt every frame so palette animation works
    for (int i = 0; i < 256; i++)
        g_lut8[i] = 0xFF000000u | (palette[i].peRed << 16) | (palette[i].peGreen << 8) | palette[i].peBlue;
}

// converts the engine's 8, 16 or 32-bit frame to 32-bit BGRA
static void Convert_Frame(UINT8 *dest, UINT dest_pitch, const void *pixels, int pitch,
                          const PALETTEENTRY *palette)
{
    const UINT8 *src = (const UINT8 *)pixels;

    if (g_bpp == 8 && palette)
       Build_LUT8(palette);

    for (int y = 0; y < g_height; y++){
        UINT32      *d = (UINT32 *)(dest + (size_t)y * dest_pitch);
        const UINT8 *s = src + (size_t)y * pitch;

        if (g_bpp == 8){
           for (int x = 0; x < g_width; x++)
               d[x] = g_lut8[s[x]];
        }
        else
        if (g_bpp == 16){
           const UINT16 *s16 = (const UINT16 *)s;
           for (int x = 0; x < g_width; x++)
               d[x] = g_lut16[s16[x]];
        }
        else
           memcpy(d, s, (size_t)g_width * 4);   // already 0xAARRGGBB = BGRA in memory
    }

}

///////////////////////////////////////////////////////////////////////////////
// Direct3D 12 setup and teardown

static void Wait_For_Fence(UINT64 value)
{
    if (g_fence->GetCompletedValue() < value){
       g_fence->SetEventOnCompletion(value, g_fence_event);
       WaitForSingleObject(g_fence_event, INFINITE);
    }
}

static void Shutdown_D3D12(void)
{
    if (g_queue && g_fence && g_fence_event){
       g_queue->Signal(g_fence, ++g_fence_counter);
       Wait_For_Fence(g_fence_counter);
    }

    for (int i = 0; i < FRAME_COUNT; i++){
        Safe_Release(g_upload[i]);
        g_upload_ptr[i] = NULL;
        Safe_Release(g_allocator[i]);
        Safe_Release(g_backbuffer[i]);
        g_fence_value[i] = 0;
    }

    Safe_Release(g_list);
    Safe_Release(g_fence);
    Safe_Release(g_swapchain);
    Safe_Release(g_queue);
    Safe_Release(g_device);
    Safe_Release(g_factory);

    if (g_fence_event){
       CloseHandle(g_fence_event);
       g_fence_event = NULL;
    }

    g_fence_counter = 0;

}

// returns 0 if Direct3D 12 can't be used; Present_Init then falls back to GDI
static int Init_D3D12(void)
{
    UINT factory_flags = 0;

    #if defined(_DEBUG)
    // debug layer (needs the Windows optional feature "Graphics Tools")
    ID3D12Debug *debug = NULL;
    if (SUCCEEDED(D3D12GetDebugInterface(IID_PPV_ARGS(&debug)))){
       debug->EnableDebugLayer();
       debug->Release();
       factory_flags |= DXGI_CREATE_FACTORY_DEBUG;
    }
    #endif

    if (FAILED(CreateDXGIFactory2(factory_flags, IID_PPV_ARGS(&g_factory)))){
       Log("CreateDXGIFactory2 failed");
       return(0);
    }

    // first hardware GPU, otherwise WARP (software)
    IDXGIAdapter1 *adapter = NULL;
    for (UINT i = 0; g_factory->EnumAdapters1(i, &adapter) != DXGI_ERROR_NOT_FOUND; i++){
        DXGI_ADAPTER_DESC1 desc;
        adapter->GetDesc1(&desc);

        if (!(desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) &&
            SUCCEEDED(D3D12CreateDevice(adapter, D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&g_device)))){
           adapter->Release();
           break;
        }

        adapter->Release();
        adapter = NULL;
    }

    if (!g_device){
       IDXGIAdapter *warp = NULL;
       if (SUCCEEDED(g_factory->EnumWarpAdapter(IID_PPV_ARGS(&warp)))){
          D3D12CreateDevice(warp, D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&g_device));
          warp->Release();
       }
    }

    if (!g_device){
       Log("no Direct3D 12 device (GPU or WARP)");
       return(0);
    }

    D3D12_COMMAND_QUEUE_DESC queue_desc = {};
    queue_desc.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
    if (FAILED(g_device->CreateCommandQueue(&queue_desc, IID_PPV_ARGS(&g_queue))))
       return(0);

    // the swap chain replaces DirectDraw's primary surface and back buffer;
    // it has the game's resolution and is stretched to the window
    DXGI_SWAP_CHAIN_DESC1 sc_desc = {};
    sc_desc.Width              = (UINT)g_width;
    sc_desc.Height             = (UINT)g_height;
    sc_desc.Format             = DXGI_FORMAT_B8G8R8A8_UNORM;   // the engine's 32-bit format
    sc_desc.SampleDesc.Count   = 1;
    sc_desc.BufferUsage        = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    sc_desc.BufferCount        = FRAME_COUNT;
    sc_desc.Scaling            = DXGI_SCALING_STRETCH;
    sc_desc.SwapEffect         = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    sc_desc.AlphaMode          = DXGI_ALPHA_MODE_UNSPECIFIED;

    IDXGISwapChain1 *swapchain1 = NULL;
    if (FAILED(g_factory->CreateSwapChainForHwnd(g_queue, g_hwnd, &sc_desc, NULL, NULL, &swapchain1))){
       Log("CreateSwapChainForHwnd failed");
       return(0);
    }

    HRESULT hr = swapchain1->QueryInterface(IID_PPV_ARGS(&g_swapchain));
    swapchain1->Release();
    if (FAILED(hr))
       return(0);

    // no exclusive fullscreen on Alt+Enter
    g_factory->MakeWindowAssociation(g_hwnd, DXGI_MWA_NO_ALT_ENTER);

    for (UINT i = 0; i < FRAME_COUNT; i++){
        if (FAILED(g_swapchain->GetBuffer(i, IID_PPV_ARGS(&g_backbuffer[i]))))
           return(0);
        if (FAILED(g_device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT,
                                                    IID_PPV_ARGS(&g_allocator[i]))))
           return(0);
    }

    if (FAILED(g_device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, g_allocator[0], NULL,
                                           IID_PPV_ARGS(&g_list))))
       return(0);
    g_list->Close();

    // upload buffers for the converted frames
    g_row_pitch = ((UINT)g_width * 4 + D3D12_TEXTURE_DATA_PITCH_ALIGNMENT - 1) &
                  ~(UINT)(D3D12_TEXTURE_DATA_PITCH_ALIGNMENT - 1);

    D3D12_HEAP_PROPERTIES heap = {};
    heap.Type = D3D12_HEAP_TYPE_UPLOAD;

    D3D12_RESOURCE_DESC buf = {};
    buf.Dimension        = D3D12_RESOURCE_DIMENSION_BUFFER;
    buf.Width            = (UINT64)g_row_pitch * (UINT64)g_height;
    buf.Height           = 1;
    buf.DepthOrArraySize = 1;
    buf.MipLevels        = 1;
    buf.Format           = DXGI_FORMAT_UNKNOWN;
    buf.SampleDesc.Count = 1;
    buf.Layout           = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;

    for (UINT i = 0; i < FRAME_COUNT; i++){
        if (FAILED(g_device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &buf,
                                                     D3D12_RESOURCE_STATE_GENERIC_READ, NULL,
                                                     IID_PPV_ARGS(&g_upload[i]))))
           return(0);

        D3D12_RANGE no_read = { 0, 0 };
        if (FAILED(g_upload[i]->Map(0, &no_read, (void **)&g_upload_ptr[i])))
           return(0);
    }

    if (FAILED(g_device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&g_fence))))
       return(0);

    g_fence_event = CreateEvent(NULL, FALSE, FALSE, NULL);
    if (!g_fence_event)
       return(0);

    return(1);

}

///////////////////////////////////////////////////////////////////////////////
// one frame

static int Frame_D3D12(const void *pixels, int pitch, const PALETTEENTRY *palette)
{
    UINT i = g_swapchain->GetCurrentBackBufferIndex();
    Wait_For_Fence(g_fence_value[i]);

    // convert the frame and copy it into the swap chain's back buffer
    Convert_Frame(g_upload_ptr[i], g_row_pitch, pixels, pitch, palette);

    g_allocator[i]->Reset();
    g_list->Reset(g_allocator[i], NULL);

    D3D12_RESOURCE_BARRIER barrier = {};
    barrier.Type                   = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    barrier.Transition.pResource   = g_backbuffer[i];
    barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_PRESENT;
    barrier.Transition.StateAfter  = D3D12_RESOURCE_STATE_COPY_DEST;
    g_list->ResourceBarrier(1, &barrier);

    D3D12_TEXTURE_COPY_LOCATION dst = {};
    dst.pResource        = g_backbuffer[i];
    dst.Type             = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    dst.SubresourceIndex = 0;

    D3D12_TEXTURE_COPY_LOCATION src = {};
    src.pResource                          = g_upload[i];
    src.Type                               = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
    src.PlacedFootprint.Offset             = 0;
    src.PlacedFootprint.Footprint.Format   = DXGI_FORMAT_B8G8R8A8_UNORM;
    src.PlacedFootprint.Footprint.Width    = (UINT)g_width;
    src.PlacedFootprint.Footprint.Height   = (UINT)g_height;
    src.PlacedFootprint.Footprint.Depth    = 1;
    src.PlacedFootprint.Footprint.RowPitch = g_row_pitch;

    g_list->CopyTextureRegion(&dst, 0, 0, 0, &src, NULL);

    barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_DEST;
    barrier.Transition.StateAfter  = D3D12_RESOURCE_STATE_PRESENT;
    g_list->ResourceBarrier(1, &barrier);

    g_list->Close();

    ID3D12CommandList *lists[] = { g_list };
    g_queue->ExecuteCommandLists(1, lists);

    HRESULT hr = g_swapchain->Present(1, 0);   // waits for vsync, like DirectDraw's Flip()

    g_queue->Signal(g_fence, ++g_fence_counter);
    g_fence_value[i] = g_fence_counter;

    if (hr == DXGI_ERROR_DEVICE_REMOVED || hr == DXGI_ERROR_DEVICE_RESET){
       // device lost: recreate, or fall back to GDI
       Log("device removed, recreating");
       Shutdown_D3D12();
       if (!Init_D3D12()){
          Shutdown_D3D12();
          g_use_d3d12 = 0;
          g_gdi_frame = (UINT32 *)malloc((size_t)g_width * g_height * 4);
       }
       return(0);
    }

    return(SUCCEEDED(hr) ? 1 : 0);

}

static int Frame_GDI(const void *pixels, int pitch, const PALETTEENTRY *palette)
{
    if (!g_gdi_frame)
       return(0);

    Convert_Frame((UINT8 *)g_gdi_frame, (UINT)g_width * 4, pixels, pitch, palette);

    BITMAPINFO info = {};
    info.bmiHeader.biSize        = sizeof(BITMAPINFOHEADER);
    info.bmiHeader.biWidth       = g_width;
    info.bmiHeader.biHeight      = -g_height;   // top-down
    info.bmiHeader.biPlanes      = 1;
    info.bmiHeader.biBitCount    = 32;
    info.bmiHeader.biCompression = BI_RGB;

    RECT client;
    GetClientRect(g_hwnd, &client);

    HDC hdc = GetDC(g_hwnd);
    StretchDIBits(hdc, 0, 0, client.right, client.bottom, 0, 0, g_width, g_height,
                  g_gdi_frame, &info, DIB_RGB_COLORS, SRCCOPY);
    ReleaseDC(g_hwnd, hdc);

    return(1);

}

///////////////////////////////////////////////////////////////////////////////
// public functions

int Present_Init(HWND hwnd, int width, int height, int bpp, int windowed)
{
    Present_Shutdown();

    if (!hwnd || width <= 0 || height <= 0 || (bpp != 8 && bpp != 16 && bpp != 32))
       return(0);

    if (!windowed)
       Make_Borderless_Fullscreen(hwnd);

    g_hwnd   = hwnd;
    g_width  = width;
    g_height = height;
    g_bpp    = bpp;

    Build_LUT16();

    g_use_d3d12 = Init_D3D12();

    if (!g_use_d3d12){
       Log("Direct3D 12 not available, using GDI instead");
       Shutdown_D3D12();
       g_gdi_frame = (UINT32 *)malloc((size_t)width * height * 4);
       if (!g_gdi_frame)
          return(0);
    }

    return(1);

}

int Present_Frame(const void *pixels, int pitch, const PALETTEENTRY *palette)
{
    if (!pixels || !g_hwnd)
       return(0);

    // minimised: skip the frame and sleep, so the game loop doesn't spin
    if (IsIconic(g_hwnd)){
       Sleep(10);
       return(1);
    }

    if (g_use_d3d12)
       return(Frame_D3D12(pixels, pitch, palette));

    return(Frame_GDI(pixels, pitch, palette));

}

void Present_Shutdown(void)
{
    Shutdown_D3D12();

    if (g_gdi_frame){
       free(g_gdi_frame);
       g_gdi_frame = NULL;
    }

    g_use_d3d12 = 0;
    g_hwnd      = NULL;

}

int Present_Using_D3D12(void)
{
    return(g_use_d3d12);
}
