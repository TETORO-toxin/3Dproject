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
    float modelPitchOffsetDegrees = 0.0f; ///< 横倒し補正（前後）。
    float modelRollOffsetDegrees = 0.0f;  ///< 横倒し補正（左右）。
};

/// @brief コマンドラインからモデルプレビュー生成の引数を読み取る。
/// @param commandLine WinMainへ渡されたコマンドライン。
/// @param request 読み取った引数の格納先。
/// @return 生成モードの引数が揃っている場合はtrue。
bool ParseModelPreviewRequest(const char* commandLine,
                              ModelPreviewRequest& request);

/// @brief 生成結果を出力ファイル隣の .log へ書く（エディタ表示用）。
/// @param outputPath 生成先ファイルのパス。
/// @param resultCode 終了コード。
/// @param detail 理由の説明。
void WriteGenerationLog(const std::string& outputPath, int resultCode,
                        const std::string& detail);

/// @brief モデルを描画してPNGへ保存する。DxLib初期化後に呼ぶ。
/// @param request 生成条件。
/// @return 成功した場合は0、失敗した場合は0以外。
int RenderModelPreview(const ModelPreviewRequest& request);

/// @brief モデルメッシュ書き出しの引数。
struct ModelMeshExportRequest {
    std::string modelPath;
    std::string outputPath;
    std::string animationPath;
    float animationTimeSeconds = 0.0f;
};

/// @brief コマンドラインからモデルメッシュ書き出しの引数を読み取る。
/// @param commandLine WinMainへ渡されたコマンドライン。
/// @param request 読み取った引数の格納先。
/// @return 書き出しモードの引数が揃っている場合はtrue。
bool ParseModelMeshExportRequest(const char* commandLine,
                                 ModelMeshExportRequest& request);

/// @brief モデルの三角形リストをJSONへ書き出す。DxLib初期化後に呼ぶ。
/// @param request 書き出し条件。アニメーション指定時はそのポーズになる。
/// @return 成功した場合は0、失敗した場合は0以外。
int ExportModelMesh(const ModelMeshExportRequest& request);
