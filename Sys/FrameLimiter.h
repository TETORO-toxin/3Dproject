/// @file FrameLimiter.h
/// @brief 目標フレームレートに合わせてメインループを待機させる。

#pragma once

#include <Windows.h>

/// @brief 高精度タイマーでフレーム時間をそろえる。
/// @details Sleep の粗さを最後の短いスピン待機で補い、表示環境に依らず
///          一定の更新間隔を保つ。
class FrameLimiter {
public:
    /// @param targetFramesPerSecond 目標フレームレート。
    explicit FrameLimiter(int targetFramesPerSecond = 60);

    /// @brief フレーム開始時刻を記録する。
    void BeginFrame();

    /// @brief 次フレームの開始時刻まで待機する。
    void WaitForNextFrame();

private:
    long long frequency_ = 0;
    long long frameStartCount_ = 0;
    long long targetFrameTicks_ = 0;
};
