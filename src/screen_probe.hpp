#pragma once
#include <windows.h>
#include "frame_wait.hpp"
#include <atomic>
#include <chrono>
#include <algorithm>
#include <array>
#include <cstdint>
#include <ostream>
#include <thread>
#include <vector>

// Only used by --observe. Readback and compositor waits would bias a power run.
class ScreenProbe {
    using Clock = std::chrono::steady_clock;
    HWND window_;
    std::atomic<bool> stop_{false};
    size_t samples_{}, hidden_{}, failed_{}, changes_{}, missedRefreshes_{};
    double elapsed_{};
    std::vector<double> gaps_;
    std::thread thread_;

    void run() {
        const SIZE size{96,40};
        BITMAPINFO info{};
        info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        info.bmiHeader.biWidth = size.cx;
        info.bmiHeader.biHeight = -size.cy;
        info.bmiHeader.biPlanes = 1;
        info.bmiHeader.biBitCount = 32;
        HDC screen = GetDC(nullptr), dc = CreateCompatibleDC(screen);
        uint32_t* pixels{};
        HBITMAP bitmap = CreateDIBSection(dc, &info, DIB_RGB_COLORS,
            reinterpret_cast<void**>(&pixels), nullptr, 0);
        HGDIOBJ old = bitmap && dc ? SelectObject(dc, bitmap) : nullptr;
        const bool ready = screen && pixels && old && old != HGDI_ERROR;
        if (!ready) ++failed_;
        std::array<uint32_t,96*40> previous{};
        bool havePrevious = false;
        auto start = Clock::now(), lastSample = start, lastChange = start;
        FrameWait timer;
        while (ready && !stop_.load()) {
            timer.until(Clock::now()+std::chrono::milliseconds(7));
            POINT origin{GetSystemMetrics(SM_CXSCREEN)/2-size.cx/2, GetSystemMetrics(SM_CYSCREEN)/2-size.cy/2};
            POINT end{origin.x+size.cx-1, origin.y+size.cy-1};
            if (WindowFromPoint(origin) != window_ || WindowFromPoint(end) != window_) {
                ++hidden_; havePrevious = false; continue;
            }
            if (!BitBlt(dc,0,0,size.cx,size.cy,screen,origin.x,origin.y,SRCCOPY) || !GdiFlush()) {
                ++failed_; havePrevious = false; continue;
            }
            const auto now = Clock::now();
            if (samples_ && now-lastSample > std::chrono::milliseconds(25)) ++missedRefreshes_;
            lastSample = now;
            ++samples_;
            if (!havePrevious || !std::equal(previous.begin(), previous.end(), pixels)) {
                if (havePrevious) {
                    gaps_.push_back(std::chrono::duration<double,std::milli>(now-lastChange).count());
                    ++changes_;
                }
                std::copy_n(pixels,previous.size(),previous.begin());
                lastChange = now;
                havePrevious = true;
            }
        }
        elapsed_ = std::chrono::duration<double>(Clock::now()-start).count();
        if (old && old != HGDI_ERROR) SelectObject(dc,old);
        if (bitmap) DeleteObject(bitmap);
        if (dc) DeleteDC(dc);
        if (screen) ReleaseDC(nullptr,screen);
    }
public:
    explicit ScreenProbe(HWND window) : window_(window), thread_([this]{ run(); }) {}
    ~ScreenProbe() { finish(); }
    void finish() { stop_=true; if(thread_.joinable()) thread_.join(); }
    void write(std::ostream& out) {
        finish();
        std::sort(gaps_.begin(),gaps_.end());
        out << "screen_samples=" << samples_ << "\nscreen_hidden=" << hidden_ << "\nscreen_errors=" << failed_
            << "\nscreen_sample_gaps_over_25ms=" << missedRefreshes_ << "\nscreen_changes=" << changes_
            << "\nscreen_seconds=" << elapsed_ << "\nscreen_changes_per_second=" << (elapsed_ ? changes_/elapsed_ : 0) << '\n';
        if (!gaps_.empty()) {
            out << "screen_p95_change_ms=" << gaps_[(gaps_.size()*95-1)/100]
                << "\nscreen_p99_change_ms=" << gaps_[(gaps_.size()*99-1)/100]
                << "\nscreen_max_change_ms=" << gaps_.back() << '\n';
        }
    }
};
