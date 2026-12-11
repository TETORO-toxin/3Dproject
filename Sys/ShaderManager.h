/// @file ShaderManager.h
/// @brief ポストプロセス用ピクセルシェーダーの読み込みと適用。

#pragma once

class TuningConfig;

/// @brief 画面全体へピクセルシェーダーを掛ける入口。
/// @details DxLibが読み込むのはコンパイル済み .pso バイナリで、
///          .hlsl ソースはそのままでは読み込めない。設定が .hlsl を
///          指している場合は同名の .pso を探す。無効・読み込み失敗時は
///          従来描画のまま進み、ゲームを止めない。
class ShaderManager {
public:
    ShaderManager() = default;
    ~ShaderManager();

    ShaderManager(const ShaderManager&) = delete;
    ShaderManager& operator=(const ShaderManager&) = delete;

    /// @brief 設定を借用し、有効ならシェーダーの読み込みを試みる。
    void Initialize(const TuningConfig& tuningConfig);

    /// @brief シェーダーを読み直す。プレビューの再読み込みで使う。
    void Reload(const TuningConfig& tuningConfig);

    /// @brief プレビューでのオン／オフ比較用の一時切り替え。
    void SetPreviewOverride(bool isEnabled) { isPreviewOverride_ = isEnabled; }
    bool IsPreviewOverrideEnabled() const { return isPreviewOverride_; }

    /// @brief 描画開始。シェーダーを使う場合はオフスクリーンへ切り替える。
    /// @return オフスクリーン描画を開始したら true。
    bool BeginFrame();

    /// @brief 描画終了。オフスクリーンをシェーダー付きで画面へ出す。
    void EndFrame(float elapsedSeconds);

    /// @brief シェーダーが実際に使える状態か。
    bool IsActive() const;

private:
    void ReleaseResources();

    const TuningConfig* tuningConfig_ = nullptr; ///< 借用。所有者はSceneManager。
    int pixelShaderHandle_ = -1;
    int constantBufferHandle_ = -1;
    int screenHandle_ = -1;
    int screenWidth_ = 0;
    int screenHeight_ = 0;
    bool isFrameStarted_ = false;
    bool isPreviewOverride_ = true;
};
