/// @file TitleScene.h
/// @brief ロゴと3Dアリーナ背景によるタイトル画面、モード選択、ロード表示を扱う。

#pragma once

#include <array>
#include <random>
#include <string>

#include "DxLib.h"

class AudioManager;
class TuningConfig;
struct TitleTuning;
struct LoadingTuning;

struct InputState;

/// @brief 選択できるゲームモード。
enum class GameMode {
    Normal,   ///< 設定どおりのウェーブ編成で戦う通常モード。
    Rush,     ///< 敵が増え、制限時間内に5ウェーブを突破するラッシュモード。
    Tutorial, ///< 遊び方と操作方法を段階的に覚えるチュートリアル。
};

/// @brief タイトル画面からSceneManagerへの通知。
enum class TitleAction {
    None,
    StartLoading, ///< モードが決定し、ロード開始を求める。
    ExitGame,     ///< タイトルの「終了」が選ばれた。
};

/// @brief タイトル画面。
/// @details 起動時のロゴ登場アニメーション、STARTからモード選択への遷移、
///          ロード画面、戦闘への遷移までを状態機械で扱う。
///          3D背景（アリーナとモデル）はSceneManagerが描き、本クラスは
///          カメラ位置の提示と、コイン・粒子・ロゴ・メニューの描画を担う。
///          ロゴ画像が無い場合は埋め込みロゴ、失敗時は文字タイトルへ
///          フォールバックする。
class TitleScene {
public:
    TitleScene() = default;
    ~TitleScene();

    TitleScene(const TitleScene&) = delete;
    TitleScene& operator=(const TitleScene&) = delete;

    /// @brief ロゴ画像と描画リソースを読み込み、起動アニメーションから始める。
    void Initialize();

    /// @brief 画面モード変更後にロゴと選択表示の画像を作り直す。
    /// @details メモリから作った埋め込み画像は画面モード変更で
    ///          復元されないことがあるため、読み直して表示を守る。
    void ReloadGraphs();

    /// @brief 外部設定を借用する。タイトル文字の見た目に使う。
    void SetTuningConfig(const TuningConfig* tuningConfig)
    {
        tuningConfig_ = tuningConfig;
    }

    /// @brief 効果音の再生先を借用する。
    void SetAudioManager(AudioManager* audioManager)
    {
        audioManager_ = audioManager;
    }

    /// @brief アニメーションとメニュー入力を進める。
    /// @param deltaTime 実時間の経過秒。
    /// @param input このフレームの入力状態。
    /// @return モード決定でロード開始を求める場合はStartLoading。
    TitleAction Update(float deltaTime, const InputState& input);

    /// @brief 背景カメラの位置と注視点。SceneManagerが3D背景を描く前に使う。
    VECTOR GetCameraPosition() const;
    VECTOR GetCameraTarget() const;

    /// @brief 3D空間内のコインと粒子を描く。背景モデル描画の後に呼ぶ。
    void DrawWorldEffects() const;

    /// @brief ロゴ、メニュー、ロード表示などの2D重ね描きを行う。
    void DrawOverlay();

    /// @brief ロードの進み具合を表示へ反映する。
    /// @param rate 0.0〜1.0。
    /// @param itemName 読み込み中の項目名。
    /// @param debugText Debugビルドで出す残り項目とハンドル状態。通常は空。
    void SetLoadingProgress(float rate, const std::string& itemName,
                            const std::string& debugText = std::string());

    /// @brief ロード完了後の戦闘遷移アニメーションを始める。
    void BeginBattleTransition();

    /// @brief 戦闘遷移アニメーションが終わったか。
    bool IsBattleTransitionFinished() const;

    /// @brief 決定済みのモード。
    GameMode GetSelectedMode() const { return selectedMode_; }

    /// @brief モード別ハイスコアをモード選択画面へ表示する。
    void SetHighScores(int normalHighScore, int rushHighScore)
    {
        normalHighScore_ = normalHighScore;
        rushHighScore_ = rushHighScore;
    }

    /// @brief コイン上限アンロック段階をモード選択画面へ表示する。
    void SetCoinUnlockLevel(int level)
    {
        coinUnlockLevel_ = level < 0 ? 0 : (level > 2 ? 2 : level);
    }

    /// @brief ロゴ着地やモード決定の演出が発生したかを取り出す。
    /// @details ポストプロセスの発光に使う。取り出すと旗は下りる。
    bool ConsumeAccentEvent()
    {
        const bool occurred = accentEventPending_;
        accentEventPending_ = false;
        return occurred;
    }

    /// @brief タイトルへ戻す。
    /// @param playIntro 起動アニメーションを再生するか。リザルトから戻る場合はfalse。
    void Reset(bool playIntro);

private:
    /// @brief タイトル画面の状態。
    enum class State {
        Intro,            ///< 起動時のロゴ登場。
        MainMenu,         ///< START／チュートリアル／終了。
        ModeSelect,       ///< 通常／ラッシュ／戻る。
        Loading,          ///< ロード中。
        BattleTransition, ///< 戦闘への遷移。
    };

    /// @brief 画面を漂う粒子1つ。固定配列で使い回し、確保を避ける。
    struct Particle {
        VECTOR position = VGet(0.0f, 0.0f, 0.0f);
        VECTOR velocity = VGet(0.0f, 0.0f, 0.0f);
        float lifeSeconds = 0.0f;
        float maxLifeSeconds = 1.0f;
        float size = 0.05f;
        bool isGold = true;
    };

    /// @brief メニュー項目の矩形。マウス判定に使う。
    struct MenuItemRect {
        int x = 0;
        int y = 0;
        int width = 0;
        int height = 0;
    };

    const TitleTuning& TitleSettings() const;
    const LoadingTuning& LoadingSettings() const;
    void SetState(State state);
    void UpdateParticles(float deltaTime);
    void SpawnSparks(const VECTOR& origin, int count, float speed);
    void PlayMenuMoveSound();
    void PlayMenuCancelSound();
    void DrawLogo(int centerX, int centerY, float width, float angle,
                  int alpha, float shineRate) const;
    void DrawMenuItems(int centerX, int topY, float slideRate,
                       const char* const* labels, int itemCount,
                       int selectedIndex, MenuItemRect* rects) const;
    /// @brief 選択表示画像を設定に合わせて読み直す。付け替えを反映する。
    void EnsureSelectionGraph();
    void LoadLogoGraph();
    int HitTestMenuItem(const MenuItemRect* rects, int itemCount,
                        int mouseX, int mouseY) const;

    const TuningConfig* tuningConfig_ = nullptr; ///< 借用。
    AudioManager* audioManager_ = nullptr;       ///< 借用。
    int logoGraphHandle_ = -1;
    int logoWidth_ = 0;
    int logoHeight_ = 0;
    int selectionGraphHandle_ = -1;
    std::string loadedSelectionPath_; ///< 読み込み済みの選択表示画像パス。
    bool hasLoadedSelection_ = false;

    State state_ = State::Intro;
    float stateSeconds_ = 0.0f;   ///< 現在の状態に入ってからの秒数。
    float elapsedSeconds_ = 0.0f; ///< タイトル全体の経過秒。背景の動きに使う。
    float transitionRate_ = 1.0f; ///< 状態遷移の進み具合（0.0〜1.0）。
    int transitionDirection_ = 1; ///< 遷移の向き。戻る場合は-1。
    State previousState_ = State::Intro; ///< 遷移元の状態。ロゴとカメラの補間に使う。
    int mainMenuIndex_ = 0;
    int lastInputDevice_ = 0; ///< 0マウス 1キーボード 2コントローラー。ヒント表示用。
    int modeMenuIndex_ = 0;
    GameMode selectedMode_ = GameMode::Normal;
    int normalHighScore_ = 0; ///< モード選択に表示する通常ハイスコア。
    int rushHighScore_ = 0;   ///< モード選択に表示するラッシュハイスコア。
    int coinUnlockLevel_ = 0;

    bool introCoinSoundPlayed_ = false;
    bool accentEventPending_ = false; ///< 演出連動用の旗。
    bool introSlamSoundPlayed_ = false;
    // 起動演出の音は、状態が戻ってもプロセス内で一度だけ鳴らす。
    bool hasPlayedIntroCoinSound_ = false;
    bool hasPlayedIntroSlamSound_ = false;
    float shakeSeconds_ = 0.0f;
    float mouseParallaxX_ = 0.0f;
    float mouseParallaxY_ = 0.0f;

    float loadingRate_ = 0.0f;
    float loadingDisplayRate_ = 0.0f;
    std::string loadingItemName_;
    std::string loadingDebugText_;

    static constexpr int kMaxParticles = 160;
    std::array<Particle, kMaxParticles> particles_{};
    int nextParticleIndex_ = 0;
    float particleSpawnTimer_ = 0.0f;
    std::mt19937 randomEngine_{20261212};

    // 直近の描画で決まったメニュー矩形。次のフレームのマウス判定に使う。
    std::array<MenuItemRect, 3> mainMenuRects_{};
    std::array<MenuItemRect, 3> modeMenuRects_{};
};
