/// @file GameParameters.h
/// @brief ゲームバランスに関わる定数を一元管理する。

#pragma once

namespace GameParameters {

/// @brief コインを保持している間の世界全体の時間倍率。
inline constexpr float kSlowMotionTimescale = 0.25f;
/// @brief コイン保持中のプレイヤー側の時間倍率。世界より速く動ける。
inline constexpr float kPlayerSlowMotionTimescale = 0.80f;
/// @brief コイン自体の時間倍率。世界側の倍率とは別に一度だけ適用する。
inline constexpr float kCoinTimescale = 0.60f;
/// @brief スローモーションへ移行する速度（倍率/秒）。
inline constexpr float kSlowMotionTransitionSpeed = 5.0f;

/// @brief コインの前方初速（m/s）。
inline constexpr float kCoinForwardSpeed = 4.6f;
/// @brief コインの上向き初速（m/s）。
inline constexpr float kCoinUpwardSpeed = 8.0f;
/// @brief コインにかかる重力加速度（m/s^2）。
inline constexpr float kCoinGravity = 22.0f;
/// @brief コインから反射先として選べる最大距離（m）。
inline constexpr float kCoinReflectRange = 7.0f;

/// @brief ジャスト判定になるコインの垂直速度の絶対値上限（m/s）。
inline constexpr float kJustCoinVerticalSpeedThreshold = 1.6f;
/// @brief 通常反射1回のダメージ。
inline constexpr float kDamagePerCoin = 25.0f;
/// @brief ジャスト反射時のダメージ倍率。
inline constexpr float kJustDamageMultiplier = 2.5f;
/// @brief 空中の敵への追撃時のダメージ倍率。
inline constexpr float kAirborneDamageMultiplier = 2.0f;
/// @brief 通常反射で増えるWEAKゲージ量。
inline constexpr float kWeakGainPerCoin = 50.0f;
/// @brief ジャスト反射で増えるWEAKゲージ量。
inline constexpr float kWeakGainPerJustCoin = 100.0f;

} // namespace GameParameters
