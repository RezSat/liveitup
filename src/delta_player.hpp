#pragma once
#include "lean_player.hpp"
#include <compressapi.h>
#include <filesystem>
#include <fstream>
#include <chrono>
#include <vector>
#include <memory>

namespace delta {
namespace fs=std::filesystem;
constexpr uint32_t magic=0x31444c55;
constexpr uint64_t limit=512ull*1024*1024;
struct Header {
    uint32_t magicValue,width,height,rotation,interval,count;
    uint64_t sourceBytes;
    int64_t sourceTime;
};
inline fs::path pathFor(const fs::path& source) {return source.wstring()+L".liudelta";}
inline int64_t stamp(const fs::path& source) {return fs::last_write_time(source).time_since_epoch().count();}
inline void require(bool ok,const char* error) {if(!ok)throw std::runtime_error(error);}
struct Bitmap {
    HDC dc{};
    HBITMAP bmp{};
    HGDIOBJ old{};
    BYTE* pixels{};
    UINT width{},height{},stride{};
    Bitmap(UINT w,UINT h):width(w),height(h),stride((w*3+3)&~3u) {
        require(w&&h&&w<=3840&&h<=2160,"Unsupported cached display size");
        BITMAPINFO bi{};
        bi.bmiHeader.biSize=sizeof(BITMAPINFOHEADER);bi.bmiHeader.biWidth=static_cast<LONG>(w);
        bi.bmiHeader.biHeight=-static_cast<LONG>(h);bi.bmiHeader.biPlanes=1;
        bi.bmiHeader.biBitCount=24;bi.bmiHeader.biCompression=BI_RGB;
        dc=CreateCompatibleDC(nullptr);
        if(!dc)throw std::runtime_error("Cannot create bitmap DC");
        bmp=CreateDIBSection(dc,&bi,DIB_RGB_COLORS,reinterpret_cast<void**>(&pixels),nullptr,0);
        if(!bmp||!pixels){if(bmp)DeleteObject(bmp);DeleteDC(dc);throw std::runtime_error("Cannot create bitmap");}
        old=SelectObject(dc,bmp);
        if(!old||old==HGDI_ERROR){DeleteObject(bmp);DeleteDC(dc);throw std::runtime_error("Cannot select bitmap");}
        SetStretchBltMode(dc,HALFTONE);SetBrushOrgEx(dc,0,0,nullptr);
        memset(pixels,0,size());
    }
    ~Bitmap(){if(dc){SelectObject(dc,old);DeleteObject(bmp);DeleteDC(dc);}}
    Bitmap(const Bitmap&)=delete;
    size_t size()const{return static_cast<size_t>(stride)*height;}
    void scale(const LeanPlayer& decoder,unsigned rotation) {
        const int sw=static_cast<int>((rotation&1)?decoder.height():decoder.width());
        const int sh=static_cast<int>((rotation&1)?decoder.width():decoder.height());
        const double scale=std::max(double(width)/sw,double(height)/sh);
        const int cw=std::clamp(static_cast<int>(width/scale),1,sw);
        const int ch=std::clamp(static_cast<int>(height/scale),1,sh);
        BITMAPINFO bi{};
        bi.bmiHeader.biSize=sizeof(BITMAPINFOHEADER);bi.bmiHeader.biWidth=sw;
        bi.bmiHeader.biHeight=-sh;bi.bmiHeader.biPlanes=1;bi.bmiHeader.biBitCount=32;bi.bmiHeader.biCompression=BI_RGB;
        const int n=StretchDIBits(dc,0,0,width,height,(sw-cw)/2,(sh-ch)/2,cw,ch,
            decoder.pixels().data(),&bi,DIB_RGB_COLORS,SRCCOPY);
        require(n!=GDI_ERROR&&n!=0,"Cannot pre-render frame");
        GdiFlush();
    }
};
struct Compressor {
    COMPRESSOR_HANDLE handle{};
    Compressor(){require(CreateCompressor(COMPRESS_ALGORITHM_XPRESS,nullptr,&handle)!=FALSE,"Cannot create compressor");}
    ~Compressor(){if(handle)CloseCompressor(handle);}
};
struct Decompressor {
    DECOMPRESSOR_HANDLE handle{};
    Decompressor(){require(CreateDecompressor(COMPRESS_ALGORITHM_XPRESS,nullptr,&handle)!=FALSE,"Cannot create decompressor");}
    ~Decompressor(){if(handle)CloseDecompressor(handle);}
};
inline void prepare(const fs::path& source,unsigned rotation,UINT width,UINT height) {
    if(fs::space(source.parent_path()).available<limit+128ull*1024*1024)
        throw std::runtime_error("Not enough free disk space for experimental cache");
    const auto dest=pathFor(source);
    const fs::path part(dest.wstring()+L".part");
    LeanPlayer decoder;
    decoder.open(nullptr,source.wstring());
    Bitmap bitmap(width,height);
    Compressor compressor;
    std::vector<BYTE> previous(bitmap.size(),0),diff(bitmap.size()),encoded(bitmap.size()+65536);
    Header h{magic,width,height,rotation,decoder.interval(),0,fs::file_size(source),stamp(source)};
    try {
        std::ofstream out(part,std::ios::binary|std::ios::trunc);
        require(bool(out),"Cannot create delta cache");
        out.write(reinterpret_cast<const char*>(&h),sizeof(h));
        unsigned skips{};
        for(;;) {
            const auto result=decoder.decode(rotation);
            if(result==LeanPlayer::Result::End)break;
            if(result==LeanPlayer::Result::Skip){if(++skips>100)throw std::runtime_error("Decoder stopped yielding frames");continue;}
            skips=0;
            bitmap.scale(decoder,rotation);
            // Consecutive frames share much of their pixel structure; XOR preserves every bit.
            for(size_t i=0;i<bitmap.size();++i)diff[i]=bitmap.pixels[i]^previous[i];
            memcpy(previous.data(),bitmap.pixels,bitmap.size());
            SIZE_T compressed{};
            const bool packed=Compress(compressor.handle,diff.data(),diff.size(),encoded.data(),encoded.size(),&compressed)
                && compressed<diff.size();
            const uint32_t bytes=static_cast<uint32_t>(packed?compressed:diff.size());
            const uint32_t flags=packed?0u:0x80000000u;
            const uint32_t record=flags|bytes;
            out.write(reinterpret_cast<const char*>(&record),sizeof(record));
            out.write(reinterpret_cast<const char*>(packed?encoded.data():diff.data()),bytes);
            require(bool(out),"Cache write failed");
            ++h.count;
            if(h.count>1800||static_cast<uint64_t>(out.tellp())>limit)throw std::runtime_error("Delta cache exceeds 512 MiB limit");
        }
        require(h.count>0,"No decoded frames");
        require(h.sourceBytes==fs::file_size(source)&&h.sourceTime==stamp(source),"Source changed");
        out.seekp(0);out.write(reinterpret_cast<const char*>(&h),sizeof(h));out.close();
        require(bool(out),"Cache finalization failed");
        require(MoveFileExW(part.c_str(),dest.c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH)!=FALSE,"Cannot publish cache");
    }catch(...){std::error_code ec;fs::remove(part,ec);throw;}
}
}

class DeltaPlayer {
    using Clock=std::chrono::steady_clock;
    HWND hwnd_{};
    delta::Header header_{};
    std::unique_ptr<delta::Bitmap> bitmap_;
    std::unique_ptr<delta::Decompressor> decoder_;
    std::ifstream file_;
    std::vector<BYTE> encoded_,diff_;
    unsigned index_{};
    Clock::time_point next_{};
    bool paused_{};
    void read() {
        if(index_==header_.count) {
            index_=0;file_.clear();file_.seekg(sizeof(header_));
            memset(bitmap_->pixels,0,bitmap_->size());
        }
        uint32_t record{};
        delta::require(bool(file_.read(reinterpret_cast<char*>(&record),sizeof(record))),"Truncated delta cache");
        const uint32_t bytes=record&0x7fffffffu;
        delta::require(bytes&&bytes<=bitmap_->size(),"Invalid delta record");
        if(record&0x80000000u) {
            delta::require(bytes==diff_.size()&&bool(file_.read(reinterpret_cast<char*>(diff_.data()),bytes)),"Invalid raw delta");
        }else{
            encoded_.resize(bytes);
            delta::require(bool(file_.read(reinterpret_cast<char*>(encoded_.data()),bytes)),"Truncated compressed delta");
            SIZE_T actual{};
            delta::require(Decompress(decoder_->handle,encoded_.data(),bytes,diff_.data(),diff_.size(),&actual)
                &&actual==diff_.size(),"Delta decompression failed");
        }
        for(size_t i=0;i<diff_.size();++i)bitmap_->pixels[i]^=diff_[i];
        ++index_;
    }
public:
    void open(HWND hwnd,const std::wstring& path,unsigned rotation) {
        hwnd_=hwnd;
        RECT r{};GetClientRect(hwnd,&r);
        const std::filesystem::path source(path);
        const auto cache=delta::pathFor(source);
        delta::require(std::filesystem::file_size(cache)<=delta::limit,"Delta cache too large");
        file_.open(cache,std::ios::binary);
        delta::require(bool(file_.read(reinterpret_cast<char*>(&header_),sizeof(header_))),"Invalid delta cache");
        delta::require(header_.magicValue==delta::magic&&header_.width==static_cast<UINT>(r.right)&&
            header_.height==static_cast<UINT>(r.bottom)&&header_.rotation==rotation&&header_.count&&
            header_.count<=1800&&header_.interval>=16&&header_.interval<=200&&
            header_.sourceBytes==std::filesystem::file_size(source)&&header_.sourceTime==delta::stamp(source),
            "Delta cache does not match this video, rotation or display");
        bitmap_=std::make_unique<delta::Bitmap>(header_.width,header_.height);
        decoder_=std::make_unique<delta::Decompressor>();
        diff_.resize(bitmap_->size());
        next_=Clock::now();
    }
    void setPaused(bool paused){if(paused_!=paused){paused_=paused;next_=Clock::now();}}
    bool draw(unsigned rotation) {
        if(paused_)return false;
        delta::require(rotation==header_.rotation,"Rebuild delta cache after rotating");
        const auto now=Clock::now();
        if(now<next_)return false;
        const auto interval=std::chrono::milliseconds(header_.interval);
        // Keep the source clock; if late, apply bounded deltas without unnecessary blits.
        for(unsigned i=0;i<4;++i){read();next_+=interval;if(next_>now)break;}
        HDC dc=GetDC(hwnd_);
        delta::require(dc!=nullptr,"Cannot access wallpaper DC");
        const BOOL ok=BitBlt(dc,0,0,header_.width,header_.height,bitmap_->dc,0,0,SRCCOPY);
        GdiFlush();ReleaseDC(hwnd_,dc);
        delta::require(ok!=FALSE,"Cannot present cached frame");
        return true;
    }
};
