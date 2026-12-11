/// @file FrameLimiter.cpp
/// @brief フレーム待機の実装。

#include "FrameLimiter.h"

#include <algorithm>

FrameLimiter::FrameLimiter(int targetFramesPerSecond)
{
    LARGE_INTEGER frequency{};
    QueryPerformanceFrequency(&frequency);
    frequency_ = frequency.QuadPart;
    const int framesPerSecond = std::max(targetFramesPerSecond, 1);
    targetFrameTicks_ = frequency_ / framesPerSecond;
}

void FrameLimiter::BeginFrame()
{
    LARGE_INTEGER now{};
    QueryPerformanceCounter(&now);
    frameStartCount_ = now.QuadPart;
}

void FrameLimiter::WaitForNextFrame()
{
    LARGE_INTEGER now{};
    QueryPerformanceCounter(&now);
    const long long remainingTicks = targetFrameTicks_ - (now.QuadPart - frameStartCount_);
    if (remainingTicks <= 0) {
        return;
    }

    // 残りが十分ある間は Sleep でCPUを休ませ、最後だけスピンで精度を出す。
    const double remainingMilliseconds =
        static_cast<double>(remainingTicks) * 1000.0 / static_cast<double>(frequency_);
    if (remainingMilliseconds > 2.0) {
        Sleep(static_cast<DWORD>(remainingMilliseconds) - 1);
    }
    do {
        QueryPerformanceCounter(&now);
    } while (now.QuadPart - frameStartCount_ < targetFrameTicks_);
}
