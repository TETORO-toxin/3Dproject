/// @file AudioManager.h
/// @brief コード合成したBGMと効果音の再生を管理する。

#pragma once

#include <array>
#include <cstddef>

class TuningConfig;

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
    Aim,
    DryFire,
    ReloadStart,
    ReloadComplete,
    CoinOmen1, ///< ジャスト予兆音（1音目）。
    CoinOmen2, ///< ジャスト予兆音（2音目）。
    CoinOmen3, ///< ジャスト予兆音（3音目）。
    CoinOmen4, ///< ジャスト予兆音（4音目）。
    CoinOmen5, ///< ジャスト予兆音（5音目）。
    CoinShatter,        ///< コインが砕ける音。
    CoinShardImpact,    ///< 破片が降り注ぐ着弾音。
    CoinPlace,          ///< 置きコインを置く音。
    CoinExplosion,      ///< 置きコイン起爆音。
    CoinChainExplosion, ///< 誘爆音。
    WeakMark,           ///< 弱点マーク付与音。
    BulletReflect,      ///< 敵弾を跳ね返す音。
    TitleIntroShoot,   ///< 起動アニメーションの銃声。
    TitleIntroReflect, ///< 起動アニメーションのコイン反射。
    TitleLogoLand,     ///< ロゴ着地。
    MenuMove,          ///< メニュー移動。
    MenuConfirm,       ///< メニュー決定。
    MenuCancel,        ///< メニューキャンセル／戻る。
    ModeSelect,        ///< モード決定。
    LoadingStart,      ///< ロード開始。
    LoadingComplete,   ///< ロード完了。
    BattleStart,       ///< 戦闘開始。
    JustShot,          ///< ジャスト発射音（重低音＋金属貫通）。
    CoinReloadSuccess, ///< コイン専用リロード成功の装填音。
    Count,
};

/// @brief 英語ボイスの状況。
enum class VoiceLine {
    CoinThrow,
    Ricochet,
    Just,
    PlacedDetonate,
    WeakMark,
    BulletReflect,
    Hurt,
    EnemyDown,
    MeleeCharge,
    ShooterLock,
    BruteShockwave,
    ShieldBlock,
    ShieldBreak,
    BossDown,
    BossRecover,
    Count,
};

/// @brief ボイスの話者。字幕の色分けに使う。
enum class VoiceSpeaker {
    Player,
    Enemy,
    Boss,
};

/// @brief BGMの再生状態。シーンに合わせて音量をなめらかに切り替える。
enum class MusicMode {
    Title,
    Battle,
    Result,
};

/// @brief BGMと効果音を所有する音声管理クラス。
/// @details 既定では起動時に一度だけPCMを合成してメモリ上のWAVとして
///          DxLibへ読み込ませる。設定で音声ファイルが指定された項目は
///          そのファイルを使い、読み込みに失敗した場合は合成音へ戻す。
///          効果音は複製ハンドルをボイスプールとして使い、同じ音が
///          連射などで重なりすぎないよう同時再生数と間隔を制限する。
class AudioManager {
public:
    AudioManager() = default;
    ~AudioManager();

    AudioManager(const AudioManager&) = delete;
    AudioManager& operator=(const AudioManager&) = delete;

    /// @brief 全ての音を読み込む。二度目以降は何もしない。
    /// @param tuningConfig 外部設定。所有者はSceneManager。音量は実行中に反映される。
    void Initialize(const TuningConfig& tuningConfig);

    /// @brief 音声ファイルを読み直す。プレビューの再読み込みで使う。
    void Reload(const TuningConfig& tuningConfig);

    /// @brief BGM音量のフェードと、効果音の再生間隔判定を進める。
    /// @param deltaTime 実時間の経過秒。
    /// @param mode 現在のシーンに対応するBGM状態。
    /// @param slowMotionRate スローモーションの強さ（0.0〜1.0）。
    void Update(float deltaTime, MusicMode mode, float slowMotionRate);

    /// @brief 効果音を1回再生する。間隔制限に掛かった場合は鳴らさない。
    /// @param effect 効果音の種類。
    /// @param volumeScale 個別の音量倍率（0.0〜1.0）。
    /// @param pitchScale 再生ピッチ倍率。1.0が元の高さ。
    void Play(SoundEffect effect, float volumeScale = 1.0f,
              float pitchScale = 1.0f);

    /// @brief 状況に応じた英語ボイスを再生し、日本語字幕を出す。
    /// @details 優先度の低いボイスは再生中のボイスへ割り込まない。
    ///          頻出する状況は状況ごとの間隔で間引く。
    void PlayVoice(VoiceLine line);

    /// @brief 敵ボイスを発生位置つきで再生する。
    /// @details 聞き手の向きから左右パンと距離減衰を付け、敵の方向が
    ///          分かるようにする。プレイヤーボイスが最優先で、敵ボイスは
    ///          再生中なら後回しにされ、保持時間を過ぎたら破棄される。
    void PlayVoiceAt(VoiceLine line, float sourceX, float sourceZ,
                     float listenerX, float listenerZ, float forwardX,
                     float forwardZ);

    /// @brief 表示中の字幕。無ければnullptr。
    const char* GetSubtitleText() const;
    /// @brief 表示中の字幕の話者。
    VoiceSpeaker GetSubtitleSpeaker() const { return subtitleSpeaker_; }

    /// @brief 希望する遅延を、BGM（152BPM）の16分音符グリッドへ寄せた
    ///        遅延へ量子化する。予兆音のテンポ同期に使う。
    /// @param desiredDelaySeconds 本来鳴らしたいまでの秒数。
    /// @return グリッド上の時刻までの秒数（0以上）。
    float QuantizeDelayToBeat(float desiredDelaySeconds) const;

    /// @brief 16分音符1つ分の秒数。予兆音の間隔の量子化に使う。
    float SixteenthNoteSeconds() const;

    /// @brief BGMと効果音を全て停止する。ゲーム終了時に呼ぶ。
    void StopAll();

    /// @brief ミュートを切り替える。
    void ToggleMute() { isMuted_ = !isMuted_; }
    bool IsMuted() const { return isMuted_; }

    /// @brief マスター音量を設定する（0.0〜1.0）。
    void SetMasterVolume(float volume);
    float GetMasterVolume() const { return masterVolume_; }
    /// @brief 全体・BGM・SEの音量（各0.0〜1.0）をまとめて設定する。
    void SetVolumes(float master, float bgm, float se);

private:
    /// @brief 効果音1種類分のボイスプール。
    struct EffectVoicePool {
        static constexpr int kMaxVoices = 4;
        std::array<int, kMaxVoices> handles = {-1, -1, -1, -1};
        int voiceCount = 0;
        int nextVoiceIndex = 0;
        float baseVolume = 0.5f;
        int baseFrequency = 0; ///< 元の再生周波数。ピッチ変更の基準。
        float minimumIntervalSeconds = 0.0f;
        float lastPlayedSeconds = -10.0f;
        float lastLoggedSeconds = -10.0f;
        int suppressedLogCount = 0;
    };

    void LoadMusic();
    void LoadEffects();
    void LoadVoices();
    void PlayVoiceInternal(VoiceLine line, float pan, float volumeScale,
                           float distance);
    bool StartVoice(VoiceLine line, float pan, float volumeScale);
    void TryPlayPendingVoice();
    int ActiveVoiceCount() const;
    void ApplyMusicVolumes();
    void ReleaseAll();

    const TuningConfig* tuningConfig_ = nullptr; ///< 借用。所有者はSceneManager。
    bool isInitialized_ = false;
    bool isMuted_ = false;
    float masterVolume_ = 0.8f;
    float bgmVolume_ = 1.0f;
    float seVolume_ = 1.0f;
    float elapsedSeconds_ = 0.0f;

    // タイトル用と戦闘用は同じ進行で同期再生し、音量だけで切り替える。
    int titleMusicHandle_ = -1;
    int battleMusicHandle_ = -1;
    float titleMusicVolume_ = 0.0f;
    float battleMusicVolume_ = 0.0f;
    float slowLowPassAmount_ = 0.0f; ///< スロー時の籠り具合（0〜1）。
    float musicElapsedSeconds_ = 0.0f; ///< BGM開始からの経過。ビート位相用。
    int titleMusicBaseFrequency_ = 0;
    int battleMusicBaseFrequency_ = 0;

    std::array<EffectVoicePool, static_cast<std::size_t>(SoundEffect::Count)>
        effectPools_{};

    std::array<int, static_cast<std::size_t>(VoiceLine::Count)>
        voiceHandles_{};
    std::array<float, static_cast<std::size_t>(VoiceLine::Count)>
        voiceLastPlayedSeconds_{};
    /// @brief 同時再生を制限するためのボイス枠。
    struct VoiceChannel {
        int handle = -1;
        int priority = -1;
        bool isPlayer = false;
    };
    std::array<VoiceChannel, 2> voiceChannels_{};
    /// @brief 後回し中のボイス。1件だけ保持し、重要・近いものを優先する。
    struct PendingVoice {
        bool isActive = false;
        VoiceLine line = VoiceLine::CoinThrow;
        float pan = 0.0f;
        float volumeScale = 1.0f;
        float distance = 0.0f;
        int priority = -1;
        float expiresSeconds = 0.0f;
    };
    PendingVoice pendingVoice_;
    float lastVoiceStartedSeconds_ = -10.0f;
    float lastEnemyVoiceStartedSeconds_ = -10.0f;
    const char* subtitleText_ = nullptr;
    VoiceSpeaker subtitleSpeaker_ = VoiceSpeaker::Player;
    float subtitleRemainingSeconds_ = 0.0f;
};
