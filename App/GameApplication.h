/// @file GameApplication.h
/// @brief メインループとシーン管理の所有を担う。

#pragma once

#include "../Sys/FrameLimiter.h"
#include "SceneManager.h"

/// @brief ゲームアプリケーション本体。
/// @details DxLibの初期化後に生成され、終了処理より前に破棄される。
///          フレームレートを一定に保ちながらシーンを更新する。
class GameApplication {
public:
    GameApplication() = default;

    /// @brief メインループを実行する。Escapeキーまたはウィンドウ終了で戻る。
    /// @param isTuningPreview 外部ツール用のプレビューモードで起動するか。
    /// @param isAnimationPreview アニメーションプレビューで起動するか。
    void Run(bool isTuningPreview = false, bool isAnimationPreview = false);

private:
    SceneManager sceneManager_;
    FrameLimiter frameLimiter_{60};
};
