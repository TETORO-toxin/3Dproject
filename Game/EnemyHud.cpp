/// @file EnemyHud.cpp
/// @brief 敵HUDの描画実装。

#include "EnemyHud.h"

#include <algorithm>

#include "Enemy.h"

namespace EnemyHud {

void Draw(const Enemy& enemy, bool isLockedOn)
{
    if (enemy.IsDead()) {
        return;
    }
    const VECTOR headPosition = VAdd(enemy.GetPosition(), VGet(0.0f, 2.0f, 0.0f));
    const VECTOR screenPosition = ConvWorldPosToScreenPos(headPosition);
    const int centerX = static_cast<int>(screenPosition.x);
    const int centerY = static_cast<int>(screenPosition.y);
    constexpr int kBarHalfWidth = 30;
    constexpr int kBarWidth = kBarHalfWidth * 2;

    const float hitPointRate = enemy.GetMaxHitPoints() > 0.0f
                                   ? std::clamp(enemy.GetHitPoints() /
                                                    enemy.GetMaxHitPoints(),
                                                0.0f, 1.0f)
                                   : 0.0f;
    DrawBox(centerX - kBarHalfWidth, centerY - 48, centerX + kBarHalfWidth, centerY - 44,
            GetColor(40, 40, 40), TRUE);
    DrawBox(centerX - kBarHalfWidth, centerY - 48,
            centerX - kBarHalfWidth + static_cast<int>(kBarWidth * hitPointRate),
            centerY - 44, GetColor(80, 220, 120), TRUE);

    const float weakRate = std::clamp(enemy.GetWeakGauge() / 100.0f, 0.0f, 1.0f);
    DrawBox(centerX - kBarHalfWidth, centerY - 40, centerX + kBarHalfWidth, centerY - 36,
            GetColor(40, 40, 40), TRUE);
    DrawBox(centerX - kBarHalfWidth, centerY - 40,
            centerX - kBarHalfWidth + static_cast<int>(kBarWidth * weakRate),
            centerY - 36, GetColor(0, 180, 255), TRUE);

    if (isLockedOn) {
        DrawCircle(centerX, centerY - 60, 12, GetColor(255, 0, 0), FALSE, 2);
    }
}

} // namespace EnemyHud
