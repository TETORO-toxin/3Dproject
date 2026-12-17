/// @file ModelBounds.h
/// @brief モデルのメッシュ範囲から実寸と当たり判定を求める。
/// @details 差し替えモデルやVRoidでも、頭上表示とカプセルが
///          見た目へ合うよう、読み込み時のメッシュ範囲を基準にする。
///          アニメーションで頭が動いても基準が揺れないよう、
///          範囲は静止状態のメッシュから一度だけ測る。

#pragma once

#include <algorithm>
#include <cmath>

#include "DxLib.h"

namespace ModelBounds {

/// @brief モデルローカル座標でのメッシュ範囲。
struct Bounds {
    bool isValid = false;
    VECTOR minimum = VGet(0.0f, 0.0f, 0.0f);
    VECTOR maximum = VGet(0.0f, 0.0f, 0.0f);
};

/// @brief 実寸から決めたカプセルと頭頂位置。
struct FittedCapsule {
    float radius = 0.45f;    ///< カプセル半径（メートル）。
    float height = 1.85f;    ///< カプセル全高（メートル）。
    float topOffset = 1.85f; ///< 足元からモデル頭頂までの高さ。
    float centerOffsetX = 0.0f; ///< モデル中心の横ずれ（スケール済み）。
    float centerOffsetZ = 0.0f; ///< モデル中心の前後ずれ（スケール済み）。
};

/// @brief 全メッシュの範囲を測る。メッシュが無ければ無効を返す。
inline Bounds Measure(int modelHandle)
{
    Bounds bounds;
    if (modelHandle == -1) {
        return bounds;
    }
    const int meshCount = MV1GetMeshNum(modelHandle);
    if (meshCount <= 0) {
        return bounds;
    }
    VECTOR minimum = VGet(1.0e9f, 1.0e9f, 1.0e9f);
    VECTOR maximum = VGet(-1.0e9f, -1.0e9f, -1.0e9f);
    for (int i = 0; i < meshCount; ++i) {
        const VECTOR meshMinimum = MV1GetMeshMinPosition(modelHandle, i);
        const VECTOR meshMaximum = MV1GetMeshMaxPosition(modelHandle, i);
        minimum.x = std::min(minimum.x, meshMinimum.x);
        minimum.y = std::min(minimum.y, meshMinimum.y);
        minimum.z = std::min(minimum.z, meshMinimum.z);
        maximum.x = std::max(maximum.x, meshMaximum.x);
        maximum.y = std::max(maximum.y, meshMaximum.y);
        maximum.z = std::max(maximum.z, meshMaximum.z);
    }
    const VECTOR size = VSub(maximum, minimum);
    // 極端に小さい／大きい範囲は、単位違いや壊れたメッシュとして弾く。
    if (size.y <= 0.001f || size.y > 100000.0f) {
        return bounds;
    }
    bounds.isValid = true;
    bounds.minimum = minimum;
    bounds.maximum = maximum;
    return bounds;
}

/// @brief 範囲と表示スケールからカプセル寸法を決める。
/// @param bounds 測ったメッシュ範囲。
/// @param scale 表示スケール。 @param offsetY 表示位置の上下オフセット。
/// @param fallbackRadius 測れない場合の半径。
/// @param fallbackHeight 測れない場合の全高。
inline FittedCapsule Fit(const Bounds& bounds, float scale, float offsetY,
                         float fallbackRadius, float fallbackHeight)
{
    FittedCapsule fitted;
    fitted.radius = fallbackRadius;
    fitted.height = fallbackHeight;
    fitted.topOffset = fallbackHeight;
    if (!bounds.isValid || scale <= 0.0f) {
        return fitted;
    }
    const VECTOR size = VSub(bounds.maximum, bounds.minimum);
    const float visualHeight = size.y * scale;
    const float width = std::abs(size.x) * scale;
    const float depth = std::abs(size.z) * scale;
    float topOffset = bounds.maximum.y * scale + offsetY;
    const float bottomOffset = bounds.minimum.y * scale + offsetY;
    // 原点が体の中心にあるモデルは、足元が範囲の下端にあるものとして
    // 頭頂を全高で数える。原点が足元にある通常のモデルはそのまま使う。
    if (bottomOffset < -visualHeight * 0.25f) {
        topOffset = visualHeight + std::max(0.0f, offsetY);
    }
    // 妥当な身長の範囲へ収め、単位違いのモデルで判定が暴れないようにする。
    // 下限は小さくし、Scaleを絞って意図的に小さくしたモデルでは
    // カプセルと頭上表示も見た目へ追従させる。
    topOffset = std::clamp(topOffset, 0.05f, 6.0f);
    fitted.topOffset = topOffset;
    fitted.height = topOffset;
    // 横幅はTポーズの腕で大きく出るため、奥行きとの幾何平均で
    // 胴体の太さへ寄せ、身長比でも上限を付ける。
    const float torsoWidth = std::sqrt(std::max(width, 0.01f) *
                                       std::max(depth, 0.01f));
    fitted.radius = std::clamp(torsoWidth * 0.58f, topOffset * 0.17f,
                               topOffset * 0.34f);
    fitted.radius = std::clamp(fitted.radius, 0.02f, 1.4f);
    fitted.radius = std::min(fitted.radius, fitted.height * 0.5f);
    fitted.centerOffsetX =
        (bounds.minimum.x + bounds.maximum.x) * 0.5f * scale;
    fitted.centerOffsetZ =
        (bounds.minimum.z + bounds.maximum.z) * 0.5f * scale;
    // 中心ずれが大きすぎる場合は原点ずれとして無視し、頭上表示が
    // モデルから離れすぎないようにする。
    const float centerLimit = std::max(0.6f, fitted.radius * 1.5f);
    fitted.centerOffsetX =
        std::clamp(fitted.centerOffsetX, -centerLimit, centerLimit);
    fitted.centerOffsetZ =
        std::clamp(fitted.centerOffsetZ, -centerLimit, centerLimit);
    return fitted;
}

} // namespace ModelBounds
