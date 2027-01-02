// Stands in for SteamVR's openvr_api.dll in dev/test-recorder-loop.py, so that the recorder's real loops can run without a
// headset, SteamVR or the game. A "game" draws numbered pictures (test_pictures.hpp) at FAKE_GAME_FPS; the scene belongs to
// the process FAKE_GAME_PID, except from FAKE_PAUSE_FROM to FAKE_PAUSE_TO (ms), when a loading game would have lost it.
// FAKE_FORMAT: the mirror's DXGI format, 87 (BGRA) when absent; SteamVR also hands out 28 (RGBA), 29 and 91 (sRGB).
#include <windows.h>
#include <d3d11.h>
#include <wrl/client.h>
#include <openvr.h>
#include <chrono>
#include <utility>
#include <vector>
#include "test_pictures.hpp"
using namespace vr;  // the generated overrides name its types plainly
static int asked(const wchar_t* name) { wchar_t v[16]{}; return GetEnvironmentVariableW(name,v,16)?_wtoi(v):0; }
static double ms() { static const auto start=std::chrono::steady_clock::now(); return std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count(); }
constexpr int side=512;
static DXGI_FORMAT format() { const int f=asked(L"FAKE_FORMAT"); return f?DXGI_FORMAT(f):DXGI_FORMAT_B8G8R8A8_UNORM; }
static std::vector<unsigned char> pixels_of(int number) {
    auto p=numbered_pixels(number,side); if (format()==DXGI_FORMAT_R8G8B8A8_UNORM || format()==DXGI_FORMAT_R8G8B8A8_UNORM_SRGB) for (size_t i=0;i<p.size();i+=4) std::swap(p[i],p[i+2]);
    return p;
}
struct System : vr::IVRSystem {
#include <fake_system.inc>
    void GetDXGIOutputInfo(int32_t* adapter) override { *adapter=0; }
    void GetProjectionRaw(vr::EVREye,float* left,float* right,float* top,float* bottom) override { *left=*top=-1; *right=*bottom=1; }
    vr::HmdMatrix34_t GetEyeToHeadTransform(vr::EVREye) override { vr::HmdMatrix34_t m{}; m.m[0][0]=m.m[1][1]=m.m[2][2]=1; return m; }
} fake_system;
struct Compositor : vr::IVRCompositor {
    Microsoft::WRL::ComPtr<ID3D11Texture2D> eyes[2]; Microsoft::WRL::ComPtr<ID3D11DeviceContext> context; int shown=-1; double first=-1;
#include <fake_compositor.inc>
    uint32_t GetCurrentSceneFocusProcess() override {
        const double t=first<0?0:ms()-first; return t>asked(L"FAKE_PAUSE_FROM") && t<asked(L"FAKE_PAUSE_TO")?4:asked(L"FAKE_GAME_PID");
    }
    bool GetFrameTiming(vr::Compositor_FrameTiming* timing,uint32_t) override {
        if (first<0) first=ms();
        const int frame=int((ms()-first)*asked(L"FAKE_GAME_FPS")/1000); draw(frame);
        timing->m_nFrameIndex=1000+frame; timing->m_HmdPose.bPoseIsValid=true; auto& m=timing->m_HmdPose.mDeviceToAbsoluteTracking.m; m[0][0]=m[1][1]=m[2][2]=1; return true;
    }
    vr::EVRCompositorError GetMirrorTextureD3D11(vr::EVREye eye,void* resource,void** view) override {
        auto* device=static_cast<ID3D11Device*>(resource); device->GetImmediateContext(&context);
        D3D11_TEXTURE2D_DESC d{}; d.Width=d.Height=side; d.MipLevels=d.ArraySize=1; d.Format=format(); d.SampleDesc.Count=1; d.BindFlags=D3D11_BIND_SHADER_RESOURCE;
        const auto pixels=pixels_of(0); const D3D11_SUBRESOURCE_DATA data{pixels.data(),side*4,0};
        if (FAILED(device->CreateTexture2D(&d,&data,&eyes[eye]))) return vr::VRCompositorError_InvalidTexture;
        device->CreateShaderResourceView(eyes[eye].Get(),nullptr,reinterpret_cast<ID3D11ShaderResourceView**>(view)); return vr::VRCompositorError_None;
    }
    void ReleaseMirrorTextureD3D11(void* view) override { static_cast<ID3D11ShaderResourceView*>(view)->Release(); }
    void draw(int frame) {
        if (frame==shown) return; shown=frame; const auto pixels=pixels_of(frame%256);
        for (auto& eye:eyes) if (eye) context->UpdateSubresource(eye.Get(),0,nullptr,pixels.data(),side*4,0);
    }
} fake_compositor;
extern "C" {
    __declspec(dllexport) void __cdecl WuWaFakeOpenVR() {}  // the recorder does not look for SteamVR's processes then
    __declspec(dllexport) uint32_t __cdecl VR_InitInternal2(vr::EVRInitError* error,vr::EVRApplicationType,const char*) { *error=vr::VRInitError_None; return 1; }
    __declspec(dllexport) void* __cdecl VR_GetGenericInterface(const char* name,vr::EVRInitError* error) {
        *error=vr::VRInitError_None;
        if (!strcmp(name,vr::IVRSystem_Version)) return static_cast<vr::IVRSystem*>(&fake_system);
        if (!strcmp(name,vr::IVRCompositor_Version)) return static_cast<vr::IVRCompositor*>(&fake_compositor);
        *error=vr::VRInitError_Init_InterfaceNotFound; return nullptr;
    }
    __declspec(dllexport) void __cdecl VR_ShutdownInternal() { fake_compositor.eyes[0].Reset(); fake_compositor.eyes[1].Reset(); fake_compositor.context.Reset(); }
}
