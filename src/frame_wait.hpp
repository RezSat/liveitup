#pragma once
#include <windows.h>
#include <chrono>

class FrameWait {
    HANDLE timer_{};
public:
    FrameWait() {
        timer_=CreateWaitableTimerExW(nullptr,nullptr,CREATE_WAITABLE_TIMER_HIGH_RESOLUTION,TIMER_MODIFY_STATE|SYNCHRONIZE);
        if(!timer_)timer_=CreateWaitableTimerW(nullptr,FALSE,nullptr);
    }
    ~FrameWait(){if(timer_)CloseHandle(timer_);}
    void until(std::chrono::steady_clock::time_point deadline) {
        const auto left=deadline-std::chrono::steady_clock::now();
        if(left<=decltype(left)::zero())return;
        LARGE_INTEGER due{};
        due.QuadPart=-std::max<int64_t>(1,std::chrono::duration_cast<std::chrono::nanoseconds>(left).count()/100);
        if(timer_ && SetWaitableTimer(timer_,&due,0,nullptr,nullptr,FALSE)) {
            MsgWaitForMultipleObjectsEx(1,&timer_,INFINITE,QS_ALLINPUT,MWMO_INPUTAVAILABLE);
        } else {
            const auto ms=std::chrono::duration_cast<std::chrono::milliseconds>(left).count();
            MsgWaitForMultipleObjectsEx(0,nullptr,static_cast<DWORD>(std::max<int64_t>(1,ms)),QS_ALLINPUT,MWMO_INPUTAVAILABLE);
        }
    }
};
