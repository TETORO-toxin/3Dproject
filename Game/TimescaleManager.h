/// @file TimescaleManager.h
/// @brief 世界全体の時間倍率を滑らかに遷移させる。

#pragma once

/// @brief スローモーション用の時間倍率管理。
/// @details 目標倍率へ線形に近づけることで、コイン保持開始・終了時の
///          時間の切り替わりを唐突にしない。
class TimescaleManager {
public:
    TimescaleManager() = default;

    /// @brief 目標の時間倍率を設定する。現在値は Update で追従する。
    void SetTargetTimescale(float targetTimescale);

    /// @brief 現在の時間倍率を即座に設定する。リセット時に使う。
    void SetTimescaleImmediately(float timescale);

    /// @brief 現在の時間倍率を目標へ近づける。
    /// @param deltaTime 実時間の経過秒。
    void Update(float deltaTime);

    /// @brief 現在適用中の時間倍率。
    float GetCurrentTimescale() const { return currentTimescale_; }

private:
    float currentTimescale_ = 1.0f;
    float targetTimescale_ = 1.0f;
};
