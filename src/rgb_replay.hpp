#pragma once
#include "delta_player.hpp"
#include "rgb_blocks.hpp"
#include <lz4.h>
#include <array>

namespace rgb {
using delta::require;
constexpr unsigned bandRows=16;
constexpr uint32_t magic=0x3142524c;
constexpr uint64_t maxCache=384ull<<20;
struct Header {
    uint32_t mark,width,height,rotation,count,reserved;
    uint64_t sourceBytes;
    int64_t sourceTime,duration;
};
struct Frame {int64_t pts;uint32_t bytes,reserved;};
struct Band {uint32_t plain,stored;};
inline std::filesystem::path pathFor(const std::filesystem::path& src){return src.wstring()+L".liurgb";}
inline unsigned stride(unsigned width){return (width+15u)&~15u;}

class Dib {
    HDC dc_{};
    HBITMAP bitmap_{};
    HGDIOBJ old_{};
public:
    uint8_t* bits{};
    Dib(unsigned width,unsigned height){
        BITMAPINFO info{};auto& b=info.bmiHeader;
        b.biSize=sizeof(b);b.biWidth=stride(width);b.biHeight=-static_cast<LONG>(height);
        b.biPlanes=1;b.biBitCount=32;b.biCompression=BI_RGB;
        dc_=CreateCompatibleDC(nullptr);
        if(dc_)bitmap_=CreateDIBSection(dc_,&info,DIB_RGB_COLORS,reinterpret_cast<void**>(&bits),nullptr,0);
        if(bitmap_)old_=SelectObject(dc_,bitmap_);
        if(!old_ || old_==HGDI_ERROR){
            if(bitmap_)DeleteObject(bitmap_);if(dc_)DeleteDC(dc_);
            throw std::runtime_error("Cannot create replay bitmap");
        }
    }
    ~Dib(){SelectObject(dc_,old_);DeleteObject(bitmap_);DeleteDC(dc_);}
    Dib(const Dib&)=delete;
    void blit(HWND window,unsigned width,unsigned height){
        HDC dest=GetDC(window);require(dest!=nullptr,"Cannot get wallpaper DC");
        const bool ok=BitBlt(dest,0,0,width,height,dc_,0,0,SRCCOPY) && GdiFlush();
        ReleaseDC(window,dest);require(ok,"Wallpaper blit failed");
    }
};

inline void prepare(const std::filesystem::path& src,unsigned rotation,unsigned width,unsigned height){
    require(width && height && width<=3840 && height<=2160,"Unsupported RGB cache size");
    const auto dest=pathFor(src);
    const std::filesystem::path part(dest.wstring()+L"."+std::to_wstring(GetCurrentProcessId())+L".part");
    LeanPlayer reader;reader.open(nullptr,src.wstring());
    delta::Bitmap scaled(width,height);
    const auto pitch=stride(width);
    std::vector<uint8_t> reference(size_t(pitch)*height*4),first,band,packed;
    Header h{magic,width,height,rotation,0,0,std::filesystem::file_size(src),delta::stamp(src),0};
    try{
        std::ofstream out(part,std::ios::binary|std::ios::trunc);
        require(bool(out.write(reinterpret_cast<const char*>(&h),sizeof(h))),"Cannot write RGB cache");
        int64_t origin{},last=-1;unsigned empty=0;
        for(;;){
            auto result=reader.decode(rotation);
            if(result==LeanPlayer::Result::End)break;
            if(result==LeanPlayer::Result::Skip){require(++empty<100,"No source frames");continue;}
            empty=0;
            if(!h.count)origin=reader.pts();
            const auto pts=reader.pts()-origin;
            require(pts>last && pts<3600ll*10000000 && h.count<3600,"Unsupported RGB frame sequence");
            last=pts;h.duration=pts+reader.frameDuration();
            scaled.scale(reader,rotation);
            if(!h.count)first.assign(scaled.pixels,scaled.pixels+scaled.size());
            const auto fadeTicks=std::min(2200000.,reader.clipDuration()*.08);
            const unsigned mix=fadeTicks>0?static_cast<unsigned>(std::clamp(1.-(reader.clipDuration()-pts)/fadeTicks,0.,1.)*256+.5):0;
            const auto start=out.tellp();Frame frame{pts,0,0};
            out.write(reinterpret_cast<const char*>(&frame),sizeof(frame));
            for(unsigned y=0;y<height;y+=bandRows){
                const auto rows=std::min(bandRows,height-y);
                const auto groups=pitch/16*rows;
                band.resize(groups*65u);size_t used=groups;
                for(unsigned row=0;row<rows;++row){
                    const size_t offset=size_t(y+row)*scaled.stride;
                    for(unsigned x=0;x<pitch;x+=16){
                        uint8_t block[64]{};
                        for(unsigned i=0;i<16 && x+i<width;++i)for(unsigned c=0;c<3;++c){
                            const auto j=offset+(x+i)*3+c;
                            const unsigned value=scaled.pixels[j];
                            block[i*4+c]=static_cast<uint8_t>(mix?((256-mix)*value+mix*first[j]+128)>>8:value);
                        }
                        auto* ref=reference.data()+(size_t(y+row)*pitch+x)*4;
                        const auto mode=rgbblocks::encode(block,ref,band.data()+used);
                        band[row*(pitch/16)+x/16]=mode;used+=rgbblocks::payloadBytes[mode];
                    }
                }
                packed.resize(static_cast<size_t>(LZ4_compressBound(static_cast<int>(used))));
                const auto n=LZ4_compress_default(reinterpret_cast<const char*>(band.data()),reinterpret_cast<char*>(packed.data()),static_cast<int>(used),static_cast<int>(packed.size()));
                require(n>0,"RGB band compression failed");
                const bool raw=static_cast<size_t>(n)>=used;
                Band b{static_cast<uint32_t>(used),static_cast<uint32_t>(raw?used:n)};
                require(static_cast<uint64_t>(out.tellp())+sizeof(b)+b.stored<=maxCache,"RGB cache exceeds 384 MiB");
                out.write(reinterpret_cast<const char*>(&b),sizeof(b));
                require(bool(out.write(reinterpret_cast<const char*>(raw?band.data():packed.data()),b.stored)),"RGB cache write failed");
            }
            const auto end=out.tellp();
            frame.bytes=static_cast<uint32_t>(end-start-std::streamoff(sizeof(frame)));
            out.seekp(start);out.write(reinterpret_cast<const char*>(&frame),sizeof(frame));out.seekp(end);++h.count;
        }
        require(h.count && h.sourceBytes==std::filesystem::file_size(src) && h.sourceTime==delta::stamp(src),"Empty or changed source");
        out.seekp(0);out.write(reinterpret_cast<const char*>(&h),sizeof(h));out.close();
        require(bool(out),"Cannot finalize RGB cache");
        require(MoveFileExW(part.c_str(),dest.c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH)!=FALSE,"Cannot publish RGB cache");
    }catch(...){std::error_code ec;std::filesystem::remove(part,ec);throw;}
}
}

class RgbPlayer {
    using Clock=std::chrono::steady_clock;
    using Ticks=std::chrono::duration<int64_t,std::ratio<1,10000000>>;
    HWND window_{};
    rgb::Header h_{};
    struct Entry{rgb::Frame frame;uint64_t offset;};
    std::vector<Entry> frames_;
    std::ifstream in_;
    std::unique_ptr<rgb::Dib> dib_;
    std::vector<char> packed_;
    std::vector<uint8_t> band_;
    unsigned index_{};
    int64_t cycle_{},shown_{};
    Clock::time_point epoch_{},pauseAt_{};
    bool ready_{},paused_{};
public:
    void open(HWND window,const std::wstring& path,unsigned rotation){
        window_=window;
        const std::filesystem::path source(path);
        const auto file=rgb::pathFor(source);
        RECT r{};GetClientRect(window,&r);
        const auto bytes=std::filesystem::file_size(file);
        in_.open(file,std::ios::binary);
        rgb::require(bytes<=rgb::maxCache && bool(in_.read(reinterpret_cast<char*>(&h_),sizeof(h_))),"Invalid RGB cache");
        rgb::require(h_.mark==rgb::magic && h_.count && h_.count<=3600 && h_.duration>0 && h_.duration<=3601ll*10000000 &&
            h_.width && h_.width<=3840 && h_.height && h_.height<=2160 && h_.width==static_cast<UINT>(r.right) &&
            h_.height==static_cast<UINT>(r.bottom) && h_.rotation==rotation &&
            h_.sourceBytes==std::filesystem::file_size(source) && h_.sourceTime==delta::stamp(source),
            "RGB cache does not match this source, rotation or display");
        uint64_t offset=sizeof(h_);int64_t last=-1;
        for(unsigned i=0;i<h_.count;++i){
            rgb::Frame f{};
            rgb::require(bool(in_.read(reinterpret_cast<char*>(&f),sizeof(f))),"Truncated RGB frame");
            offset+=sizeof(f);
            rgb::require(f.bytes && offset+f.bytes<=bytes && f.pts>last && f.pts<h_.duration && (i||!f.pts),"Invalid RGB frame");
            frames_.push_back({f,offset});last=f.pts;offset+=f.bytes;in_.seekg(static_cast<std::streamoff>(offset));
        }
        rgb::require(offset==bytes,"Trailing RGB cache data");
        dib_=std::make_unique<rgb::Dib>(h_.width,h_.height);
        prefetch();epoch_=Clock::now();
    }
    void prefetch(){
        if(ready_||paused_)return;
        const auto& e=frames_[index_];in_.seekg(static_cast<std::streamoff>(e.offset));
        const auto pitch=rgb::stride(h_.width);
        if(!index_)std::memset(dib_->bits,0,size_t(pitch)*h_.height*4);
        uint32_t left=e.frame.bytes;
        for(unsigned y=0;y<h_.height;y+=rgb::bandRows){
            rgb::Band b{};
            rgb::require(left>=sizeof(b) && bool(in_.read(reinterpret_cast<char*>(&b),sizeof(b))),"Truncated RGB band");
            left-=sizeof(b);
            const unsigned groups=pitch/16*std::min(rgb::bandRows,h_.height-y);
            rgb::require(b.plain>=groups && b.plain<=groups*65 && b.stored && b.stored<=b.plain && b.stored<=left,"Invalid RGB band");
            left-=b.stored;band_.resize(b.plain);
            if(b.stored==b.plain){
                rgb::require(bool(in_.read(reinterpret_cast<char*>(band_.data()),b.plain)),"Truncated RGB data");
            }else{
                packed_.resize(b.stored);
                rgb::require(bool(in_.read(packed_.data(),b.stored)),"Truncated LZ4 band");
                rgb::require(LZ4_decompress_safe(packed_.data(),reinterpret_cast<char*>(band_.data()),b.stored,b.plain)==static_cast<int>(b.plain),"Invalid LZ4 band");
            }
            rgb::require(rgbblocks::decodeBand(band_.data(),band_.size(),dib_->bits+size_t(pitch)*4*y,groups),"Invalid RGB block payload");
        }
        rgb::require(!left,"Trailing band data");ready_=true;
    }
    auto deadline()const{return epoch_+std::chrono::duration_cast<Clock::duration>(Ticks(cycle_*h_.duration+frames_[index_].frame.pts));}
    int64_t loops()const{return shown_;}
    void setPaused(bool p){if(paused_==p)return;paused_=p;if(p)pauseAt_=Clock::now();else epoch_+=Clock::now()-pauseAt_;}
    bool draw(unsigned rotation){
        if(paused_)return false;
        rgb::require(rotation==h_.rotation,"RGB cache was prepared for a different rotation");
        prefetch();if(Clock::now()<deadline())return false;
        dib_->blit(window_,h_.width,h_.height);shown_=cycle_;
        if(++index_==h_.count){index_=0;++cycle_;}
        ready_=false;return true;
    }
};
