#pragma once
#include "player.hpp"
#include <mfreadwrite.h>
#include <vector>
#include <cstdint>
#include <cstring>

// Alternate renderer for machines where the GPU driver's process footprint
// outweighs the benefits of hardware decoding. No D3D device or audio pipeline.
class LeanPlayer {
    HWND hwnd_{};
    ComPtr<IMFSourceReader> reader_;
    UINT32 w_{}, h_{};
    LONG stride_{};
    bool started_{}, paused_{}, haveFrame_{};
    ULONGLONG next_{};
    unsigned interval_{33};
    std::vector<uint32_t> pixels_;
    unsigned lastRotation_{};
    LONGLONG pts_{},duration_{},clipDuration_{};
    void updateFormat() {
        ComPtr<IMFMediaType> actual;
        check(reader_->GetCurrentMediaType(MF_SOURCE_READER_FIRST_VIDEO_STREAM, &actual));
        GUID subtype{};
        check(actual->GetGUID(MF_MT_SUBTYPE,&subtype));
        if(subtype!=MFVideoFormat_RGB32) throw std::runtime_error("Unexpected decoded pixel format");
        check(MFGetAttributeSize(actual.Get(), MF_MT_FRAME_SIZE, &w_, &h_));
        if (!w_ || !h_ || w_ > 3840 || h_ > 3840) throw std::runtime_error("Unsupported video dimensions in low-memory mode");
        UINT32 stride{};
        if (SUCCEEDED(actual->GetUINT32(MF_MT_DEFAULT_STRIDE, &stride))) stride_ = static_cast<LONG>(stride);
        else check(MFGetStrideForBitmapInfoHeader(MFVideoFormat_RGB32.Data1, w_, &stride_));
        UINT32 num{}, den{};
        if (SUCCEEDED(MFGetAttributeRatio(actual.Get(), MF_MT_FRAME_RATE, &num, &den)) && num && den)
            interval_ = static_cast<unsigned>(std::clamp(1000.0 * den / num, 16.0, 200.0));
    }
    void rewind() {
        PROPVARIANT pos{};
        pos.vt = VT_I8;
        pos.hVal.QuadPart = 0;
        check(reader_->SetCurrentPosition(GUID_NULL, pos));
    }
    void copyFrame(const BYTE* src, LONG pitch, unsigned rotation) {
        const auto* row = src;
        const UINT32 dw = (rotation & 1) ? h_ : w_;
        pixels_.resize(static_cast<size_t>(w_) * h_);
        for (UINT32 y = 0; y < h_; ++y, row += pitch) {
            const auto* p = reinterpret_cast<const uint32_t*>(row);
            if (rotation == 0) {
                memcpy(pixels_.data() + static_cast<size_t>(y) * w_, p, w_ * sizeof(uint32_t));
            } else if (rotation == 2) {
                auto* dest = pixels_.data() + static_cast<size_t>(h_ - 1 - y) * w_;
                std::reverse_copy(p, p + w_, dest);
            } else {
                for (UINT32 x = 0; x < w_; ++x) {
                    const UINT32 dx = rotation == 1 ? h_ - 1 - y : y;
                    const UINT32 dy = rotation == 1 ? x : w_ - 1 - x;
                    pixels_[static_cast<size_t>(dy) * dw + dx] = p[x];
                }
            }
        }
        haveFrame_ = true;
        lastRotation_ = rotation;
    }
    void present() {
        if (!haveFrame_) return;
        RECT r{};
        GetClientRect(hwnd_, &r);
        if (r.right <= 0 || r.bottom <= 0) return;
        const int w = static_cast<int>((lastRotation_ & 1) ? h_ : w_);
        const int h = static_cast<int>((lastRotation_ & 1) ? w_ : h_);
        const double scale = std::max(static_cast<double>(r.right) / w, static_cast<double>(r.bottom) / h);
        const int sw = std::max(1, static_cast<int>(r.right / scale));
        const int sh = std::max(1, static_cast<int>(r.bottom / scale));
        BITMAPINFO bi{};
        bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        bi.bmiHeader.biWidth = w;
        bi.bmiHeader.biHeight = -h;
        bi.bmiHeader.biPlanes = 1;
        bi.bmiHeader.biBitCount = 32;
        bi.bmiHeader.biCompression = BI_RGB;
        HDC dc = GetDC(hwnd_);
        if (!dc) throw std::runtime_error("Could not acquire desktop drawing surface");
        SetStretchBltMode(dc, HALFTONE);
        SetBrushOrgEx(dc, 0, 0, nullptr);
        const int result = StretchDIBits(dc, 0, 0, r.right, r.bottom,
            (w - sw) / 2, (h - sh) / 2, sw, sh, pixels_.data(), &bi, DIB_RGB_COLORS, SRCCOPY);
        ReleaseDC(hwnd_, dc);
        if (result == GDI_ERROR) throw std::runtime_error("Could not display decoded frame");
    }
public:
    LeanPlayer() = default;
    LeanPlayer(const LeanPlayer&) = delete;
    LeanPlayer& operator=(const LeanPlayer&) = delete;
    ~LeanPlayer() {
        reader_.Reset();
        if (started_) MFShutdown();
    }
    void open(HWND hwnd, const std::wstring& path) {
        hwnd_ = hwnd;
        check(MFStartup(MF_VERSION));
        started_ = true;
        ComPtr<IMFAttributes> attrs;
        check(MFCreateAttributes(&attrs, 3));
        check(attrs->SetUINT32(MF_SOURCE_READER_ENABLE_VIDEO_PROCESSING, TRUE));
        check(attrs->SetUINT32(MF_SOURCE_READER_DISABLE_DXVA, TRUE));
        check(attrs->SetUINT32(MF_LOW_LATENCY, TRUE));
        check(MFCreateSourceReaderFromURL(path.c_str(), attrs.Get(), &reader_));
        check(reader_->SetStreamSelection(MF_SOURCE_READER_ALL_STREAMS, FALSE));
        check(reader_->SetStreamSelection(MF_SOURCE_READER_FIRST_VIDEO_STREAM, TRUE));
        ComPtr<IMFMediaType> requested;
        check(MFCreateMediaType(&requested));
        check(requested->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video));
        check(requested->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_RGB32));
        check(reader_->SetCurrentMediaType(MF_SOURCE_READER_FIRST_VIDEO_STREAM, nullptr, requested.Get()));
        updateFormat();
        PROPVARIANT duration{};
        if(SUCCEEDED(reader_->GetPresentationAttribute(MF_SOURCE_READER_MEDIASOURCE,MF_PD_DURATION,&duration))){
            if(duration.vt==VT_UI8)clipDuration_=static_cast<LONGLONG>(duration.uhVal.QuadPart);
            PropVariantClear(&duration);
        }
        next_ = GetTickCount64();
    }
    void setPaused(bool paused) {
        if (paused_ == paused) return;
        paused_ = paused;
        next_ = GetTickCount64();
    }
    LONGLONG pts() const {return pts_;}
    LONGLONG frameDuration() const {return duration_;}
    LONGLONG clipDuration() const {return clipDuration_;}
    UINT32 width() const { return w_; }
    UINT32 height() const { return h_; }
    unsigned interval() const { return interval_; }
    const std::vector<uint32_t>& pixels() const { return pixels_; }
    enum class Result { Frame, Skip, End };
    Result decode(unsigned rotation) {
        DWORD flags{};
        LONGLONG stamp{};
        ComPtr<IMFSample> sample;
        check(reader_->ReadSample(MF_SOURCE_READER_FIRST_VIDEO_STREAM, 0, nullptr, &flags, &stamp, &sample));
        if (flags & MF_SOURCE_READERF_ERROR) throw std::runtime_error("Video decoding failed");
        if (flags & MF_SOURCE_READERF_CURRENTMEDIATYPECHANGED) updateFormat();
        if (flags & MF_SOURCE_READERF_ENDOFSTREAM) return Result::End;
        if (!sample) return Result::Skip;
        pts_=stamp;
        if(FAILED(sample->GetSampleDuration(&duration_)) || duration_<=0)duration_=interval_*10000ll;
        ComPtr<IMFMediaBuffer> buffer;
        check(sample->ConvertToContiguousBuffer(&buffer));
        ComPtr<IMF2DBuffer> two;
        if (SUCCEEDED(buffer.As(&two))) {
            BYTE* p{}; LONG pitch{};
            check(two->Lock2D(&p, &pitch));
            try {
                if (!p || std::abs(static_cast<long long>(pitch)) < static_cast<long long>(w_) * 4)
                    throw std::runtime_error("Invalid decoded frame pitch");
                copyFrame(p, pitch, rotation % 4);
            } catch (...) { two->Unlock2D(); throw; }
            check(two->Unlock2D());
        } else {
            BYTE* p{}; DWORD len{};
            check(buffer->Lock(&p, nullptr, &len));
            try {
                const auto pitch = std::abs(static_cast<long long>(stride_));
                if (!p || pitch < static_cast<long long>(w_) * 4 ||
                    static_cast<unsigned long long>(pitch) * h_ > len)
                    throw std::runtime_error("Invalid decoded frame length");
                const BYTE* top = stride_ < 0 ? p + static_cast<size_t>(pitch) * (h_ - 1) : p;
                copyFrame(top, stride_, rotation % 4);
            } catch (...) { buffer->Unlock(); throw; }
            check(buffer->Unlock());
        }
        return Result::Frame;
    }
    bool draw(unsigned rotation) {
        if (paused_) return false;
        const auto now = GetTickCount64();
        if (now < next_) return false;
        next_ += interval_;
        if (now > next_ + 2ull * interval_) next_ = now + interval_;
        const auto result = decode(rotation);
        if (result == Result::End) { rewind(); return false; }
        if (result != Result::Frame) return false;
        present();
        return true;
    }
};
