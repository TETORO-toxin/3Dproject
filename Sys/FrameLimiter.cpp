/// @file FrameLimiter.cpp
/// @brief フレーム待機の実装。

#include "FrameLimiter.h"

#include <algorithm>

#include <mmsystem.h>

#pragma comment(lib, "winmm.lib")

namespace {

long long NowCount()
{
    LARGE_INTEGER now{};
    QueryPerformanceCounter(&now);
    return now.QuadPart;
}

} // namespace

FrameLimiter::FrameLimiter(int targetFramesPerSecond)
{
    LARGE_INTEGER frequency{};
    QueryPerformanceFrequency(&frequency);
    frequency_ = frequency.QuadPart;
    const int framesPerSecond = std::max(targetFramesPerSecond, 1);
    targetFrameTicks_ = frequency_ / framesPerSecond;

    // Sleepの分解能を1ミリ秒へ上げる。既定のままではSleep(10)が
    // 15ミリ秒以上眠ることがあり、フレーム間隔が乱れる。
    isTimerResolutionRaised_ = timeBeginPeriod(1) == TIMERR_NOERROR;
}

FrameLimiter::~FrameLimiter()
{
    if (isTimerResolutionRaised_) {
        timeEndPeriod(1);
    }
}

void FrameLimiter::BeginFrame()
{
    const long long now = NowCount();
    // 初回と、ロード等で大きく止まった後は予定を立て直す。
    // 止まっていた分を取り戻そうとすると、復帰直後に更新が
    // 連続して走り、ゲーム速度が跳ねるため。
    if (!hasSchedule_ ||
        now - nextFrameStartCount_ > targetFrameTicks_ * 4) {
        nextFrameStartCount_ = now;
        hasSchedule_ = true;
    }
}

void FrameLimiter::WaitForNextFrame()
{
    // 次フレームの開始予定は前回の予定へ1フレーム分を足して決める。
    // 毎回「今から16.67ミリ秒後」にすると、待機の誤差が積み重なって
    // 平均フレームレートが目標より少しずつ下がる。
    nextFrameStartCount_ += targetFrameTicks_;

    long long now = NowCount();
    if (now >= nextFrameStartCount_) {
        // 処理が長引いて予定を過ぎた。遅れが大きいときだけ予定を
        // 現在へ寄せ、少しの遅れは次のフレームで吸収する。
        if (now - nextFrameStartCount_ > targetFrameTicks_ * 4) {
            nextFrameStartCount_ = now;
        }
        return;
    }

    // 残りが十分ある間は Sleep でCPUを休ませ、最後だけスピンで精度を出す。
    const double remainingMilliseconds =
        static_cast<double>(nextFrameStartCount_ - now) * 1000.0 /
        static_cast<double>(frequency_);
    if (remainingMilliseconds > 2.0) {
        Sleep(static_cast<DWORD>(remainingMilliseconds) - 1);
    }
    do {
        YieldProcessor();
        now = NowCount();
    } while (now < nextFrameStartCount_);
}
