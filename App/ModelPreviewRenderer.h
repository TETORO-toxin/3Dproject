/// @file ModelPreviewRenderer.h
/// @brief 外部エディタ用のモデルプレビュー画像生成。

#pragma once

#include <string>

/// @brief モデルプレビュー生成の引数。
struct ModelPreviewRequest {
    std::string modelPath;
    std::string outputPath;
    float yawDegrees = 0.0f;
    float pitchDegrees = 20.0f;
    std::string animationPath;
    float animationTimeSeconds = 0.0f;
    float modelYawOffsetDegrees = 0.0f;
};

/// @brief コマンドラインからモデルプレビュー生成の引数を読み取る。
/// @param commandLine WinMainへ渡されたコマンドライン。
/// @param request 読み取った引数の格納先。
/// @return 生成モードの引数が揃っている場合はtrue。
bool ParseModelPreviewRequest(const char* commandLine,
                              ModelPreviewRequest& request);

/// @brief モデルを描画してPNGへ保存する。DxLib初期化後に呼ぶ。
/// @param request 生成条件。
/// @return 成功した場合は0、失敗した場合は0以外。
int RenderModelPreview(const ModelPreviewRequest& request);
