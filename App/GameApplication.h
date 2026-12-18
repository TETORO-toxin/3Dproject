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

    /// @brief メインループを実行する。タイトルの「終了」またはウィンドウ終了で戻る。
    /// @param isTuningPreview 外部ツール用のプレビューモードで起動するか。
    /// @param isAnimationPreview アニメーションプレビューで起動するか。
    /// @param isFullscreen フルスクリーン表示か。移動先モニターへ追従する。
    void Run(bool isTuningPreview = false, bool isAnimationPreview = false,
             bool isFullscreen = false);

private:
    /// @brief フルスクリーン時に、ウィンドウがあるモニター全体へ表示を合わせる。
    void FollowFullscreenMonitor();

    SceneManager sceneManager_;
    FrameLimiter frameLimiter_{60};
    bool isFullscreen_ = false;
    bool hasAppliedMonitor_ = false; ///< 適用済みモニター矩形があるか。
    int appliedMonitorLeft_ = 0;
    int appliedMonitorTop_ = 0;
    int appliedMonitorWidth_ = 0;
    int appliedMonitorHeight_ = 0;
    int monitorCheckCounter_ = 0; ///< モニター確認の間引き用。
};
