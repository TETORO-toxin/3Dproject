/// @file GameApplication.h
/// @brief メインループとシーン管理の所有を担う。

#pragma once

#include "../Sys/FrameLimiter.h"
#include "BootLogo.h"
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

    /// @brief 起動ロゴを流しながら初期化を段階的に進める。
    /// @return ウィンドウが閉じられた場合はfalse。
    bool RunBootLogo();

    SceneManager sceneManager_;
    BootLogo bootLogo_;
    FrameLimiter frameLimiter_{60};
    bool isFullscreen_ = false;
    int monitorCheckCounter_ = 0; ///< モニター確認の間引き用。
    // モニター移動の途中経過で何度も画面モードを変えないための状態。
    // 同じ移動先矩形を連続で観測してから一度だけ合わせ、合わせても
    // 矩形が一致しない機体では試行回数を打ち切って往復を止める。
    long pendingMonitorLeft_ = 0;
    long pendingMonitorTop_ = 0;
    long pendingMonitorRight_ = 0;
    long pendingMonitorBottom_ = 0;
    int pendingMonitorObservations_ = 0;
    long appliedMonitorLeft_ = 0;
    long appliedMonitorTop_ = 0;
    long appliedMonitorRight_ = 0;
    long appliedMonitorBottom_ = 0;
    int appliedMonitorAttempts_ = 0;
};
