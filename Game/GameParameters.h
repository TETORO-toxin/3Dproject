/// @file GameParameters.h
/// @brief ゲームバランスに関わる定数を一元管理する。

#pragma once

namespace GameParameters {

/// @brief コインを投げた直後の世界全体の時間倍率。
inline constexpr float kSlowMotionTimescale = 0.30f;
/// @brief スローモーション中のプレイヤー側の時間倍率。世界より速く動ける。
inline constexpr float kPlayerSlowMotionTimescale = 0.80f;
/// @brief コイン自体の時間倍率。世界側の倍率とは別に一度だけ適用する。
inline constexpr float kCoinTimescale = 0.65f;
/// @brief スローモーションへ移行する速度（倍率/秒）。
inline constexpr float kSlowMotionTransitionSpeed = 5.0f;
/// @brief コインを投げた直後にスローモーションが続く時間（秒）。
/// @details 現在は「空中コイン＋構え」でスローに入るため未使用に近いが、
///          旧設定との互換のため定数自体は残す。
inline constexpr float kCoinSlowMotionSeconds = 0.60f;

/// @brief 同時に所持できるコインの最大枚数。
inline constexpr int kMaxCoinCount = 5;
/// @brief 旧仕様のコイン時間回復（秒）。現在はアクティブリロードで回復する。
inline constexpr float kCoinRechargeSeconds = 1.2f;
/// @brief コインを連続で投げられる間隔（秒）。
inline constexpr float kCoinThrowIntervalSeconds = 0.18f;
/// @brief コインの前方初速（m/s）。
inline constexpr float kCoinForwardSpeed = 5.2f;
/// @brief コインの上向き初速（m/s）。
inline constexpr float kCoinUpwardSpeed = 8.6f;
/// @brief コインにかかる重力加速度（m/s^2）。
inline constexpr float kCoinGravity = 22.0f;
/// @brief コインから反射先として選べる最大距離（m）。
inline constexpr float kCoinReflectRange = 16.0f;
/// @brief 射撃レイがコインに当たる判定半径（m）。見た目より甘くする。
inline constexpr float kCoinHitRadius = 0.85f;

/// @brief 射撃間隔（秒）。単発式でもこの間隔は守る。
inline constexpr float kShootIntervalSeconds = 0.12f;
/// @brief 射撃レイの最大到達距離（m）。
inline constexpr float kShootRange = 80.0f;
/// @brief 敵の被弾判定半径（m）。
inline constexpr float kEnemyHitRadius = 0.95f;
/// @brief 通常射撃1発のダメージ。
inline constexpr float kDamagePerShot = 14.0f;
/// @brief 通常射撃で増えるWEAKゲージ量。
inline constexpr float kWeakGainPerShot = 12.0f;

/// @brief ジャスト判定になるコインの垂直速度の絶対値上限（m/s）。
inline constexpr float kJustCoinVerticalSpeedThreshold = 2.2f;
/// @brief コイン反射1回のダメージ。
inline constexpr float kDamagePerCoin = 38.0f;
/// @brief ジャスト反射時のダメージ倍率。
inline constexpr float kJustDamageMultiplier = 2.0f;
/// @brief 空中の敵への追撃時のダメージ倍率。
inline constexpr float kAirborneDamageMultiplier = 1.6f;
/// @brief コイン反射で増えるWEAKゲージ量。
inline constexpr float kWeakGainPerCoin = 55.0f;
/// @brief ジャスト反射で増えるWEAKゲージ量。
inline constexpr float kWeakGainPerJustCoin = 100.0f;

} // namespace GameParameters
