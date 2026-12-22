/// @file BootLogo.h
/// @brief 起動直後のロゴアニメーションを描く。

#pragma once

class AudioManager;
class TuningConfig;

/// @brief 起動ロゴアニメーション。
/// @details 暗い画面にコインが跳ね、金の軌跡が個人ロゴ「TETORO-toxin」
///          の輪郭付近をなぞり、最後にロゴが光ってタイトルへ進む。
///          表示している間、初期化はSceneManager::StepInitializeで
///          段階的に進める。ロゴ画像は埋め込み画像をそのまま使う。
class BootLogo {
public:
    BootLogo() = default;
    ~BootLogo();

    BootLogo(const BootLogo&) = delete;
    BootLogo& operator=(const BootLogo&) = delete;

    /// @brief ロゴ画像を読み込み、アニメーションを開始できる状態にする。
    /// @param tuningConfig 設定。所有者はSceneManager。表示時間に使う。
    /// @param audioManager 効果音の再生先。所有者はSceneManager。
    void Initialize(const TuningConfig& tuningConfig,
                    AudioManager& audioManager);

    /// @brief 経過時間を進め、節目の効果音を鳴らす。
    /// @param deltaTime 実時間の経過秒。
    void Update(float deltaTime);

    /// @brief 現在の経過時間でアニメーションを描く。
    /// @param loadProgress 初期化の進み具合（0.0〜1.0）。
    /// @param isLoading 初期化がまだ終わっていないか。
    void Draw(float loadProgress, bool isLoading) const;

    /// @brief ロゴ画像を解放する。タイトルへ進んだら呼ぶ。
    void Release();

    /// @brief 画面モード変更後にロゴ画像を作り直す。
    /// @details メモリから作った画像は画面モード変更で復元されない
    ///          ことがある。表示中でなければ何もしない。
    void ReloadGraph();

    /// @brief アニメーション開始からの経過秒。
    float ElapsedSeconds() const { return elapsedSeconds_; }

private:
    const TuningConfig* tuningConfig_ = nullptr; ///< 借用。
    AudioManager* audioManager_ = nullptr;       ///< 借用。
    int logoGraphHandle_ = -1;
    int logoWidth_ = 0;
    int logoHeight_ = 0;
    float elapsedSeconds_ = 0.0f;
    float durationSeconds_ = 2.0f;
    int nextSoundIndex_ = 0; ///< 次に鳴らす節目音の位置。
};
