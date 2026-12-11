/// @file EnemyHud.h
/// @brief 敵の頭上に表示するHP・WEAKゲージ等の描画。

#pragma once

class Enemy;

namespace EnemyHud {

/// @brief 敵のHPバー、WEAKゲージ、ロックオン表示を描画する。
/// @param enemy 対象の敵。
/// @param isLockedOn ロックオン対象かどうか。
void Draw(const Enemy& enemy, bool isLockedOn);

} // namespace EnemyHud
