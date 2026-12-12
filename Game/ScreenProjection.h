/// @file ScreenProjection.h
/// @brief ワールド座標を画面へ投影した結果が表示可能か判定する。

#pragma once

#include <cmath>

namespace ScreenProjection {

/// @brief 投影結果が画面内として表示できるか返す。
/// @details カメラ後方では投影座標が反転して画面内へ入り込むため、
///          カメラ前方への深度を必須とし、画面外や端へ寄る表示を除く。
inline bool IsVisible(float depth, float screenX, float screenY,
                      float screenZ, int screenWidth, int screenHeight,
                      float halfWidth, float topMargin, float bottomMargin)
{
    if (!std::isfinite(depth) || !std::isfinite(screenX) ||
        !std::isfinite(screenY) || !std::isfinite(screenZ) ||
        screenWidth <= 0 || screenHeight <= 0) {
        return false;
    }
    if (depth <= 0.35f || screenZ <= 0.0f || screenZ >= 1.0f) {
        return false;
    }
    return screenX >= halfWidth &&
           screenX <= static_cast<float>(screenWidth) - halfWidth &&
           screenY >= topMargin &&
           screenY <= static_cast<float>(screenHeight) - bottomMargin;
}

} // namespace ScreenProjection
