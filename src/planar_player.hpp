#pragma once
#include "planar_cache.hpp"
#include "planar_vs.h"
#include "planar_ps.h"
#include <chrono>
#include <memory>

class PlanarPlayer {
    using Clock=std::chrono::steady_clock;
    using Ticks=std::chrono::duration<int64_t,std::ratio<1,10000000>>;
    planar::File file_;
    ComPtr<ID3D11Device> device_;
    ComPtr<ID3D11DeviceContext> context_;
    ComPtr<IDXGISwapChain> swap_;
    ComPtr<ID3D11RenderTargetView> target_;
    ComPtr<ID3D11VertexShader> vertex_;
    ComPtr<ID3D11PixelShader> pixel_;
    ComPtr<ID3D11SamplerState> sampler_;
    ComPtr<ID3D11Buffer> constants_;
    struct Plane { ComPtr<ID3D11Texture2D> texture; ComPtr<ID3D11ShaderResourceView> view; };
    std::array<Plane,4> planes_;
    UINT width_{},height_{},index_{};
    uint64_t cycle_{},shownCycle_{};
    Clock::time_point epoch_{},pauseAt_{};
    bool prepared_{},paused_{};

    void createPlane(Plane& plane,bool chroma,bool first) {
        const auto& h=file_.header;
        D3D11_TEXTURE2D_DESC d{};
        d.Width=h.width/(chroma?2:1); d.Height=h.height/(chroma?2:1);
        d.MipLevels=d.ArraySize=d.SampleDesc.Count=1;
        d.Format=chroma?DXGI_FORMAT_R8G8_UNORM:DXGI_FORMAT_R8_UNORM;
        d.Usage=first?D3D11_USAGE_IMMUTABLE:D3D11_USAGE_DEFAULT;
        d.BindFlags=D3D11_BIND_SHADER_RESOURCE;
        D3D11_SUBRESOURCE_DATA initial{file_.pixels.data()+(chroma?h.width*h.height:0),h.width,0};
        check(device_->CreateTexture2D(&d,&initial,&plane.texture));
        check(device_->CreateShaderResourceView(plane.texture.Get(),nullptr,&plane.view));
    }
    void upload(){
        file_.read(index_);
        const auto& h=file_.header;
        context_->UpdateSubresource(planes_[0].texture.Get(),0,nullptr,file_.pixels.data(),h.width,0);
        context_->UpdateSubresource(planes_[1].texture.Get(),0,nullptr,file_.pixels.data()+h.width*h.height,h.width,0);
        prepared_=true;
    }
public:
    void open(HWND window,const std::wstring& path) {
        file_.open(path);
        file_.read(0);
        RECT rect{};GetClientRect(window,&rect);
        width_=static_cast<UINT>(std::max(1L,rect.right));height_=static_cast<UINT>(std::max(1L,rect.bottom));
        DXGI_SWAP_CHAIN_DESC sd{};
        sd.BufferDesc.Width=width_;sd.BufferDesc.Height=height_;
        sd.BufferDesc.Format=DXGI_FORMAT_B8G8R8A8_UNORM;sd.SampleDesc.Count=1;
        sd.BufferUsage=DXGI_USAGE_RENDER_TARGET_OUTPUT;sd.BufferCount=2;
        sd.OutputWindow=window;sd.Windowed=TRUE;sd.SwapEffect=DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;
        check(D3D11CreateDeviceAndSwapChain(nullptr,D3D_DRIVER_TYPE_HARDWARE,nullptr,0,nullptr,0,
            D3D11_SDK_VERSION,&sd,&swap_,&device_,nullptr,&context_));
        memory_profile::stage("planar_device");
        ComPtr<ID3D11Texture2D> back;check(swap_->GetBuffer(0,IID_PPV_ARGS(&back)));
        check(device_->CreateRenderTargetView(back.Get(),nullptr,&target_));
        check(device_->CreateVertexShader(planar_vs,sizeof(planar_vs),nullptr,&vertex_));
        check(device_->CreatePixelShader(planar_ps,sizeof(planar_ps),nullptr,&pixel_));
        D3D11_SAMPLER_DESC samp{};
        samp.Filter=D3D11_FILTER_MIN_MAG_MIP_LINEAR;
        samp.AddressU=samp.AddressV=samp.AddressW=D3D11_TEXTURE_ADDRESS_CLAMP;
        samp.ComparisonFunc=D3D11_COMPARISON_NEVER;samp.MaxLOD=D3D11_FLOAT32_MAX;
        check(device_->CreateSamplerState(&samp,&sampler_));
        D3D11_BUFFER_DESC cb{};cb.ByteWidth=48;cb.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
        check(device_->CreateBuffer(&cb,nullptr,&constants_));
        for(unsigned i=0;i<4;++i)createPlane(planes_[i],i%2!=0,i>=2);
        D3D11_VIEWPORT viewport{0,0,float(width_),float(height_),0,1};
        context_->RSSetViewports(1,&viewport);
        context_->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        context_->VSSetShader(vertex_.Get(),nullptr,0);context_->PSSetShader(pixel_.Get(),nullptr,0);
        context_->PSSetSamplers(0,1,sampler_.GetAddressOf());
        context_->PSSetConstantBuffers(0,1,constants_.GetAddressOf());
        prepared_=true;epoch_=Clock::now();
    }
    void setPaused(bool pause){
        if(pause==paused_)return;
        paused_=pause;
        if(pause)pauseAt_=Clock::now();else epoch_+=Clock::now()-pauseAt_;
    }
    uint64_t loops()const{return shownCycle_;}
    Clock::time_point deadline() const {
        return epoch_+std::chrono::duration_cast<Clock::duration>(Ticks(static_cast<int64_t>(cycle_)*file_.header.duration+file_.pts(index_)));
    }
    bool draw(unsigned rotation){
        if(paused_)return false;
        if(!prepared_)upload();
        if(Clock::now()<deadline())return false;
        const auto& h=file_.header;
        const float aspect=rotation&1?float(h.height)/h.width:float(h.width)/h.height;
        const float screen=float(width_)/height_;
        const double fadeTicks=std::min(2200000.,h.duration*.08);
        const float fade=static_cast<float>(std::clamp(1.-(h.duration-file_.pts(index_))/fadeTicks,0.,1.));
        const bool bt709=h.matrix==MFVideoTransferMatrix_BT709;
        struct { float cx,cy;UINT angle;float fade,tx,ty,sharp;UINT full;float kr,kb,pad[2]; } params{
            std::min(1.f,screen/aspect),std::min(1.f,aspect/screen),rotation,fade,1.f/h.width,1.f/h.height,
            width_>(rotation&1?h.height:h.width)||height_>(rotation&1?h.width:h.height)?.32f:0.f,
            h.fullRange,bt709?.2126f:.299f,bt709?.0722f:.114f,{}};
        context_->UpdateSubresource(constants_.Get(),0,nullptr,&params,0,0);
        ID3D11ShaderResourceView* views[]{planes_[0].view.Get(),planes_[1].view.Get(),planes_[2].view.Get(),planes_[3].view.Get()};
        context_->PSSetShaderResources(0,4,views);
        context_->OMSetRenderTargets(1,target_.GetAddressOf(),nullptr);
        context_->Draw(3,0);
        check(swap_->Present(1,0));
        shownCycle_=cycle_;
        if(++index_==h.count){index_=0;++cycle_;}
        prepared_=false;
        return true;
    }
    // Do I/O and decompression while the last submitted frame is on screen.
    void prefetch(){if(!paused_&&!prepared_)upload();}
};
