#pragma once
#include "player.hpp"
#include <d3d9.h>
#include <dxva2api.h>
#include <mfreadwrite.h>
#include <evr.h>
#include <chrono>

// A single DXVA2 device owns both decoder surfaces and the presentation path.
// No CPU frame copies, shader compiler or Media Engine playback graph.
class DxvaPlayer {
    using Clock = std::chrono::steady_clock;
    ComPtr<IDirect3D9Ex> d3d_;
    ComPtr<IDirect3DDevice9Ex> device_;
    ComPtr<IDirect3DDeviceManager9> manager_;
    ComPtr<IMFSourceReader> reader_;
    ComPtr<IDirect3DTexture9> rgb_;
    ComPtr<IDirect3DTexture9> first_;
    ComPtr<IMFSample> pending_;
    UINT w_{}, h_{}, screenW_{}, screenH_{};
    LONGLONG stamp_{}, origin_{}, lastStamp_{}, nominal_{333333}, duration_{};
    Clock::time_point epoch_{}, pausedAt_{};
    bool started_{}, paused_{}, clockSet_{}, firstReady_{}, end_{};
    uint64_t dropped_{}, presented_{}, loops_{};

    void resetReader() {
        PROPVARIANT pos{};
        pos.vt = VT_I8;
        pos.hVal.QuadPart = 0;
        check(reader_->SetCurrentPosition(GUID_NULL,pos));
        pending_.Reset();
        clockSet_ = false;
        end_ = false;
        ++loops_;
    }
    void updateFormat() {
        ComPtr<IMFMediaType> type;
        check(reader_->GetCurrentMediaType(MF_SOURCE_READER_FIRST_VIDEO_STREAM,&type));
        GUID subtype{};
        check(type->GetGUID(MF_MT_SUBTYPE,&subtype));
        if(subtype!=MFVideoFormat_NV12)throw std::runtime_error("DXVA2 output is not NV12");
        UINT32 width{},height{};
        check(MFGetAttributeSize(type.Get(),MF_MT_FRAME_SIZE,&width,&height));
        if(!width||!height||width>3840||height>3840)throw std::runtime_error("DXVA2 video dimensions unsupported");
        if(width!=w_||height!=h_||!rgb_) {
            w_=width;h_=height;rgb_.Reset();first_.Reset();firstReady_=false;
            check(device_->CreateTexture(w_,h_,1,D3DUSAGE_RENDERTARGET,D3DFMT_X8R8G8B8,D3DPOOL_DEFAULT,&rgb_,nullptr));
            check(device_->CreateTexture(w_,h_,1,D3DUSAGE_RENDERTARGET,D3DFMT_X8R8G8B8,D3DPOOL_DEFAULT,&first_,nullptr));
        }
        UINT32 num{},den{};
        if(SUCCEEDED(MFGetAttributeRatio(type.Get(),MF_MT_FRAME_RATE,&num,&den))&&num&&den)
            nominal_=std::clamp<LONGLONG>(10000000ll*den/num,100000,2000000);
    }
    void next() {
        for (unsigned i=0; i<32 && !pending_; ++i) {
            DWORD flags{};
            ComPtr<IMFSample> sample;
            LONGLONG time{};
            check(reader_->ReadSample(MF_SOURCE_READER_FIRST_VIDEO_STREAM,0,nullptr,&flags,&time,&sample));
            if (flags & MF_SOURCE_READERF_ERROR) throw std::runtime_error("DXVA2 decoding failed");
            if (flags & MF_SOURCE_READERF_CURRENTMEDIATYPECHANGED) updateFormat();
            if (flags & MF_SOURCE_READERF_ENDOFSTREAM) {
                end_ = true;
                return;
            }
            if (!sample) continue;
            pending_ = std::move(sample);
            stamp_ = time;
            if (!clockSet_) {
                origin_ = time;
                epoch_ = Clock::now();
                clockSet_ = true;
            }
            return;
        }
    }
    void surfaceToTexture() {
        ComPtr<IMFMediaBuffer> buffer;
        check(pending_->GetBufferByIndex(0,&buffer));
        ComPtr<IDirect3DSurface9> surface;
        ComPtr<IMFGetService> service;
        check(buffer.As(&service));
        // MR_BUFFER_SERVICE from the Windows SDK; some SDK import libraries omit the symbol.
        static constexpr GUID bufferService{0xa562248c,0x9ac6,0x4ffc,{0x9f,0xba,0x3a,0xf8,0xf8,0xad,0x1a,0x4d}};
        check(service->GetService(bufferService,IID_PPV_ARGS(&surface)));
        ComPtr<IDirect3DSurface9> dest;
        check(rgb_->GetSurfaceLevel(0,&dest));
        RECT src{0,0,static_cast<LONG>(w_),static_cast<LONG>(h_)};
        // Driver performs YUV conversion directly into a GPU-owned RGB texture.
        check(device_->StretchRect(surface.Get(),&src,dest.Get(),nullptr,D3DTEXF_NONE));
        if (!firstReady_) {
            ComPtr<IDirect3DSurface9> firstSurface;
            check(first_->GetSurfaceLevel(0,&firstSurface));
            check(device_->StretchRect(dest.Get(),nullptr,firstSurface.Get(),nullptr,D3DTEXF_NONE));
            firstReady_ = true;
        }
    }
    void render(unsigned rotation) {
        const float aspect = (rotation & 1) ? float(h_)/w_ : float(w_)/h_;
        const float screen = float(screenW_)/screenH_;
        const float cx = std::min(1.f,screen/aspect);
        const float cy = std::min(1.f,aspect/screen);
        struct Vertex { float x,y,z,rhw; DWORD color; float u,v; };
        Vertex v[4] = {
            {-.5f,-.5f,0,1,0xffffffff,0,0},
            {float(screenW_)-.5f,-.5f,0,1,0xffffffff,1,0},
            {-.5f,float(screenH_)-.5f,0,1,0xffffffff,0,1},
            {float(screenW_)-.5f,float(screenH_)-.5f,0,1,0xffffffff,1,1}
        };
        for (auto& p:v) {
            const float x=(p.u-.5f)*cx+.5f, y=(p.v-.5f)*cy+.5f;
            switch(rotation%4) {
            case 1:p.u=y;p.v=1-x;break;
            case 2:p.u=1-x;p.v=1-y;break;
            case 3:p.u=1-y;p.v=x;break;
            default:p.u=x;p.v=y;break;
            }
        }
        check(device_->BeginScene());
        HRESULT hr = device_->SetTexture(0,rgb_.Get());
        if (SUCCEEDED(hr)) hr=device_->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP,2,v,sizeof(Vertex));
        // Preserve the existing short crossfade without a programmable shader.
        const auto fade = std::min<LONGLONG>(2200000,duration_/12);
        if (SUCCEEDED(hr) && firstReady_ && fade>0 && duration_-(stamp_-origin_)<fade) {
            const auto alpha=static_cast<DWORD>(255*std::clamp(1.0-double(duration_-(stamp_-origin_))/fade,0.0,1.0));
            for (auto& p:v) p.color=(alpha<<24)|0xffffff;
            hr=device_->SetRenderState(D3DRS_ALPHABLENDENABLE,TRUE);
            if(SUCCEEDED(hr)) hr=device_->SetTexture(0,first_.Get());
            if(SUCCEEDED(hr)) hr=device_->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP,2,v,sizeof(Vertex));
            device_->SetRenderState(D3DRS_ALPHABLENDENABLE,FALSE);
        }
        device_->SetTexture(0,nullptr);
        const HRESULT end=device_->EndScene();
        check(hr); check(end);
        check(device_->PresentEx(nullptr,nullptr,nullptr,nullptr,0));
    }
public:
    ~DxvaPlayer() {
        pending_.Reset();reader_.Reset();first_.Reset();rgb_.Reset();manager_.Reset();device_.Reset();d3d_.Reset();
        if(started_) MFShutdown();
    }
    void open(HWND hwnd,const std::wstring& path) {
        check(MFStartup(MF_VERSION)); started_=true;
        memory_profile::stage("mf_startup");
        RECT r{};GetClientRect(hwnd,&r);
        screenW_=static_cast<UINT>(std::max(1L,r.right));
        screenH_=static_cast<UINT>(std::max(1L,r.bottom));
        check(Direct3DCreate9Ex(D3D_SDK_VERSION,&d3d_));
        D3DPRESENT_PARAMETERS pp{};
        pp.BackBufferWidth=screenW_;pp.BackBufferHeight=screenH_;
        pp.BackBufferFormat=D3DFMT_X8R8G8B8;pp.BackBufferCount=1;
        pp.SwapEffect=D3DSWAPEFFECT_DISCARD;pp.hDeviceWindow=hwnd;
        pp.Windowed=TRUE;pp.PresentationInterval=D3DPRESENT_INTERVAL_ONE;
        check(d3d_->CreateDeviceEx(D3DADAPTER_DEFAULT,D3DDEVTYPE_HAL,hwnd,
            D3DCREATE_MULTITHREADED|D3DCREATE_FPU_PRESERVE|D3DCREATE_HARDWARE_VERTEXPROCESSING,&pp,nullptr,&device_));
        memory_profile::stage("d3d9_device_and_backbuffer");
        UINT token{};
        check(DXVA2CreateDirect3DDeviceManager9(&token,&manager_));
        check(manager_->ResetDevice(device_.Get(),token));
        ComPtr<IMFAttributes> attrs;
        check(MFCreateAttributes(&attrs,3));
        check(attrs->SetUnknown(MF_SOURCE_READER_D3D_MANAGER,manager_.Get()));
        check(attrs->SetUINT32(MF_LOW_LATENCY,TRUE));
        check(MFCreateSourceReaderFromURL(path.c_str(),attrs.Get(),&reader_));
        memory_profile::stage("compressed_source_reader");
        check(reader_->SetStreamSelection(MF_SOURCE_READER_ALL_STREAMS,FALSE));
        check(reader_->SetStreamSelection(MF_SOURCE_READER_FIRST_VIDEO_STREAM,TRUE));
        ComPtr<IMFMediaType> type;
        check(MFCreateMediaType(&type));
        check(type->SetGUID(MF_MT_MAJOR_TYPE,MFMediaType_Video));
        check(type->SetGUID(MF_MT_SUBTYPE,MFVideoFormat_NV12));
        check(reader_->SetCurrentMediaType(MF_SOURCE_READER_FIRST_VIDEO_STREAM,nullptr,type.Get()));
        memory_profile::stage("nv12_decoder_negotiated");
        updateFormat();
        memory_profile::stage("rgb_textures");
        PROPVARIANT value{};
        if(SUCCEEDED(reader_->GetPresentationAttribute(MF_SOURCE_READER_MEDIASOURCE,MF_PD_DURATION,&value))) {
            if(value.vt==VT_UI8)duration_=static_cast<LONGLONG>(value.uhVal.QuadPart);
            PropVariantClear(&value);
        }
        check(device_->SetFVF(D3DFVF_XYZRHW|D3DFVF_DIFFUSE|D3DFVF_TEX1));
        check(device_->SetRenderState(D3DRS_LIGHTING,FALSE));
        check(device_->SetRenderState(D3DRS_ZENABLE,FALSE));
        check(device_->SetRenderState(D3DRS_CULLMODE,D3DCULL_NONE));
        check(device_->SetRenderState(D3DRS_SRCBLEND,D3DBLEND_SRCALPHA));
        check(device_->SetRenderState(D3DRS_DESTBLEND,D3DBLEND_INVSRCALPHA));
        check(device_->SetTextureStageState(0,D3DTSS_COLOROP,D3DTOP_SELECTARG1));
        check(device_->SetTextureStageState(0,D3DTSS_COLORARG1,D3DTA_TEXTURE));
        check(device_->SetTextureStageState(0,D3DTSS_ALPHAOP,D3DTOP_SELECTARG1));
        check(device_->SetTextureStageState(0,D3DTSS_ALPHAARG1,D3DTA_DIFFUSE));
        check(device_->SetSamplerState(0,D3DSAMP_MINFILTER,D3DTEXF_LINEAR));
        check(device_->SetSamplerState(0,D3DSAMP_MAGFILTER,D3DTEXF_LINEAR));
        check(device_->SetSamplerState(0,D3DSAMP_ADDRESSU,D3DTADDRESS_CLAMP));
        check(device_->SetSamplerState(0,D3DSAMP_ADDRESSV,D3DTADDRESS_CLAMP));
    }
    void setPaused(bool paused) {
        if(paused==paused_)return;
        paused_=paused;
        if(paused)pausedAt_=Clock::now();
        else if(clockSet_)epoch_+=Clock::now()-pausedAt_;
    }
    bool draw(unsigned rotation) {
        if(paused_)return false;
        if(!pending_&&!end_)next();
        if(end_&&!pending_) {
            const auto elapsed=std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now()-epoch_).count()/100;
            if(clockSet_&&elapsed<lastStamp_-origin_+nominal_)return false;
            resetReader();next();
        }
        if(!pending_)return false;
        const auto elapsed=std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now()-epoch_).count()/100;
        if(stamp_-origin_>elapsed)return false;
        // Decode overdue frames without presenting them. Bound work per UI tick.
        for(unsigned n=0;n<4 && elapsed-(stamp_-origin_)>nominal_*2;++n) {
            pending_.Reset();++dropped_;next();
            if(!pending_)return false;
        }
        surfaceToTexture();render(rotation);
        lastStamp_=stamp_;
        pending_.Reset();++presented_;
        return true;
    }
    uint64_t dropped()const{return dropped_;}
    uint64_t presented()const{return presented_;}
    uint64_t loops()const{return loops_;}
};
