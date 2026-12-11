/// @file AudioManager.h
/// @brief コード合成したBGMと効果音の再生を管理する。

#pragma once

#include <array>
#include <cstddef>

/// @brief 効果音の種類。
enum class SoundEffect {
    Shoot,
    CoinThrow,
    CoinHit,
    Reflect,
    JustReflect,
    EnemyHit,
    EnemyKill,
    PlayerHurt,
    Dodge,
    Jump,
    Land,
    LockOn,
    WaveStart,
    MissionClear,
    GameOver,
    UiConfirm,
    EnemyShoot,
    ProjectilePass,
    StyleRankUp,
    Count,
};

/// @brief BGMの再生状態。シーンに合わせて音量をなめらかに切り替える。
enum class MusicMode {
    Title,
    Battle,
    Result,
};

/// @brief BGMと効果音を所有する音声管理クラス。
/// @details 音声ファイルは使わず、起動時に一度だけPCMを合成して
///          メモリ上のWAVとしてDxLibへ読み込ませる。読み込みに失敗した
///          ハンドルは無効として扱い、ゲーム進行には影響させない。
///          効果音は複製ハンドルをボイスプールとして使い、同じ音が
///          連射などで重なりすぎないよう同時再生数と間隔を制限する。
class AudioManager {
public:
    AudioManager() = default;
    ~AudioManager();

    AudioManager(const AudioManager&) = delete;
    AudioManager& operator=(const AudioManager&) = delete;

    /// @brief 全ての音を合成して読み込む。二度目以降は何もしない。
    void Initialize();

    /// @brief BGM音量のフェードと、効果音の再生間隔判定を進める。
    /// @param deltaTime 実時間の経過秒。
    /// @param mode 現在のシーンに対応するBGM状態。
    /// @param slowMotionRate スローモーションの強さ（0.0〜1.0）。
    void Update(float deltaTime, MusicMode mode, float slowMotionRate);

    /// @brief 効果音を1回再生する。間隔制限に掛かった場合は鳴らさない。
    /// @param effect 効果音の種類。
    /// @param volumeScale 個別の音量倍率（0.0〜1.0）。
    void Play(SoundEffect effect, float volumeScale = 1.0f);

    /// @brief ミュートを切り替える。
    void ToggleMute() { isMuted_ = !isMuted_; }
    bool IsMuted() const { return isMuted_; }

    /// @brief マスター音量を設定する（0.0〜1.0）。
    void SetMasterVolume(float volume);
    float GetMasterVolume() const { return masterVolume_; }

private:
    /// @brief 効果音1種類分のボイスプール。
    struct EffectVoicePool {
        static constexpr int kMaxVoices = 4;
        std::array<int, kMaxVoices> handles = {-1, -1, -1, -1};
        int voiceCount = 0;
        int nextVoiceIndex = 0;
        float baseVolume = 0.5f;
        float minimumIntervalSeconds = 0.0f;
        float lastPlayedSeconds = -10.0f;
    };

    void LoadMusic();
    void LoadEffects();
    void ApplyMusicVolumes();
    void ReleaseAll();

    bool isInitialized_ = false;
    bool isMuted_ = false;
    float masterVolume_ = 0.8f;
    float elapsedSeconds_ = 0.0f;

    // タイトル用と戦闘用は同じ進行で同期再生し、音量だけで切り替える。
    int titleMusicHandle_ = -1;
    int battleMusicHandle_ = -1;
    float titleMusicVolume_ = 0.0f;
    float battleMusicVolume_ = 0.0f;

    std::array<EffectVoicePool, static_cast<std::size_t>(SoundEffect::Count)>
        effectPools_{};
};
