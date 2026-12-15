#define COBJMACROS 1
#include <windows.h>
#include <roapi.h>
#include <winstring.h>
#include <inspectable.h>
#include <windows.graphics.capture.h>
#include <windows.graphics.capture.interop.h>
#include <windows.graphics.directx.direct3d11.interop.h>
#include <windows.graphics.directx.direct3d11.h>
#include <d3d11.h>
#include <dxgi1_6.h>
#include <dwmapi.h>

typedef HRESULT (WINAPI *pRoGetActivationFactory)(HSTRING, REFIID, void**);
typedef HRESULT (WINAPI *pCreateDirect3D11DeviceFromDXGIDevice)(IDXGIDevice*, IInspectable**);

static void probe(void) {
    __x_ABI_CWindows_CGraphics_CCapture_CIGraphicsCaptureItem *item = NULL;
    __x_ABI_CWindows_CGraphics_CCapture_CIDirect3D11CaptureFramePool *pool = NULL;
    __x_ABI_CWindows_CGraphics_CCapture_CIGraphicsCaptureSession *sess = NULL;
    __x_ABI_CWindows_CGraphics_CCapture_CIDirect3D11CaptureFrame *frame = NULL;
    IGraphicsCaptureItemInterop *interop = NULL;
    __x_ABI_CWindows_CGraphics_CDirectX_CDirect3D11_CIDirect3DDevice *dev = NULL;
    HSTRING hs = NULL;
    (void)RoInitialize(RO_INIT_MULTITHREADED);
    (void)WindowsCreateString(L"x", 1, &hs);
    (void)RoGetActivationFactory(hs, &IID_IGraphicsCaptureItemInterop, (void**)&interop);
    if (interop) {
        (void)interop->lpVtbl->CreateForWindow(interop, NULL, &IID___x_ABI_CWindows_CGraphics_CCapture_CIGraphicsCaptureItem, (void**)&item);
    }
    if (item) {
        __x_ABI_CWindows_CGraphics_CSizeInt32 sz;
        __x_ABI_CWindows_CGraphics_CCapture_CIGraphicsCaptureItem_get_Size(item, &sz);
    }
    (void)__x_ABI_CWindows_CGraphics_CCapture_CIDirect3D11CaptureFramePoolStatics2;
    if (frame) {
        __x_ABI_CWindows_CGraphics_CDirectX_CDirect3D11_CIDirect3DSurface *surf = NULL;
        __x_ABI_CWindows_CFoundation_CTimeSpan ts;
        __x_ABI_CWindows_CGraphics_CSizeInt32 cs;
        __x_ABI_CWindows_CGraphics_CCapture_CIDirect3D11CaptureFrame_get_Surface(frame, &surf);
        __x_ABI_CWindows_CGraphics_CCapture_CIDirect3D11CaptureFrame_get_SystemRelativeTime(frame, &ts);
        (void)surf; (void)ts; (void)cs;
    }
    if (pool) {
        (void)__x_ABI_CWindows_CGraphics_CCapture_CIDirect3D11CaptureFramePool_TryGetNextFrame(pool, &frame);
        (void)__x_ABI_CWindows_CGraphics_CCapture_CIDirect3D11CaptureFramePool_CreateCaptureSession(pool, item, &sess);
    }
    if (sess) {
        __x_ABI_CWindows_CGraphics_CCapture_CIGraphicsCaptureSession2 *s2 = NULL;
        sess->lpVtbl->QueryInterface((IUnknown*)sess, &IID___x_ABI_CWindows_CGraphics_CCapture_CIGraphicsCaptureSession2, (void**)&s2);
        __x_ABI_CWindows_CGraphics_CCapture_CIGraphicsCaptureSession_StartCapture(sess);
    }
    (void)__x_ABI_CWindows_CGraphics_CCapture_CIDirect3D11CaptureFramePoolStatics_Create;
    (void)pRoGetActivationFactory;
    (void)pCreateDirect3D11DeviceFromDXGIDevice;
    (void)dev;
}
int main(void){ probe(); return 0; }
