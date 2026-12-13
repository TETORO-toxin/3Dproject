/// @file SceneLighting.h
/// @brief 方向光・点光源・シャドウマップによるシーンライティング。

#pragma once

#include "DxLib.h"

struct TuningValues;

/// @brief DxLibのライトとシャドウマップをまとめて管理する。
/// @details 同時に有効化できるライトは標準ライトを含めて3つまでのため、
///          標準ライトを方向光とし、点光源は注視点に近い2つだけを
///          ハンドルへ割り当てる。シャドウマップの作成や描画に失敗した
///          場合は影なしの従来描画へ戻し、ゲームを止めない。
namespace SceneLighting {

/// @brief 設定から方向光・環境光・点光源を適用する。
/// @param tuning 現在の設定値。
/// @param focusPosition 点光源の選択基準になる位置（通常はプレイヤー）。
/// @param elapsedSeconds 非常灯の明滅に使う経過秒。
void Apply(const TuningValues& tuning, const VECTOR& focusPosition,
           float elapsedSeconds);

/// @brief シャドウマップへの描画を開始する。
/// @details 成功したら呼び出し側が影を落とす物だけを描き、
///          EndShadowPass を呼ぶ。描画先とカメラが切り替わるため、
///          終了後は描画先を戻し、カメラを設定し直すこと。
/// @return 開始できたら true。無効・失敗時は false で、従来描画になる。
bool BeginShadowPass(const TuningValues& tuning,
                     const VECTOR& focusPosition);

/// @brief シャドウマップへの描画を終了する。
void EndShadowPass();

/// @brief 影を受ける描画の開始・終了。モデルとステージ不透明面で使う。
/// @details 有効時はライティング計算とシャドウマップ適用を入れ、
///          無効時はどちらも切って従来の頂点色描画へ戻す。
void SetReceiverEnabled(bool isEnabled);

/// @brief 動的ライティングが現在有効か。
bool IsDynamicLightingActive();

/// @brief シャドウマップが作成でき、影が実際に使える状態か。
bool IsShadowActive();

} // namespace SceneLighting
