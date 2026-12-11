#pragma once
#define NOMINMAX
#include <windows.h>
#include "memory_profile.hpp"
#include <d3d11.h>
#include <d3d10.h>
#include <d3dcompiler.h>
#include <mfapi.h>
#include <mfmediaengine.h>
#include <mfidl.h>
#include <shlwapi.h>
#include <wrl/client.h>
#include <atomic>
#include <algorithm>
#include <cmath>
#include <stdexcept>
#include <string>

using Microsoft::WRL::ComPtr;

inline void check(HRESULT hr) {
    if (FAILED(hr)) throw std::runtime_error("Windows media/graphics error 0x" +
        std::to_string(static_cast<unsigned long>(hr)));
}

class MediaEvents final : public IMFMediaEngineNotify {
    std::atomic<ULONG> refs_{1};
public:
    std::atomic<bool> failed{false};
    STDMETHODIMP QueryInterface(REFIID id, void** out) override {
        if (!out) return E_POINTER;
        *out = nullptr;
        if (id != IID_IUnknown && id != __uuidof(IMFMediaEngineNotify)) return E_NOINTERFACE;
        *out = static_cast<IMFMediaEngineNotify*>(this);
        AddRef();
        return S_OK;
    }
    STDMETHODIMP_(ULONG) AddRef() override { return ++refs_; }
    STDMETHODIMP_(ULONG) Release() override {
        auto n = --refs_;
        if (!n) delete this;
        return n;
    }
    STDMETHODIMP EventNotify(DWORD event, DWORD_PTR, DWORD) override {
        if (event == MF_MEDIA_ENGINE_EVENT_ERROR) failed = true;
        return S_OK;
    }
};

class Player {
    ComPtr<ID3D11Device> device_;
    ComPtr<ID3D11DeviceContext> context_;
    ComPtr<IDXGISwapChain> swap_;
    ComPtr<ID3D11RenderTargetView> target_;
    ComPtr<ID3D11Texture2D> frame_;
    ComPtr<ID3D11ShaderResourceView> view_;
    ComPtr<ID3D11Texture2D> firstFrame_;
    ComPtr<ID3D11ShaderResourceView> firstView_;
    bool paused_ = false;
    double lastTime_{};
    int64_t loops_{};
    ComPtr<ID3D11VertexShader> vertex_;
    ComPtr<ID3D11PixelShader> pixel_;
    ComPtr<ID3D11SamplerState> sampler_;
    ComPtr<ID3D11Buffer> constants_;
    ComPtr<IMFDXGIDeviceManager> manager_;
    ComPtr<IMFMediaEngine> engine_;
    ComPtr<MediaEvents> events_;
    bool started_ = false;
    UINT width_ = 0, height_ = 0, tw_ = 0, th_ = 0;

    static ComPtr<ID3DBlob> compile(const char* code, const char* entry, const char* profile) {
        ComPtr<ID3DBlob> result;
        check(D3DCompile(code, strlen(code), nullptr, nullptr, nullptr, entry, profile,
            D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &result, nullptr));
        return result;
    }

    void setup(HWND hwnd) {
        RECT r{};
        GetClientRect(hwnd, &r);
        width_ = static_cast<UINT>(std::max(1L, r.right));
        height_ = static_cast<UINT>(std::max(1L, r.bottom));
        DXGI_SWAP_CHAIN_DESC sd{};
        sd.BufferDesc.Width = width_;
        sd.BufferDesc.Height = height_;
        sd.BufferDesc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        sd.SampleDesc.Count = 1;
        sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        sd.BufferCount = 2;
        sd.OutputWindow = hwnd;
        sd.Windowed = TRUE;
        sd.SwapEffect = DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;
        check(D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr,
            D3D11_CREATE_DEVICE_VIDEO_SUPPORT | D3D11_CREATE_DEVICE_BGRA_SUPPORT,
            nullptr, 0, D3D11_SDK_VERSION, &sd, &swap_, &device_, nullptr, &context_));
        memory_profile::stage("d3d11_device_and_swap_chain");
        ComPtr<ID3D10Multithread> threading;
        if (SUCCEEDED(device_.As(&threading))) threading->SetMultithreadProtected(TRUE);
        ComPtr<ID3D11Texture2D> back;
        check(swap_->GetBuffer(0, IID_PPV_ARGS(&back)));
        check(device_->CreateRenderTargetView(back.Get(), nullptr, &target_));
        static constexpr char shader[] = R"(
Texture2D image : register(t0);
Texture2D firstImage : register(t1);
SamplerState linearSampler : register(s0);
cbuffer Settings : register(b0) { float2 crop; uint rotation; float blend; float2 texel; float sharpness; float unused; };
struct Vertex { float4 position : SV_POSITION; float2 uv : TEXCOORD0; };
Vertex vs(uint id : SV_VertexID) {
    Vertex v;
    v.uv = float2((id << 1) & 2, id & 2);
    v.position = float4(v.uv * float2(2,-2) + float2(-1,1), 0, 1);
    return v;
}
float4 ps(Vertex v) : SV_TARGET {
    float2 uv = (v.uv - .5) * crop + .5;
    if (rotation == 1) uv = float2(uv.y, 1-uv.x);
    else if (rotation == 2) uv = 1-uv;
    else if (rotation == 3) uv = float2(1-uv.y, uv.x);
    float3 center = image.Sample(linearSampler, uv).rgb;
    float3 average = (image.Sample(linearSampler, uv + float2(texel.x,0)).rgb
                    + image.Sample(linearSampler, uv - float2(texel.x,0)).rgb
                    + image.Sample(linearSampler, uv + float2(0,texel.y)).rgb
                    + image.Sample(linearSampler, uv - float2(0,texel.y)).rgb) * .25;
    float3 detail = clamp(center - average, -.12, .12);
    return float4(lerp(saturate(center + sharpness * detail), firstImage.Sample(linearSampler, uv).rgb, blend), 1);
}
)";
        auto vs = compile(shader, "vs", "vs_4_0");
        auto ps = compile(shader, "ps", "ps_4_0");
        check(device_->CreateVertexShader(vs->GetBufferPointer(), vs->GetBufferSize(), nullptr, &vertex_));
        check(device_->CreatePixelShader(ps->GetBufferPointer(), ps->GetBufferSize(), nullptr, &pixel_));
        D3D11_SAMPLER_DESC sampler{};
        sampler.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
        sampler.AddressU = sampler.AddressV = sampler.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
        sampler.ComparisonFunc = D3D11_COMPARISON_NEVER;
        sampler.MaxLOD = D3D11_FLOAT32_MAX;
        check(device_->CreateSamplerState(&sampler, &sampler_));
        D3D11_BUFFER_DESC cb{};
        cb.ByteWidth = 32;
        cb.Usage = D3D11_USAGE_DEFAULT;
        cb.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        check(device_->CreateBuffer(&cb, nullptr, &constants_));
    }

    void texture() {
        DWORD w = 0, h = 0;
        check(engine_->GetNativeVideoSize(&w, &h));
        if (!w || !h) return;
        const double scale = std::min(1.0, 3840.0 / std::max(w, h));
        tw_ = std::max(1u, static_cast<UINT>(w * scale));
        th_ = std::max(1u, static_cast<UINT>(h * scale));
        D3D11_TEXTURE2D_DESC desc{};
        desc.Width = tw_; desc.Height = th_;
        desc.MipLevels = desc.ArraySize = 1;
        desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        desc.SampleDesc.Count = 1;
        desc.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
        check(device_->CreateTexture2D(&desc, nullptr, &frame_));
        check(device_->CreateShaderResourceView(frame_.Get(), nullptr, &view_));
    }
public:
    Player() = default;
    Player(const Player&) = delete;
    Player& operator=(const Player&) = delete;
    ~Player() {
        if (engine_) engine_->Shutdown();
        engine_.Reset();
        events_.Reset();
        manager_.Reset();
        if (context_) { context_->ClearState(); context_->Flush(); }
        if (started_) MFShutdown();
    }
    void open(HWND hwnd, const std::wstring& path) {
        check(MFStartup(MF_VERSION));
        started_ = true;
        memory_profile::stage("mf_startup");
        setup(hwnd);
        memory_profile::stage("shaders_and_render_target");
        UINT token{};
        check(MFCreateDXGIDeviceManager(&token, &manager_));
        check(manager_->ResetDevice(device_.Get(), token));
        events_.Attach(new MediaEvents);
        ComPtr<IMFAttributes> attrs;
        check(MFCreateAttributes(&attrs, 3));
        check(attrs->SetUnknown(MF_MEDIA_ENGINE_CALLBACK, events_.Get()));
        check(attrs->SetUnknown(MF_MEDIA_ENGINE_DXGI_MANAGER, manager_.Get()));
        check(attrs->SetUINT32(MF_MEDIA_ENGINE_VIDEO_OUTPUT_FORMAT, DXGI_FORMAT_B8G8R8A8_UNORM));
        ComPtr<IMFMediaEngineClassFactory> factory;
        check(CoCreateInstance(CLSID_MFMediaEngineClassFactory, nullptr, CLSCTX_INPROC_SERVER,
            IID_PPV_ARGS(&factory)));
        check(factory->CreateInstance(0, attrs.Get(), &engine_));
        memory_profile::stage("media_engine");
        check(engine_->SetMuted(TRUE));
        check(engine_->SetLoop(TRUE));
        check(engine_->SetAutoPlay(TRUE));
        wchar_t url[32768]{};
        DWORD size = ARRAYSIZE(url);
        check(UrlCreateFromPathW(path.c_str(), url, &size, 0));
        BSTR source = SysAllocString(url);
        if (!source) throw std::bad_alloc();
        const HRESULT hr = engine_->SetSource(source);
        SysFreeString(source);
        check(hr);
    }
    void setPaused(bool paused) {
        if (!engine_ || paused_ == paused) return;
        check(paused ? engine_->Pause() : engine_->Play());
        paused_ = paused;
    }
    int64_t loops() const { return loops_; }
    int64_t dropped() const {
        ComPtr<IMFMediaEngineEx> ex;
        PROPVARIANT value{};
        if(!engine_ || FAILED(engine_.As(&ex)) || FAILED(ex->GetStatistics(MF_MEDIA_ENGINE_STATISTIC_FRAMES_DROPPED,&value)))return -1;
        const int64_t result=value.vt==VT_UI4?static_cast<int64_t>(value.ulVal):value.vt==VT_I4?value.lVal:-1;
        PropVariantClear(&value);return result;
    }
    bool draw(unsigned rotation) {
        if (events_->failed) throw std::runtime_error("Video could not be decoded");
        LONGLONG pts{};
        const HRESULT tick = engine_->OnVideoStreamTick(&pts);
        check(tick);
        if (tick != S_OK) return false;
        if (!frame_) texture();
        if (!frame_) return false;
        RECT dest{0, 0, static_cast<LONG>(tw_), static_cast<LONG>(th_)};
        MFVideoNormalizedRect src{0, 0, 1, 1};
        MFARGB black{0, 0, 0, 255};
        check(engine_->TransferVideoFrame(frame_.Get(), &src, &dest, &black));
        if (!firstFrame_) {
            D3D11_TEXTURE2D_DESC desc{};
            frame_->GetDesc(&desc);
            desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
            check(device_->CreateTexture2D(&desc, nullptr, &firstFrame_));
            check(device_->CreateShaderResourceView(firstFrame_.Get(), nullptr, &firstView_));
            context_->CopyResource(firstFrame_.Get(), frame_.Get());
        }
        float aspect = static_cast<float>(tw_) / th_;
        if (rotation & 1) aspect = 1.f / aspect;
        const float screen = static_cast<float>(width_) / height_;
        const double duration = engine_->GetDuration();
        const double current = engine_->GetCurrentTime();
        if(current + .1 < lastTime_)++loops_;
        lastTime_=current;
        const double remaining = duration-current;
        const double fade = std::min(.22, duration * .08);
        const float blend = std::isfinite(duration) && fade > 0
            ? static_cast<float>(std::clamp(1.0 - remaining / fade, 0.0, 1.0)) : 0.f;
        const float sharpness = width_ > tw_ || height_ > th_ ? .32f : 0.f;
        struct { float x, y; UINT rotation; float blend, tx, ty, sharpness, pad; } cb{
            std::min(1.f, screen / aspect), std::min(1.f, aspect / screen), rotation % 4,
            blend, 1.f/tw_, 1.f/th_, sharpness, 0};
        context_->UpdateSubresource(constants_.Get(), 0, nullptr, &cb, 0, 0);
        D3D11_VIEWPORT viewport{0, 0, static_cast<float>(width_), static_cast<float>(height_), 0, 1};
        context_->RSSetViewports(1, &viewport);
        context_->OMSetRenderTargets(1, target_.GetAddressOf(), nullptr);
        context_->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        context_->VSSetShader(vertex_.Get(), nullptr, 0);
        context_->PSSetShader(pixel_.Get(), nullptr, 0);
        ID3D11ShaderResourceView* inputs[] = {view_.Get(), firstView_.Get()};
        context_->PSSetShaderResources(0, 2, inputs);
        context_->PSSetSamplers(0, 1, sampler_.GetAddressOf());
        context_->PSSetConstantBuffers(0, 1, constants_.GetAddressOf());
        context_->Draw(3, 0);
        ID3D11ShaderResourceView* none[] = {nullptr, nullptr};
        context_->PSSetShaderResources(0, 2, none);
        check(swap_->Present(1, 0));
        return true;
    }
};
