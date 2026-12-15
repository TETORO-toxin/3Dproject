/// @file SceneManager.h
/// @brief タイトル・戦闘・リザルトの遷移と戦闘全体の進行を管理する。

#pragma once

#include <array>
#include <memory>
#include <vector>

#include "../Game/NavMesh.h"
#include "../Game/TimescaleManager.h"
#include "../Sys/AssetManager.h"
#include "../Sys/AudioManager.h"
#include "../Sys/EffectManager.h"
#include "../Sys/ShaderManager.h"
#include "../Sys/DualSenseFeedback.h"
#include "../Sys/Input.h"
#include "../Sys/TuningConfig.h"
#include "TitleScene.h"

class CameraRig;
class Enemy;
class Player;

/// @brief ゲーム全体のシーン管理と所有権の中心。
/// @details アセット、プレイヤー、カメラ、敵、タイトル画面を所有する。
///          メンバの宣言順により、敵・プレイヤーがアセットより先に破棄され、
///          借用しているモデルハンドルが解放済みになることはない。
///          入力はここで1フレームに1回だけポーリングし、全消費者へ渡す。
class SceneManager {
public:
    SceneManager();
    ~SceneManager();

    SceneManager(const SceneManager&) = delete;
    SceneManager& operator=(const SceneManager&) = delete;

    /// @brief 各オブジェクトを生成し、タイトル画面から開始できる状態にする。
    /// @param isTuningPreview 外部ツール用のプレビューモードで起動するか。
    /// @param isAnimationPreview 操作でアニメーションを確認するモードか。
    void Initialize(bool isTuningPreview = false,
                    bool isAnimationPreview = false);

    /// @brief 1フレーム分の更新と描画を行う。
    void Update();

    /// @brief 終了前にBGMと効果音を全て止める。
    void Shutdown();

    /// @brief タイトルの「終了」が選ばれたか。メインループが見る。
    bool IsExitRequested() const { return isExitRequested_; }

private:
    /// @brief 現在のシーン。
    enum class Scene {
        Title,
        Battle,
        Wipeout, ///< 最後のボス撃破直後のWIPEOUT演出。終わるとリザルトへ。
        Result,
    };

    void ResetBattle();
    void ResetPreview();
    void UpdatePreview(const InputState& input, float rawDeltaTime);
    void ResetAnimationPreview();
    void UpdateAnimationPreview(const InputState& input, float rawDeltaTime);
    int WaveCount() const;
    int TotalEnemyCount() const;
    void UpdateTitle(const InputState& input, float deltaTime);
    void BeginLoading();
    void UpdateLoading(float deltaTime);
    void WaveComposition(int wave, int& meleeCount, int& shooterCount,
                         int& heavyCount, int& shieldCount,
                         int& bossCount) const;
    /// @brief 現在の戦績からスコアを求める。リザルトと保存で共通に使う。
    int CurrentScore() const;
    /// @brief ハイスコアを読み込む。失敗しても0のまま続行する。
    void LoadHighScores();
    /// @brief ハイスコアを保存する。失敗してもゲームは止めない。
    void SaveHighScores() const;
    void UpdateResult(const InputState& input, float rawDeltaTime);
    void UpdateOptions(const InputState& input);
    void DrawOptions() const;
    void AdjustOption(int row, int direction);
    void ReturnToTitleFromOptions();
    /// @brief 敵・コイン・弾・エフェクト等の戦闘オブジェクトを消す。
    void ClearBattleObjects();
    void UpdateBattle(const InputState& input, float rawDeltaTime);
    void PruneDefeatedEnemies();
    void SpawnWave(int wave, bool playStartSound = false);
    void EnterResult(bool isClear, bool isTimeUp = false,
                     bool playClearSound = true);
    /// @brief 現在のウェーブにボスが含まれるか。
    bool CurrentWaveHasBoss() const;
    /// @brief 最後のボスを倒した直後のWIPEOUT演出を始める。
    /// @return 演出を再生するか。強さ0なら即座にリザルトへ進めてfalse。
    bool BeginWipeout();
    void UpdateWipeout(const InputState& input, float rawDeltaTime);
    void FinishWipeout();
    /// @brief WIPEOUT文字をステージ・敵の後、プレイヤーの前に描く。
    void DrawWipeoutTextLayer() const;
    /// @brief フェードアウトとスキップ案内を最前面に描く。
    void DrawWipeoutForeground() const;
    void UpdateEnemyProjectiles(float deltaTime);
    void DrawEnemyProjectiles() const;
    Enemy* FindLockOnCandidate() const;
    void DrawBattleHud() const;
    void DrawResult() const;

    // 設定は利用側より長生きさせるため先に宣言する。
    TuningConfig tuningConfig_;
    // 所有順序が破棄順序を決めるため、アセットを先に宣言する。
    AssetManager assetManager_;
    AudioManager audioManager_;
    EffectManager effectManager_;
    ShaderManager shaderManager_;
    NavMesh navMesh_;
    InputPoller inputPoller_;
    DualSenseFeedback dualSenseFeedback_;
    TimescaleManager timescaleManager_;
    std::unique_ptr<TitleScene> titleScene_;
    std::unique_ptr<CameraRig> camera_;
    std::unique_ptr<Player> player_;
    std::vector<std::unique_ptr<Enemy>> enemies_;

    /// @brief 射撃型の敵が撃つ弾1つ。
    struct EnemyProjectile {
        VECTOR position = VGet(0.0f, 0.0f, 0.0f);
        VECTOR velocity = VGet(0.0f, 0.0f, 0.0f);
        float timer = 0.0f;
        bool hasPassedPlayer = false; ///< 通過音を一度だけ鳴らすための記録。
        float damage = 10.0f;
        bool isReflected = false; ///< コイン連鎖で反射され、敵へ向かう弾か。
    };
    std::vector<EnemyProjectile> enemyProjectiles_;

    Scene currentScene_ = Scene::Title;
    bool isExitRequested_ = false;
    bool isOptionsOpen_ = false;      ///< ゲーム中オプション表示中（ポーズ）。
    int optionsIndex_ = 0;            ///< オプションの選択行（全体の行番号）。
    int optionsTab_ = 0;              ///< オプションの表示中タブ。
    int optionsScroll_ = 0;           ///< タブ内の先頭表示位置（ホイールで動く）。
    int suppressOptionsInputFrames_ = 0; ///< 開いた直後の入力を捨てるフレーム数。
    float optionsToggleCooldownSeconds_ = 0.0f; ///< 開閉の二重判定防止。
    bool isOptionsReturnConfirm_ = false; ///< タイトルへ戻る確認中。
    bool isOptionsReturnYes_ = false;     ///< 確認で「はい」を選んでいるか。
    Enemy* lockOnTarget_ = nullptr; ///< 借用。敵の削除時に必ず解除する。
    unsigned int previousTimeMilliseconds_ = 0;
    bool isInitialized_ = false;
    bool isTuningPreview_ = false;
    bool isAnimationPreview_ = false;
    bool isAnimationPreviewEnemyTarget_ = false; ///< 操作対象が敵か。
    bool isAnimationPreviewPaused_ = false;
    float animationPreviewSpeedScale_ = 1.0f;
    float blendPreviewTimeSeconds_ = 0.0f; ///< 遷移再生の経過時間。
    bool wasBlendPreviewEnabled_ = false;
    float previewCameraYaw_ = 0.6f;
    float previewCameraPitch_ = 0.35f;
    float previewCameraDistance_ = 12.0f;
    int previewEnemyAnimation_ = 0;
    int previewPreviousMouseX_ = 0;
    int previewPreviousMouseY_ = 0;
    bool previewWasMouseDragging_ = false;
    std::array<bool, 256> previewPreviousKeys_{};
    bool wasScreenshotKeyDown_ = false;
    int previousShowCursor_ = -1; ///< カーソル表示の前フレーム状態。
    int lastInputDevice_ = 0; ///< 0マウス 1キーボード 2コントローラー。ヒント表示用。
    bool isBattleReady_ = false;
    bool isResultClear_ = false;
    GameMode gameMode_ = GameMode::Normal;
    bool isTimeUp_ = false;
    bool titleBackdropReady_ = false;
    float titleElapsedSeconds_ = 0.0f;
    bool isLoading_ = false;
    bool isBattleTransition_ = false;
    float loadingSeconds_ = 0.0f;
    float loadingStallSeconds_ = 0.0f; ///< 完了数が増えていない時間。
    float loadingReadySeconds_ = 0.0f; ///< 100%表示を保つ時間。
    int loadingDoneCount_ = 0;
    int loadingStepIndex_ = 0; ///< 段階準備の次に進める位置。
    bool isBattlePrepared_ = false; ///< ロード中に戦闘状態を用意済みか。

    /// @brief ロード段階1件分。実体は起動時に読み込み済みのため、ハンドルは持たない。
    struct AsyncLoadItem {
        int handle = -1;
        int kind = 0; ///< 0=モデル、1=画像、2=音声。
        std::string path;
        std::string label;
        bool isDone = false;
        bool isFailed = false;   ///< 読み込みに失敗して先へ進んだか。
        bool isTimedOut = false; ///< 同期読み込みへ切り替えたか。
        float waitSeconds = 0.0f;
        int asyncState = 0; ///< 直近のCheckHandleASyncLoadの戻り値。
    };
    std::vector<AsyncLoadItem> asyncLoadItems_;
    int defeatedCount_ = 0;
    int normalHighScore_ = 0; ///< 通常モードのハイスコア。
    int rushHighScore_ = 0;   ///< ラッシュモードのハイスコア。
    bool isNewHighScore_ = false; ///< 今回のリザルトで更新したか。
    /// @brief コイン上限アンロック段階（0〜2）。ウェーブ開始時の
    ///        初期ストック補充枚数が 3+段階 になる（上限5枚は不変）。
    int coinUnlockLevel_ = 0;
    bool isNewCoinUnlock_ = false; ///< 今回のリザルトで解放したか。
    int currentWave_ = 1;
    float waveBannerTimer_ = 0.0f;
    float wipeoutTimer_ = 0.0f;    ///< WIPEOUT演出の経過秒。
    float wipeoutDuration_ = 5.6f; ///< WIPEOUT演出の長さ。
    float wipeoutStrength_ = 1.0f; ///< 開始時点の演出の強さ。
    bool isWipeoutClearSoundPlayed_ = false; ///< 色が満ちる音を鳴らしたか。
    VECTOR wipeoutCameraStartPosition_ = VGet(0.0f, 3.4f, -9.5f);
    VECTOR wipeoutPlayerPosition_ = VGet(0.0f, 0.0f, 0.0f);
    float resultRevealTimer_ = 0.0f; ///< リザルト項目の段階表示の経過秒。
    float battleTimeSeconds_ = 0.0f;
    float smoothedFrameRate_ = 0.0f; ///< デバッグ表示用の平滑化したFPS。
    int previousJustCount_ = 0; ///< ポストプロセス演出の検知用。
    VECTOR previousCameraForward_ = VGet(0.0f, 0.0f, 1.0f);
    VECTOR previousCameraPosition_ = VGet(0.0f, 0.0f, 0.0f);
    bool hasPreviousCameraPose_ = false; ///< モーションブラー量の算出用。
    // 足音・コイン投げ振動の検知用。
    float previousPlayerX_ = 0.0f;
    float previousPlayerY_ = 0.0f;
    float previousPlayerZ_ = 0.0f;
    bool hasPreviousPlayerPosition_ = false;
    bool wasPlayerGrounded_ = true;
    float footstepDistance_ = 0.0f; ///< 次の足音までの移動距離の累計。
    bool isNextFootLeft_ = true;
    int previousPendingCoinThrowCount_ = 0;
    float previousHitPoints_ = -1.0f; ///< 被弾検知用。負は未初期化。
    int previousStyleRank_ = 0; ///< スタイルランク上昇の検知用。
};
