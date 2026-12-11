#pragma once
#include "player.hpp"
#include <mfreadwrite.h>
#include <compressapi.h>
#include <filesystem>
#include <fstream>
#include <vector>
#include <array>
#include <cstdint>

namespace planar {
namespace fs = std::filesystem;
constexpr uint32_t signature = 0x3159554c; // LUY1
constexpr uint64_t maxBytes = 384ull << 20;
constexpr uint32_t maxFrames = 3600;
constexpr uint32_t rawFlag = 0x80000000;
struct Header {
    uint32_t magic{}, width{}, height{}, count{}, matrix{}, fullRange{}, reserved[2]{};
    uint64_t sourceBytes{};
    int64_t sourceTime{}, duration{};
};
struct Record { int64_t pts; uint32_t bytes, reserved; };
static_assert(sizeof(Header)==56 && sizeof(Record)==16);
inline void require(bool value, const char* message) { if (!value) throw std::runtime_error(message); }
inline fs::path pathFor(const fs::path& path) { return path.wstring()+L".liuyuv"; }
inline int64_t modified(const fs::path& path) { return fs::last_write_time(path).time_since_epoch().count(); }
inline bool dimensions(uint32_t w,uint32_t h) {
    return w && h && !(w&1) && !(h&1) && w<=3840 && h<=3840 && uint64_t(w)*h<=3840ull*2160;
}
inline uint32_t frameBytes(const Header& h) { return h.width*h.height*3/2; }

class Format {
public:
    Header header{};
    int64_t nominal{};
    void read(IMFSourceReader* reader) {
        ComPtr<IMFMediaType> type;
        check(reader->GetCurrentMediaType(MF_SOURCE_READER_FIRST_VIDEO_STREAM,&type));
        GUID sub{};
        check(type->GetGUID(MF_MT_SUBTYPE,&sub));
        uint32_t w{},h{},num{},den{};
        check(MFGetAttributeSize(type.Get(),MF_MT_FRAME_SIZE,&w,&h));
        check(MFGetAttributeRatio(type.Get(),MF_MT_FRAME_RATE,&num,&den));
        require(sub==MFVideoFormat_NV12 && dimensions(w,h) && num && den,"Unsupported NV12 format or timebase");
        const auto matrix=MFGetAttributeUINT32(type.Get(),MF_MT_YUV_MATRIX, w>=1280 || h>=720 ? MFVideoTransferMatrix_BT709 : MFVideoTransferMatrix_BT601);
        const auto range=MFGetAttributeUINT32(type.Get(),MF_MT_VIDEO_NOMINAL_RANGE,MFNominalRange_16_235);
        require(matrix==MFVideoTransferMatrix_BT709 || matrix==MFVideoTransferMatrix_BT601,"Unsupported YUV color matrix");
        require(range==MFNominalRange_16_235 || range==MFNominalRange_0_255,"Unsupported YUV range");
        const auto full=static_cast<uint32_t>(range==MFNominalRange_0_255);
        if(header.count) require(header.width==w && header.height==h && header.matrix==matrix && header.fullRange==full,
                                 "Midstream format change requires a separate cache");
        header.width=w;header.height=h;header.matrix=matrix;header.fullRange=full;
        nominal=(10000000ll*den+num/2)/num;
        require(nominal>0 && nominal<=10000000,"Unsupported frame interval");
    }
};

struct MediaSession { MediaSession(){check(MFStartup(MF_VERSION));} ~MediaSession(){MFShutdown();} };
struct Encoder {
    COMPRESSOR_HANDLE handle{};
    Encoder(){require(CreateCompressor(COMPRESS_ALGORITHM_XPRESS_HUFF,nullptr,&handle)!=FALSE,"Cannot open XPRESS Huffman encoder");}
    ~Encoder(){CloseCompressor(handle);}
};
struct Decoder {
    DECOMPRESSOR_HANDLE handle{};
    Decoder(){require(CreateDecompressor(COMPRESS_ALGORITHM_XPRESS_HUFF,nullptr,&handle)!=FALSE,"Cannot open XPRESS Huffman decoder");}
    ~Decoder(){CloseDecompressor(handle);}
};

inline void prepare(const fs::path& source) {
    MediaSession session;
    ComPtr<IMFAttributes> attr;
    check(MFCreateAttributes(&attr,1));
    check(attr->SetUINT32(MF_SOURCE_READER_DISABLE_DXVA,TRUE));
    ComPtr<IMFSourceReader> reader;
    check(MFCreateSourceReaderFromURL(source.c_str(),attr.Get(),&reader));
    check(reader->SetStreamSelection(MF_SOURCE_READER_ALL_STREAMS,FALSE));
    check(reader->SetStreamSelection(MF_SOURCE_READER_FIRST_VIDEO_STREAM,TRUE));
    ComPtr<IMFMediaType> requested;
    check(MFCreateMediaType(&requested));
    check(requested->SetGUID(MF_MT_MAJOR_TYPE,MFMediaType_Video));
    check(requested->SetGUID(MF_MT_SUBTYPE,MFVideoFormat_NV12));
    check(reader->SetCurrentMediaType(MF_SOURCE_READER_FIRST_VIDEO_STREAM,nullptr,requested.Get()));
    Format format;
    format.read(reader.Get());
    auto& h=format.header;
    h.magic=signature;h.sourceBytes=fs::file_size(source);h.sourceTime=modified(source);
    const auto dest=pathFor(source);
    const fs::path part(dest.wstring()+L"."+std::to_wstring(GetCurrentProcessId())+L".part");
    Encoder encoder;
    try {
        std::ofstream out(part,std::ios::binary|std::ios::trunc);
        require(bool(out.write(reinterpret_cast<const char*>(&h),sizeof(h))),"Cannot create planar cache");
        std::vector<BYTE> pixels,compressed;
        int64_t origin{},previous=-1;
        unsigned empty=0;
        for (;;) {
            DWORD flags{};LONGLONG time{};
            ComPtr<IMFSample> sample;
            check(reader->ReadSample(MF_SOURCE_READER_FIRST_VIDEO_STREAM,0,nullptr,&flags,&time,&sample));
            require(!(flags&MF_SOURCE_READERF_ERROR),"Source reader error");
            if(flags&MF_SOURCE_READERF_CURRENTMEDIATYPECHANGED) format.read(reader.Get());
            if(sample){
                empty=0;
                if (!h.count) origin=time;
                const auto pts=time-origin;
                require(pts>previous && pts<=3600ll*10000000,"Invalid or unsupported source timestamps");
                previous=pts;
                ComPtr<IMFMediaBuffer> buf;
                check(sample->ConvertToContiguousBuffer(&buf));
                pixels.resize(frameBytes(h));
                ComPtr<IMF2DBuffer> image;
                if(SUCCEEDED(buf.As(&image))) {
                    DWORD bytes{};check(image->GetContiguousLength(&bytes));
                    require(bytes==pixels.size(),"Padded NV12 aperture is unsupported");
                    check(image->ContiguousCopyTo(pixels.data(),bytes));
                } else {
                    BYTE* ptr{};DWORD bytes{};
                    check(buf->Lock(&ptr,nullptr,&bytes));
                    const bool valid=ptr && bytes==pixels.size();
                    if(valid) memcpy(pixels.data(),ptr,bytes);
                    check(buf->Unlock());require(valid,"Unexpected NV12 buffer layout");
                }
                compressed.resize(pixels.size());
                SIZE_T packed{};
                const bool ok=Compress(encoder.handle,pixels.data(),pixels.size(),compressed.data(),compressed.size(),&packed)!=FALSE;
                require(ok || GetLastError()==ERROR_INSUFFICIENT_BUFFER,"NV12 compression failed");
                const bool raw=!ok || packed>=pixels.size();
                const auto bytes=static_cast<uint32_t>(raw?pixels.size():packed);
                Record rec{pts, bytes|(raw?rawFlag:0),0};
                require(h.count<maxFrames && static_cast<uint64_t>(out.tellp())+sizeof(rec)+bytes<=maxBytes,
                        "Planar cache exceeds the experiment storage or frame limit");
                out.write(reinterpret_cast<const char*>(&rec),sizeof(rec));
                require(bool(out.write(reinterpret_cast<const char*>(raw?pixels.data():compressed.data()),bytes)),"Cache write failed");
                ++h.count;
                LONGLONG duration{};
                if(FAILED(sample->GetSampleDuration(&duration)) || duration<=0) duration=format.nominal;
                require(duration<=10000000,"Unsupported final frame duration");
                h.duration=pts+duration;
            }else if(!(flags&MF_SOURCE_READERF_ENDOFSTREAM))require(++empty<=100,"Decoder produced no frames");
            if(flags&MF_SOURCE_READERF_ENDOFSTREAM)break;
        }
        require(h.count && h.duration>0 && h.sourceBytes==fs::file_size(source) && h.sourceTime==modified(source),
                "Empty or changing source");
        out.seekp(0);out.write(reinterpret_cast<const char*>(&h),sizeof(h));out.close();
        require(bool(out),"Could not finalize planar cache");
        require(MoveFileExW(part.c_str(),dest.c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH)!=FALSE,"Cannot publish planar cache");
    } catch(...) {std::error_code ec;fs::remove(part,ec);throw;}
}

class File {
    std::ifstream in_;
    Decoder decoder_;
    struct Entry { std::streamoff offset; Record record; };
    std::vector<Entry> entries_;
    std::vector<BYTE> packed_;
public:
    Header header{};
    std::vector<BYTE> pixels;
    void open(const fs::path& source) {
        const auto path=pathFor(source);
        const auto size=fs::file_size(path);
        require(size<=maxBytes,"Planar cache exceeds size limit");
        in_.open(path,std::ios::binary);
        require(bool(in_.read(reinterpret_cast<char*>(&header),sizeof(header))),"Missing planar header");
        const auto& h=header;
        require(h.magic==signature && dimensions(h.width,h.height) && h.count && h.count<=maxFrames &&
            h.duration>0 && h.duration<=3601ll*10000000 && h.fullRange<=1 &&
            (h.matrix==MFVideoTransferMatrix_BT709 || h.matrix==MFVideoTransferMatrix_BT601) &&
            h.sourceBytes==fs::file_size(source) && h.sourceTime==modified(source),"Invalid or stale planar cache");
        uint64_t offset=sizeof(h);
        int64_t previous=-1;
        for(unsigned i=0;i<h.count;++i){
            Record r{};
            require(bool(in_.read(reinterpret_cast<char*>(&r),sizeof(r))),"Truncated planar frame header");
            offset+=sizeof(r);
            const uint32_t bytes=r.bytes&~rawFlag;
            require(bytes && bytes<=frameBytes(h) && (!(r.bytes&rawFlag) || bytes==frameBytes(h)) &&
                offset+bytes<=size && r.pts>previous && r.pts<h.duration && (i || !r.pts),"Invalid planar frame");
            entries_.push_back({static_cast<std::streamoff>(offset),r});
            previous=r.pts;offset+=bytes;in_.seekg(static_cast<std::streamoff>(offset));
        }
        require(offset==size,"Trailing planar cache data");
        pixels.resize(frameBytes(h));
    }
    int64_t pts(unsigned index) const { return entries_[index].record.pts; }
    void read(unsigned index) {
        const auto& e=entries_[index];
        const uint32_t size=e.record.bytes&~rawFlag;
        in_.seekg(e.offset);
        if(e.record.bytes&rawFlag) {
            require(bool(in_.read(reinterpret_cast<char*>(pixels.data()),size)),"Truncated raw frame");return;
        }
        packed_.resize(size);
        require(bool(in_.read(reinterpret_cast<char*>(packed_.data()),size)),"Truncated compressed frame");
        SIZE_T actual{};
        require(Decompress(decoder_.handle,packed_.data(),size,pixels.data(),pixels.size(),&actual) &&
                actual==pixels.size(),"Invalid compressed NV12 frame");
    }
};
}
