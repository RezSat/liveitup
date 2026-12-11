#pragma once
#include "lean_player.hpp"
#include <wincodec.h>
#include <filesystem>
#include <fstream>
#include <limits>

namespace cache {
namespace fs = std::filesystem;
constexpr uint32_t magic = 0x3149554c;
constexpr uint32_t maxFrame = 4 * 1024 * 1024;
constexpr uint64_t maxCache = 96ull * 1024 * 1024;
struct Header {
    uint32_t marker, width, height, interval, count;
    uint64_t sourceBytes;
    int64_t sourceTime;
};
inline fs::path pathFor(const fs::path& source) {
    return source.wstring() + L".liucache";
}
inline int64_t timestamp(const fs::path& path) {
    return static_cast<int64_t>(fs::last_write_time(path).time_since_epoch().count());
}
inline ComPtr<IWICImagingFactory> factory() {
    ComPtr<IWICImagingFactory> result;
    check(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&result)));
    return result;
}
inline void encode(IWICImagingFactory* wic, const LeanPlayer& source, std::ofstream& out) {
    const auto& pixels = source.pixels();
    ComPtr<IWICBitmap> bitmap;
    check(wic->CreateBitmapFromMemory(source.width(), source.height(), GUID_WICPixelFormat32bppBGR,
        source.width() * 4, static_cast<UINT>(pixels.size() * 4),
        reinterpret_cast<BYTE*>(const_cast<uint32_t*>(pixels.data())), &bitmap));
    ComPtr<IWICFormatConverter> converter;
    check(wic->CreateFormatConverter(&converter));
    check(converter->Initialize(bitmap.Get(), GUID_WICPixelFormat24bppBGR, WICBitmapDitherTypeNone,
        nullptr, 0, WICBitmapPaletteTypeCustom));
    ComPtr<IStream> stream;
    check(CreateStreamOnHGlobal(nullptr, TRUE, &stream));
    ComPtr<IWICBitmapEncoder> encoder;
    check(wic->CreateEncoder(GUID_ContainerFormatJpeg, nullptr, &encoder));
    check(encoder->Initialize(stream.Get(), WICBitmapEncoderNoCache));
    ComPtr<IWICBitmapFrameEncode> frame;
    ComPtr<IPropertyBag2> properties;
    check(encoder->CreateNewFrame(&frame, &properties));
    if (properties) {
        PROPBAG2 property{};
        property.pstrName = const_cast<LPOLESTR>(L"ImageQuality");
        VARIANT value{};
        value.vt = VT_R4;
        value.fltVal = .92f;
        check(properties->Write(1, &property, &value));
    }
    check(frame->Initialize(properties.Get()));
    check(frame->SetSize(source.width(), source.height()));
    WICPixelFormatGUID format = GUID_WICPixelFormat24bppBGR;
    check(frame->SetPixelFormat(&format));
    check(frame->WriteSource(converter.Get(), nullptr));
    check(frame->Commit());
    check(encoder->Commit());
    STATSTG stats{};
    check(stream->Stat(&stats, STATFLAG_NONAME));
    if (!stats.cbSize.QuadPart || stats.cbSize.QuadPart > maxFrame)
        throw std::runtime_error("Cached frame too large");
    const auto bytes = static_cast<uint32_t>(stats.cbSize.QuadPart);
    HGLOBAL global{};
    check(GetHGlobalFromStream(stream.Get(), &global));
    const auto* data = static_cast<const char*>(GlobalLock(global));
    if (!data) throw std::runtime_error("Cannot access encoded frame");
    out.write(reinterpret_cast<const char*>(&bytes), sizeof(bytes));
    out.write(data, bytes);
    GlobalUnlock(global);
    if (!out) throw std::runtime_error("Cannot write cache");
}
inline void prepare(const fs::path& source) {
    const auto dest = pathFor(source);
    const fs::path part(dest.wstring() + L".part");
    LeanPlayer decoder;
    decoder.open(nullptr, source.wstring());
    auto wic = factory();
    Header header{};
    header.marker = magic;
    header.width = decoder.width();
    header.height = decoder.height();
    // Preserve source rate up to 30 fps; the cache reader never decodes MP4.
    const unsigned step = std::max(1u, (33u + decoder.interval() / 2) / decoder.interval());
    header.interval = decoder.interval() * step;
    header.sourceBytes = fs::file_size(source);
    header.sourceTime = timestamp(source);
    try {
        std::ofstream out(part, std::ios::binary | std::ios::trunc);
        if (!out) throw std::runtime_error("Cannot create frame cache");
        out.write(reinterpret_cast<const char*>(&header), sizeof(header));
        unsigned index{};
        unsigned skipped{};
        for (;;) {
            const auto result = decoder.decode(0);
            if (result == LeanPlayer::Result::End) break;
            if (result == LeanPlayer::Result::Skip) {
                if (++skipped > 100) throw std::runtime_error("Decoder stopped producing frames");
                continue;
            }
            skipped = 0;
            if (index++ % step) continue;
            encode(wic.Get(), decoder, out);
            ++header.count;
            if (header.count > 1800 || static_cast<uint64_t>(out.tellp()) > maxCache)
                throw std::runtime_error("Video exceeds cache limit");
        }
        if (!header.count) throw std::runtime_error("No frames decoded");
        if (header.sourceBytes != fs::file_size(source) || header.sourceTime != timestamp(source))
            throw std::runtime_error("Source changed while preparing cache");
        out.seekp(0);
        out.write(reinterpret_cast<const char*>(&header), sizeof(header));
        out.close();
        if (!out) throw std::runtime_error("Cache write failed");
        if (!MoveFileExW(part.c_str(), dest.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
            throw std::runtime_error("Cannot publish frame cache");
    } catch (...) {
        std::error_code ec; fs::remove(part, ec); throw;
    }
}
}

class CachePlayer {
    HWND hwnd_{};
    ComPtr<IWICImagingFactory> wic_;
    std::ifstream in_;
    cache::Header header_{};
    std::vector<uint64_t> offsets_;
    std::vector<BYTE> encoded_;
    std::vector<BYTE> pixels_;
    unsigned index_{};
    ULONGLONG next_{};
    bool paused_{};
public:
    void open(HWND hwnd, const std::wstring& path) {
        hwnd_ = hwnd;
        const std::filesystem::path source(path);
        const auto file = cache::pathFor(source);
        const auto size = std::filesystem::file_size(file);
        if (size > cache::maxCache) throw std::runtime_error("Frame cache too large");
        in_.open(file, std::ios::binary);
        if (!in_.read(reinterpret_cast<char*>(&header_), sizeof(header_)) ||
            header_.marker != cache::magic || !header_.width || !header_.height ||
            header_.width > 3840 || header_.height > 3840 ||
            !header_.count || header_.count > 1800 || header_.interval < 16 || header_.interval > 200 ||
            header_.sourceBytes != std::filesystem::file_size(source) || header_.sourceTime != cache::timestamp(source))
            throw std::runtime_error("Frame cache missing or outdated");
        uint64_t offset = sizeof(header_);
        for (uint32_t i = 0; i < header_.count; ++i) {
            uint32_t bytes{};
            if (!in_.read(reinterpret_cast<char*>(&bytes), sizeof(bytes)) ||
                !bytes || bytes > cache::maxFrame || offset + sizeof(bytes) + bytes > size)
                throw std::runtime_error("Corrupt frame cache");
            offsets_.push_back(offset);
            offset += sizeof(bytes) + bytes;
            in_.seekg(static_cast<std::streamoff>(offset));
        }
        if (offset != size) throw std::runtime_error("Unexpected cache contents");
        wic_ = cache::factory();
        next_ = GetTickCount64();
    }
    void setPaused(bool paused) {
        if (paused == paused_) return;
        paused_ = paused;
        next_ = GetTickCount64();
    }
    bool draw(unsigned rotation) {
        if (paused_) return false;
        const auto now = GetTickCount64();
        if (now < next_) return false;
        // Drop overdue presentations rather than slow the video clock.
        const auto elapsed = now - next_;
        const auto skip = static_cast<unsigned>(elapsed / header_.interval);
        index_ = (index_ + skip % header_.count) % header_.count;
        next_ += (static_cast<uint64_t>(skip) + 1) * header_.interval;
        in_.clear();
        in_.seekg(static_cast<std::streamoff>(offsets_[index_]));
        uint32_t bytes{};
        if (!in_.read(reinterpret_cast<char*>(&bytes), sizeof(bytes)) || !bytes || bytes > cache::maxFrame)
            throw std::runtime_error("Invalid cached frame");
        encoded_.resize(bytes);
        if (!in_.read(reinterpret_cast<char*>(encoded_.data()), bytes)) throw std::runtime_error("Truncated frame");
        index_ = (index_ + 1) % header_.count;
        ComPtr<IWICStream> stream;
        check(wic_->CreateStream(&stream));
        check(stream->InitializeFromMemory(encoded_.data(), bytes));
        ComPtr<IWICBitmapDecoder> decoder;
        check(wic_->CreateDecoderFromStream(stream.Get(), nullptr, WICDecodeMetadataCacheOnDemand, &decoder));
        ComPtr<IWICBitmapFrameDecode> frame;
        check(decoder->GetFrame(0, &frame));
        UINT width{}, height{};
        check(frame->GetSize(&width, &height));
        if (width != header_.width || height != header_.height) throw std::runtime_error("Invalid frame dimensions");
        ComPtr<IWICBitmapSource> source;
        check(frame.As(&source));
        ComPtr<IWICBitmapFlipRotator> rotator;
        rotation %= 4;
        if (rotation) {
            check(wic_->CreateBitmapFlipRotator(&rotator));
            const WICBitmapTransformOptions options[] = {WICBitmapTransformRotate0, WICBitmapTransformRotate90,
                WICBitmapTransformRotate180, WICBitmapTransformRotate270};
            check(rotator->Initialize(source.Get(), options[rotation]));
            check(rotator.As(&source));
        }
        check(source->GetSize(&width, &height));
        ComPtr<IWICFormatConverter> converter;
        check(wic_->CreateFormatConverter(&converter));
        check(converter->Initialize(source.Get(), GUID_WICPixelFormat32bppBGR, WICBitmapDitherTypeNone,
            nullptr, 0, WICBitmapPaletteTypeCustom));
        pixels_.resize(static_cast<size_t>(width) * height * 4);
        check(converter->CopyPixels(nullptr, width * 4, static_cast<UINT>(pixels_.size()), pixels_.data()));
        RECT r{};
        GetClientRect(hwnd_, &r);
        if (r.right <= 0 || r.bottom <= 0) return false;
        const int w = static_cast<int>(width), h = static_cast<int>(height);
        const double scale = std::max(static_cast<double>(r.right) / w, static_cast<double>(r.bottom) / h);
        const int sw = std::clamp(static_cast<int>(r.right / scale), 1, w);
        const int sh = std::clamp(static_cast<int>(r.bottom / scale), 1, h);
        BITMAPINFO bi{};
        bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        bi.bmiHeader.biWidth = w;
        bi.bmiHeader.biHeight = -h;
        bi.bmiHeader.biPlanes = 1;
        bi.bmiHeader.biBitCount = 32;
        bi.bmiHeader.biCompression = BI_RGB;
        HDC dc = GetDC(hwnd_);
        if (!dc) throw std::runtime_error("Desktop drawing surface unavailable");
        SetStretchBltMode(dc, HALFTONE);
        SetBrushOrgEx(dc, 0, 0, nullptr);
        const int result = StretchDIBits(dc, 0, 0, r.right, r.bottom, (w-sw)/2, (h-sh)/2, sw, sh,
            pixels_.data(), &bi, DIB_RGB_COLORS, SRCCOPY);
        ReleaseDC(hwnd_, dc);
        if (result == GDI_ERROR) throw std::runtime_error("Cannot draw cached frame");
        return true;
    }
};
