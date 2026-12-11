/// @file TitleScene.h
/// @brief タイトル画面の3D背景と開始入力を扱う。

#pragma once

#include <random>
#include <vector>

#include "DxLib.h"

class TuningConfig;

struct InputState;

/// @brief タイトル画面。
/// @details 通路状の3D背景を手続き生成して描画し、走査線とノイズを重ねる。
///          描画先グラフィックとフォントは本クラスが所有し、破棄時に解放する。
class TitleScene {
public:
    TitleScene() = default;
    ~TitleScene();

    TitleScene(const TitleScene&) = delete;
    TitleScene& operator=(const TitleScene&) = delete;

    /// @brief 描画リソースを作成し、タイトル用の描画設定を行う。
    void Initialize();

    /// @brief 外部設定を借用する。タイトル文字の見た目に使う。
    void SetTuningConfig(const TuningConfig* tuningConfig)
    {
        tuningConfig_ = tuningConfig;
    }

    /// @brief アニメーション時刻を進め、開始入力を受け付ける。
    /// @param deltaTime 実時間の経過秒。
    /// @param input このフレームの入力状態。
    /// @return 開始が要求された場合はtrue。
    bool Update(float deltaTime, const InputState& input);

    /// @brief タイトル画面を描画する。
    void Draw();

    /// @brief 開始要求とアニメーション時刻を初期状態へ戻す。
    void Reset();

private:
    const TuningConfig* tuningConfig_ = nullptr; ///< 借用。
    int sceneGraphHandle_ = -1;
    int titleFontHandle_ = -1;
    int subFontHandle_ = -1;
    int screenWidth_ = 1280;
    int screenHeight_ = 720;

    float elapsedSeconds_ = 0.0f;
    bool isStartRequested_ = false;
    std::vector<VERTEX3D> geometry_;
    std::mt19937 randomEngine_{12345};
};
