/// @file AnimationAttach.h
/// @brief アニメーションのボーン照合とルート移動の正規化。

#pragma once

#include "DxLib.h"

/// @brief 本体モデルとアニメーションモデルのボーン名照合結果。
struct AnimationBoneMatch {
    int matchedCount = 0; ///< 名前が一致した主要ボーン数。
    int totalCount = 0;   ///< アニメーション側で見つかった主要ボーン数。
    /// @brief 動きとして使えるか。
    /// @details 主要ボーンが十分見つかり、半数未満しか一致しない場合は
    ///          別リグのアニメーションとみなして使わない。既知の名前が
    ///          見つからないモデルは判定できないため、従来どおり使う。
    bool isUsable = true;
    int baseHipsFrameIndex = -1; ///< 本体側の腰フレーム番号。
    VECTOR baseHipsRestPosition = VGet(0.0f, 0.0f, 0.0f); ///< 本体の腰の静止位置。
    float hipsHeightRatio = 1.0f; ///< 本体の腰高さ／アニメーションの腰高さ。
};

/// @brief ボーン名を照合し、腰の高さ比を求める。
/// @param baseModelHandle 本体モデルのハンドル。
/// @param animationModelHandle アニメーションモデルのハンドル。
AnimationBoneMatch EvaluateAnimationBoneMatch(int baseModelHandle,
                                              int animationModelHandle);

/// @brief ルート／腰の移動を打ち消す描画位置の補正量を求める。
/// @details 水平移動はその場再生として全て打ち消し、上下動は腰高さ比で
///          正規化した分だけ残す。単位違い（cmとm等）で腰が大きく
///          ずれている場合も、足が地面から離れないようにする。
/// @param baseModelHandle 本体モデルのハンドル。
/// @param match アタッチ時に求めた照合結果。
/// @param modelScale 描画時のモデルスケール。
/// @param modelYawRadians 描画時のモデルヨー角（ラジアン）。
/// @return ワールド座標での補正量。補正不要ならゼロベクトル。
VECTOR CalculateRootMotionCorrection(int baseModelHandle,
                                     const AnimationBoneMatch& match,
                                     float modelScale,
                                     float modelYawRadians);

/// @brief 補正量を滑らかに追従させる。震えを防ぐため急変させない。
/// @param current 現在の補正量。
/// @param target 目標の補正量。
/// @param deltaTime 経過秒。
VECTOR SmoothRootMotionCorrection(const VECTOR& current,
                                  const VECTOR& target,
                                  float deltaTime);
