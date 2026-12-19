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

/// @brief モデル空間の点を倒れ補正（ピッチ→ロール）で回す。
/// @details DxLibの行列（行ベクトル）の回転方向に合わせる。
///          頭が奥（+Z）へ倒れたモデルはピッチ-90度で起き上がり、
///          頭が右（+X）へ倒れたモデルはロール+90度で起き上がる。
inline VECTOR RotateCorrectionPoint(const VECTOR& point,
                                    float pitchRadians,
                                    float rollRadians)
{
    const float pitchCosine = std::cos(pitchRadians);
    const float pitchSine = std::sin(pitchRadians);
    VECTOR rotated = VGet(
        point.x,
        point.y * pitchCosine - point.z * pitchSine,
        point.y * pitchSine + point.z * pitchCosine);
    const float rollCosine = std::cos(rollRadians);
    const float rollSine = std::sin(rollRadians);
    rotated = VGet(rotated.x * rollCosine - rotated.y * rollSine,
                   rotated.x * rollSine + rotated.y * rollCosine,
                   rotated.z);
    return rotated;
}

/// @brief 倒れ補正の後にヨーを掛けた点を求める。
inline VECTOR RotateModelPoint(const VECTOR& point, float pitchRadians,
                               float yawRadians, float rollRadians)
{
    const VECTOR corrected =
        RotateCorrectionPoint(point, pitchRadians, rollRadians);
    const float yawCosine = std::cos(yawRadians);
    const float yawSine = std::sin(yawRadians);
    return VGet(corrected.x * yawCosine + corrected.z * yawSine,
                corrected.y,
                -corrected.x * yawSine + corrected.z * yawCosine);
}

/// @brief モデル描画用の行列を作る。
/// @details 拡縮→ピッチ→ロール→ヨー→平行移動の順に掛ける。
///          倒れ補正をヨーより先にモデル空間で回すため、敵が
///          向きを変えても横倒しの直り方が変わらない。オイラー角の
///          一括指定ではこの順序を保証できないため行列で作る。
inline MATRIX ComposeModelMatrix(const VECTOR& position, float scale,
                                 float pitchRadians, float yawRadians,
                                 float rollRadians)
{
    MATRIX matrix = MGetIdent();
    matrix.m[0][0] = scale;
    matrix.m[1][1] = scale;
    matrix.m[2][2] = scale;
    matrix = MMult(matrix, MGetRotX(pitchRadians));
    matrix = MMult(matrix, MGetRotZ(rollRadians));
    matrix = MMult(matrix, MGetRotY(yawRadians));
    matrix.m[3][0] = position.x;
    matrix.m[3][1] = position.y;
    matrix.m[3][2] = position.z;
    return matrix;
}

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
    if (!std::isfinite(minimum.x) || !std::isfinite(minimum.y) ||
        !std::isfinite(minimum.z) || !std::isfinite(maximum.x) ||
        !std::isfinite(maximum.y) || !std::isfinite(maximum.z)) {
        return bounds;
    }
    const VECTOR size = VSub(maximum, minimum);
    if (!std::isfinite(size.x) || !std::isfinite(size.y) ||
        !std::isfinite(size.z)) {
        return bounds;
    }
    // 極端に小さい／大きい範囲は、単位違いや壊れたメッシュとして弾く。
    // 横倒しモデルでは高さ方向がY以外になるため、最大辺で判定する。
    const float largestExtent =
        std::max({std::abs(size.x), std::abs(size.y), std::abs(size.z)});
    // 単位が極端に大きいモデル（ビューアで通常モデルよりかなり
    // 大きく表示されるもの）も、実寸から適正倍率を求められるよう
    // 測定自体は広い範囲で受ける。判定側はFitの上限で止まる。
    if (largestExtent <= 0.001f || largestExtent > 10000000.0f) {
        return bounds;
    }
    bounds.isValid = true;
    bounds.minimum = minimum;
    bounds.maximum = maximum;
    return bounds;
}

/// @brief 倒れ補正後の見た目の身長（メートル）を求める。
/// @details 横倒しモデルでは高さ方向がY以外になるため、範囲の
///          8隅を倒れ補正で回してからY方向の広がりを測る。
/// @return 測れない場合は0。
inline float VisualHeight(const Bounds& bounds, float scale,
                          float pitchRadians = 0.0f,
                          float rollRadians = 0.0f)
{
    if (!bounds.isValid || !std::isfinite(scale) || scale <= 0.0f ||
        !std::isfinite(pitchRadians) || !std::isfinite(rollRadians)) {
        return 0.0f;
    }
    float minimumY = 1.0e18f;
    float maximumY = -1.0e18f;
    for (int corner = 0; corner < 8; ++corner) {
        const VECTOR point = VGet(
            (corner & 1) != 0 ? bounds.maximum.x : bounds.minimum.x,
            (corner & 2) != 0 ? bounds.maximum.y : bounds.minimum.y,
            (corner & 4) != 0 ? bounds.maximum.z : bounds.minimum.z);
        const VECTOR rotated =
            RotateCorrectionPoint(point, pitchRadians, rollRadians);
        minimumY = std::min(minimumY, rotated.y);
        maximumY = std::max(maximumY, rotated.y);
    }
    const float height = (maximumY - minimumY) * scale;
    return std::isfinite(height) && height > 0.0f ? height : 0.0f;
}

/// @brief 範囲と表示スケールからカプセル寸法を決める。
/// @param bounds 測ったメッシュ範囲。
/// @param scale 表示スケール。 @param offsetY 表示位置の上下オフセット。
/// @param fallbackRadius 測れない場合の半径。
/// @param fallbackHeight 測れない場合の全高。
/// @param pitchRadians 倒れ補正のピッチ。回転後の実寸で測る。
/// @param rollRadians 倒れ補正のロール。回転後の実寸で測る。
inline FittedCapsule Fit(const Bounds& bounds, float scale, float offsetY,
                         float fallbackRadius, float fallbackHeight,
                         float pitchRadians = 0.0f,
                         float rollRadians = 0.0f)
{
    FittedCapsule fitted;
    fitted.radius = fallbackRadius;
    fitted.height = fallbackHeight;
    fitted.topOffset = fallbackHeight;
    if (!bounds.isValid || scale <= 0.0f) {
        return fitted;
    }
    // 横倒しを起こした後の見た目へカプセルと頭上表示を合わせるため、
    // 範囲の8隅を倒れ補正で回してから軸並行の範囲を取り直す。
    Bounds rotatedBounds = bounds;
    if (pitchRadians != 0.0f || rollRadians != 0.0f) {
        VECTOR rotatedMinimum = VGet(1.0e9f, 1.0e9f, 1.0e9f);
        VECTOR rotatedMaximum = VGet(-1.0e9f, -1.0e9f, -1.0e9f);
        for (int corner = 0; corner < 8; ++corner) {
            const VECTOR point = VGet(
                (corner & 1) != 0 ? bounds.maximum.x : bounds.minimum.x,
                (corner & 2) != 0 ? bounds.maximum.y : bounds.minimum.y,
                (corner & 4) != 0 ? bounds.maximum.z : bounds.minimum.z);
            const VECTOR rotated = RotateCorrectionPoint(
                point, pitchRadians, rollRadians);
            rotatedMinimum.x = std::min(rotatedMinimum.x, rotated.x);
            rotatedMinimum.y = std::min(rotatedMinimum.y, rotated.y);
            rotatedMinimum.z = std::min(rotatedMinimum.z, rotated.z);
            rotatedMaximum.x = std::max(rotatedMaximum.x, rotated.x);
            rotatedMaximum.y = std::max(rotatedMaximum.y, rotated.y);
            rotatedMaximum.z = std::max(rotatedMaximum.z, rotated.z);
        }
        rotatedBounds.minimum = rotatedMinimum;
        rotatedBounds.maximum = rotatedMaximum;
    }
    const VECTOR size = VSub(rotatedBounds.maximum, rotatedBounds.minimum);
    const float visualHeight = size.y * scale;
    const float width = std::abs(size.x) * scale;
    const float depth = std::abs(size.z) * scale;
    float topOffset = rotatedBounds.maximum.y * scale + offsetY;
    const float bottomOffset = rotatedBounds.minimum.y * scale + offsetY;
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
        (rotatedBounds.minimum.x + rotatedBounds.maximum.x) * 0.5f * scale;
    fitted.centerOffsetZ =
        (rotatedBounds.minimum.z + rotatedBounds.maximum.z) * 0.5f * scale;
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
