/// @file ShaderManager.h
/// @brief ポストプロセス（ブルーム、色収差、色調補正など）の描画と演出連動。

#pragma once

class TuningConfig;

/// @brief 画面全体へのポストプロセスを担う。
/// @details 3D世界を一度レンダーターゲットへ描き、合成して裏画面へ出す。
///          UIは合成の後に描くため、文字やロゴは効果の影響を受けない。
///          ブルームは縮小バッファとガウスフィルタと加算合成で作るため、
///          コンパイル済みシェーダーが無くても効く。色収差・色調補正・
///          グレイン・歪みは .pso がある場合はピクセルシェーダーで、
///          無い場合は近似描画で出す。失敗時は従来描画へ戻し、落とさない。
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

    /// @brief 画面モード変更後にバッファとシェーダーを作り直させる。
    /// @details MakeScreenのレンダーターゲットは画面モード変更で
    ///          復元されないことがある。解放しておき、次の描画で
    ///          現在の解像度に合わせて確保し直す。
    void OnScreenModeChanged();

    /// @brief プレビューでのオン／オフ比較用の一時切り替え。
    void SetPreviewOverride(bool isEnabled) { isPreviewOverride_ = isEnabled; }
    bool IsPreviewOverrideEnabled() const { return isPreviewOverride_; }

    /// @brief 演出量の減衰とスローモーション量の追従を進める。
    /// @param deltaTime 実時間の経過秒。
    /// @param slowMotionAmount 0.0〜1.0。コインのスローモーション中に上げる。
    void UpdateEffects(float deltaTime, float slowMotionAmount,
                       float aimAmount = 0.0f, float motionAmount = 0.0f);

    /// @brief ジャスト反射の演出。色収差とブルーム増強とフラッシュ。
    void TriggerJustEffect();
    /// @brief 被弾の演出。赤い周辺フラッシュ。
    /// @param damageRatio 最大HPに対するダメージ割合。
    void TriggerDamageEffect(float damageRatio);
    /// @brief スタイルランク上昇の演出。短い発光。
    void TriggerStyleRankEffect();
    /// @brief ロゴ着地やモード決定の演出。金色の発光と軽い歪み。
    void TriggerTitleAccentEffect();

    /// @brief 世界描画の開始。ポストプロセスを使う場合はレンダーターゲットへ切り替える。
    /// @return レンダーターゲット描画を開始したら true。
    bool BeginFrame();

    /// @brief 描画先を世界描画用へ戻す。シャドウマップ描画の後で使う。
    /// @details シャドウマップ描画は描画先を切り替えるため、ポストプロセス
    ///          使用中はレンダーターゲットへ、そうでなければ裏画面へ戻す。
    void RestoreWorldDrawScreen();

    /// @brief 世界描画を合成して裏画面へ出す。以後のUI描画は効果を受けない。
    /// @details 既に合成済み、または開始していない場合は何もしない。
    void CompositeWorld();

    /// @brief フレーム終了。未合成ならここで合成する（UIも効果を受ける従来経路）。
    void EndFrame(float elapsedSeconds);

    /// @brief ポストプロセスが実際に使える状態か。
    bool IsActive() const;

    /// @brief コンパイル済みシェーダーが読み込めているか。切り分け表示用。
    bool IsShaderLoaded() const { return pixelShaderHandle_ != -1; }

private:
    void ReleaseResources();
    bool EnsureBuffers(int width, int height);
    void DrawBloom(int width, int height, float strength);
    void DrawFallbackGrade(int width, int height);
    void DrawVignetteAndFlash(int width, int height);
    void DrawGrain(int width, int height, float strength);
    void DrawDepthOfField(int width, int height, float strength);
    void DrawMotionAfterimage(int width, int height, float strength);
    void DrawSharpenFallback(int width, int height, float strength);

    const TuningConfig* tuningConfig_ = nullptr; ///< 借用。所有者はSceneManager。
    int pixelShaderHandle_ = -1;
    int constantBufferHandle_ = -1;
    int screenHandle_ = -1;
    int bloomHandle_ = -1;
    int bloomSmallHandle_ = -1;
    int bloomTinyHandle_ = -1;
    int screenWidth_ = 0;
    int screenHeight_ = 0;
    int bloomWidth_ = 0;
    int antiAliasingSamples_ = -1; ///< 現在の世界描画先のマルチサンプル数。
    int bloomHeight_ = 0;
    bool isFrameStarted_ = false;
    bool isComposited_ = false;
    bool isPreviewOverride_ = true;
    bool hasLoggedFallback_ = false;

    // 演出量。いずれも0で無効、時間で減衰する。
    float elapsedSeconds_ = 0.0f;
    float chromaticPulse_ = 0.0f;
    float bloomPulse_ = 0.0f;
    float flashAmount_ = 0.0f;
    float flashRed_ = 1.0f;
    float flashGreen_ = 0.95f;
    float flashBlue_ = 0.8f;
    float damageAmount_ = 0.0f;
    float distortionPulse_ = 0.0f;
    float invertAmount_ = 0.0f; ///< ジャスト時の色反転量。
    float slowMotionAmount_ = 0.0f;
    float aimAmount_ = 0.0f;    ///< 構え具合。被写界深度に使う。
    float motionAmount_ = 0.0f; ///< 回避・高速移動量。残像に使う。
    int previousScreenHandle_ = -1; ///< 残像用の前フレーム像。
    float smoothedFrameRate_ = 0.0f;
    int autoQualityLevel_ = 2; ///< 自動軽量化で落とす段数。2が上限。
    float autoQualityCooldown_ = 0.0f; ///< 段数変更後の再判定待ち秒。往復を防ぐ。
};
