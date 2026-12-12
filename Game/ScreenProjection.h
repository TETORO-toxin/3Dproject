/// @file ScreenProjection.h
/// @brief ワールド座標を画面へ投影した結果が表示可能か判定する。

#pragma once

#include <cmath>

namespace ScreenProjection {

/// @brief 投影結果が画面内として表示できるか返す。
/// @details カメラ後方では投影座標が反転して画面内へ入り込むため、
///          カメラ前方への深度を必須とし、画面外や端へ寄る表示を除く。
inline bool IsVisible(float depth, float screenX, float screenY,
                      int screenWidth, int screenHeight)
{
    if (!std::isfinite(depth) || !std::isfinite(screenX) ||
        !std::isfinite(screenY) || screenWidth <= 0 || screenHeight <= 0) {
        return false;
    }
    // ConvWorldPosToScreenPos の z は 0..1 の表示可否ではないため使わない。
    // カメラ前方深度と、投影中心が画面内にあるかだけで判定する。
    // パネルが画面端へ少しはみ出す場合は、呼び出し側で画面内へ寄せる。
    return depth > 0.35f && screenX >= 0.0f &&
           screenX <= static_cast<float>(screenWidth) && screenY >= 0.0f &&
           screenY <= static_cast<float>(screenHeight);
}

} // namespace ScreenProjection
