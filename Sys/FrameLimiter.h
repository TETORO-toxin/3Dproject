/// @file FrameLimiter.h
/// @brief 目標フレームレートに合わせてメインループを待機させる。

#pragma once

#include <Windows.h>

/// @brief 高精度タイマーでフレーム時間をそろえる。
/// @details 次フレームの開始時刻を絶対時刻で積み上げるため、待機の
///          誤差が次のフレームへずれ込まない。モニターのリフレッシュ
///          レートに依らず、一定の更新間隔を保つ。
class FrameLimiter {
public:
    /// @param targetFramesPerSecond 目標フレームレート。
    explicit FrameLimiter(int targetFramesPerSecond = 60);
    ~FrameLimiter();

    FrameLimiter(const FrameLimiter&) = delete;
    FrameLimiter& operator=(const FrameLimiter&) = delete;

    /// @brief フレーム開始時刻を記録する。
    void BeginFrame();

    /// @brief 次フレームの開始時刻まで待機する。
    void WaitForNextFrame();

private:
    long long frequency_ = 0;
    long long targetFrameTicks_ = 0;
    /// @brief 次フレームを開始すべき絶対時刻（QueryPerformanceCounter）。
    long long nextFrameStartCount_ = 0;
    bool hasSchedule_ = false; ///< 開始時刻の予定が立っているか。
    bool isTimerResolutionRaised_ = false; ///< Sleep精度を上げたか。
};
