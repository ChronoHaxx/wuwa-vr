#pragma once
// The recorded picture stays on the graphics card (4.0.1). Until then every picture was copied to main memory
// (33 MB at 2048 px per eye), converted there and sent back to the card's encoder, 30 times a second: 6.2 ms of the
// card per picture, about 18 % of the game's frame rate (measured beside the running game, 30 Dec 2026).
//
// Here the finished RGB picture is turned into NV12, the encoder's own format, by two draws on the card, in one of a few
// textures that Media Foundation passes to the encoder. The colours are the ones the old path gives: BT.709, limited
// range, colour averaged over 2x2 pixels, and no colour label in the file.
//
// An encoder can let go of a texture before it has read it (seen on an NVIDIA card, 30 Dec 2026): the next picture drawn
// into it then showed up in an earlier place of the video. So a texture is used again only when the encoder has
// finished its picture (the sink writer counts them), and nobody here holds it. Media Foundation's own pool
// (IMFVideoSampleAllocatorEx) goes by the letting go, and blocks for a long moment when it is empty.
//
// A card or driver that cannot do this must not cost a recording. card_trial() in record.cpp tries the whole way first,
// in a process of its own, with known pictures through the encoder and back; if anything differs, the recorder uses the
// old path.
#include <windows.h>
#include <d3d10.h>
#include <d3d11.h>
#include <d3dcompiler.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfobjects.h>
#include <mfreadwrite.h>
#include <wrl/client.h>
#include <deque>
#include <functional>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

struct CardPicture {
    template<class T> using Ptr=Microsoft::WRL::ComPtr<T>;
    // Textures at most; one is 12.6 MB at 4096x2048, on a card the game may have filled. Made as needed: a recording at
    // the usual pace needs four or five. Ten until 1 Jan 2027: the pool grew just when the card was full and slow, which
    // made it fuller. A picture that finds no room is left out, and the one before it stays up (Encoder::push).
    static constexpr size_t first_pictures=3, most_pictures=6;
    // One NV12 picture on the card and its two planes as draw targets. Whoever needs its content holds it.
    struct Surface { Ptr<ID3D11Texture2D> texture; Ptr<ID3D11RenderTargetView> plane[2]; };
    using Held=std::shared_ptr<Surface>;
    Ptr<IMFDXGIDeviceManager> manager;
    UINT width{},height{}; uint64_t waited{};  // waited: pictures that found every texture in use at first
    // How many of the pictures given to the encoder it has finished, and a time before which it is done with all of them
    // (an encoder that drops a picture never counts it).
    struct Finished { uint64_t pictures{}; LONGLONG before{}; };
    std::function<Finished()> finished;

    static void check(HRESULT value,const char* what) {
        if (FAILED(value)) throw std::runtime_error(std::string(what)+": HRESULT "+std::to_string(value));
    }
    // The encoder works on this device from threads of its own.
    static HRESULT make_device(IDXGIAdapter* adapter,ID3D11Device** device,ID3D11DeviceContext** context) {
        const auto type=adapter?D3D_DRIVER_TYPE_UNKNOWN:D3D_DRIVER_TYPE_HARDWARE;
        const HRESULT made=D3D11CreateDevice(adapter,type,nullptr,D3D11_CREATE_DEVICE_VIDEO_SUPPORT,nullptr,0,D3D11_SDK_VERSION,device,nullptr,context);
        if (FAILED(made)) return made;
        Ptr<ID3D10Multithread> guard;
        if (SUCCEEDED((*context)->QueryInterface(IID_PPV_ARGS(&guard)))) guard->SetMultithreadProtected(TRUE);
        return made;
    }
    void open(ID3D11Device* d,UINT w,UINT h) {
        device=d; width=w; height=h; device->GetImmediateContext(&context);
        wchar_t full[32]{}; opened=GetTickCount64();
        if (GetEnvironmentVariableW(L"WUWA_RECORDER_TEST_FULL",full,32)) swscanf_s(full,L"%llu-%llu",&full_from,&full_to);
        check(context.As(&guard),"No multithread guard");
        check(MFCreateDXGIDeviceManager(&token,&manager),"No device manager");
        check(manager->ResetDevice(device.Get(),token),"Device manager refused the device");
        constexpr char shader[]=R"(
struct V { float4 p:SV_Position; float2 uv:TEXCOORD0; };
V vert(uint id:SV_VertexID) { V v; v.uv=float2((id<<1)&2,id&2); v.p=float4(v.uv*float2(2,-2)+float2(-1,1),0,1); return v; }
Texture2D picture:register(t0); SamplerState smp:register(s0);
static const float3 luma=float3(0.2126,0.7152,0.0722);
float bright(V v):SV_Target { return (dot(picture.Load(int3(v.p.xy,0)).rgb,luma)*219+16)/255; }
// One sample in the middle of four pixels is their average.
float2 colour(V v):SV_Target {
    float3 c=picture.SampleLevel(smp,v.uv,0).rgb; float y=dot(c,luma);
    return float2((c.b-y)/1.8556,(c.r-y)/1.5748)*(224.0/255)+128.0/255;
}
)";
        Ptr<ID3DBlob> v,y,c,error;
        check(D3DCompile(shader,sizeof(shader),nullptr,nullptr,nullptr,"vert","vs_5_0",D3DCOMPILE_OPTIMIZATION_LEVEL3,0,&v,&error),"Vertex shader");
        check(D3DCompile(shader,sizeof(shader),nullptr,nullptr,nullptr,"bright","ps_5_0",D3DCOMPILE_OPTIMIZATION_LEVEL3,0,&y,&error),"Brightness shader");
        check(D3DCompile(shader,sizeof(shader),nullptr,nullptr,nullptr,"colour","ps_5_0",D3DCOMPILE_OPTIMIZATION_LEVEL3,0,&c,&error),"Colour shader");
        check(device->CreateVertexShader(v->GetBufferPointer(),v->GetBufferSize(),nullptr,&vs),"Vertex shader");
        check(device->CreatePixelShader(y->GetBufferPointer(),y->GetBufferSize(),nullptr,&bright),"Brightness shader");
        check(device->CreatePixelShader(c->GetBufferPointer(),c->GetBufferSize(),nullptr,&colour),"Colour shader");
        D3D11_SAMPLER_DESC s{}; s.Filter=D3D11_FILTER_MIN_MAG_MIP_LINEAR; s.MaxLOD=D3D11_FLOAT32_MAX;
        s.AddressU=s.AddressV=s.AddressW=D3D11_TEXTURE_ADDRESS_CLAMP; check(device->CreateSamplerState(&s,&sampler),"Sampler");
        while (all.size()<first_pictures) { auto made=another(); if (!made) throw std::runtime_error("No memory for pictures on the graphics card"); all.push_back(made); }
    }
    // The picture in the encoder's format; empty when no texture came free within patience_ms.
    Held make(ID3D11ShaderResourceView* rgb,DWORD patience_ms) {
        auto to=vacant(patience_ms); if (!to) return nullptr;
        guard->Enter();  // the encoder shares this context
        context->IASetInputLayout(nullptr); context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        context->VSSetShader(vs.Get(),nullptr,0); auto* smp=sampler.Get(); context->PSSetSamplers(0,1,&smp);
        for (int plane=0;plane<2;++plane) {
            const D3D11_VIEWPORT vp{0,0,float(plane?width/2:width),float(plane?height/2:height),0,1}; context->RSSetViewports(1,&vp);
            auto* target=to->plane[plane].Get(); context->OMSetRenderTargets(1,&target,nullptr);
            context->PSSetShader(plane?colour.Get():bright.Get(),nullptr,0); context->PSSetShaderResources(0,1,&rgb); context->Draw(3,0);
        }
        ID3D11ShaderResourceView* none{}; context->PSSetShaderResources(0,1,&none); context->OMSetRenderTargets(0,nullptr,nullptr);
        context->Flush(); guard->Leave(); return to;
    }
    // The same picture once more, for a place in the video that no new picture fills: a copy, because not every encoder
    // may like the same texture twice at a time.
    Held again(const Held& picture,DWORD patience_ms) {
        auto to=vacant(patience_ms); if (!to) return nullptr;
        guard->Enter(); context->CopyResource(to->texture.Get(),picture->texture.Get()); context->Flush(); guard->Leave(); return to;
    }
    // The picture as Media Foundation takes it. Call given() once it has been written.
    Ptr<IMFSample> sample(const Held& picture,LONGLONG time,LONGLONG duration) const {
        Ptr<IMFMediaBuffer> buffer; check(MFCreateDXGISurfaceBuffer(__uuidof(ID3D11Texture2D),picture->texture.Get(),0,FALSE,&buffer),"Picture buffer");
        Ptr<IMF2DBuffer> flat; DWORD length{}; check(buffer.As(&flat),"Picture buffer"); check(flat->GetContiguousLength(&length),"Picture buffer"); check(buffer->SetCurrentLength(length),"Picture buffer");
        Ptr<IMFSample> made; check(MFCreateSample(&made),"Picture sample"); check(made->AddBuffer(buffer.Get()),"Picture sample");
        check(made->SetSampleTime(time),"Picture time"); check(made->SetSampleDuration(duration),"Picture time"); return made;
    }
    void given(const Held& picture,LONGLONG time) { reading.push_back({picture,time}); }
private:
    Ptr<ID3D11Device> device; Ptr<ID3D11DeviceContext> context; Ptr<ID3D10Multithread> guard; UINT token{};
    Ptr<ID3D11VertexShader> vs; Ptr<ID3D11PixelShader> bright,colour; Ptr<ID3D11SamplerState> sampler;
    unsigned long long opened{},full_from{},full_to{};
    std::vector<Held> all; struct Given { Held picture; LONGLONG time; }; std::deque<Given> reading; uint64_t taken_back{};
    // Empty when the card has no memory left for it.
    Held another() {
        auto made=std::make_shared<Surface>(); D3D11_TEXTURE2D_DESC d{}; d.Width=width; d.Height=height; d.MipLevels=d.ArraySize=1;
        d.Format=DXGI_FORMAT_NV12; d.SampleDesc.Count=1; d.BindFlags=D3D11_BIND_RENDER_TARGET;
        const HRESULT got=device->CreateTexture2D(&d,nullptr,&made->texture); if (got==E_OUTOFMEMORY) return nullptr; check(got,"Encoder texture");
        for (int plane=0;plane<2;++plane) {
            D3D11_RENDER_TARGET_VIEW_DESC r{}; r.ViewDimension=D3D11_RTV_DIMENSION_TEXTURE2D; r.Format=plane?DXGI_FORMAT_R8G8_UNORM:DXGI_FORMAT_R8_UNORM;
            check(device->CreateRenderTargetView(made->texture.Get(),&r,&made->plane[plane]),"Encoder texture as a draw target");
        }
        return made;
    }
    Held vacant(DWORD patience_ms) {
        // A driver reset does not show in draws and copies: ask, so that the recording ends instead of filling with nothing.
        check(device->GetDeviceRemovedReason(),"The graphics card was reset");
        const auto since=GetTickCount64();
        if (since-opened>=full_from && since-opened<full_to) { ++waited; Sleep(patience_ms); return nullptr; }  // self-test: a card too busy
        for (bool first=true;;first=false) {
            // One more than the finished ones stays, for encoders that finish pictures out of order.
            const auto done=finished?finished():Finished{};
            for (;!reading.empty() && (taken_back+1<done.pictures || reading.front().time<done.before);++taken_back) reading.pop_front();
            for (const auto& s:all) if (s.use_count()==1) return s;
            if (all.size()<most_pictures) if (auto made=another()) { all.push_back(made); return made; }
            if (first) ++waited;
            if (GetTickCount64()-since>=patience_ms) return nullptr;
            Sleep(1);
        }
    }
};
