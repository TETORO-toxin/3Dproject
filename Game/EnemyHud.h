/// @file EnemyHud.h
/// @brief 敵の頭上に表示するHP・WEAKゲージ等の描画。

#pragma once

class Enemy;

namespace EnemyHud {

/// @brief 敵のHPバー、WEAKゲージ、ロックオン表示、攻撃予告を描画する。
/// @details 画面外の敵は描画しない。ロックオン中だけ対象を囲う
///          コーナーブラケットとダイヤを表示し、攻撃の予備動作中は
///          赤い警告マーカーで知らせる。
/// @param enemy 対象の敵。
/// @param isLockedOn ロックオン対象かどうか。
void Draw(const Enemy& enemy, bool isLockedOn);

} // namespace EnemyHud
