/// @file SceneManager.cpp
/// @brief シーン遷移、戦闘進行、HUD・リザルト描画の実装。

#include "SceneManager.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <exception>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>

#include "../Game/Arena.h"
#include "../Game/CameraRig.h"
#include "../Game/Enemy.h"
#include "../Game/EnemyHud.h"
#include "../Game/GameParameters.h"
#include "../Game/Player.h"
#include "../Game/SceneLighting.h"
#include "../Game/ScreenProjection.h"
#include "../Sys/DebugLog.h"
#include "../Sys/UiDraw.h"
#include "TitleScene.h"

namespace {

constexpr float kLockOnRange = 34.0f;
constexpr float kLockOnReleaseDistance = 38.0f;
/// @brief ロックオン候補にできるカメラ前方との内積の下限（約35度）。
constexpr float kLockOnMinimumForwardDot = 0.819f;
constexpr float kWaveBannerSeconds = 2.2f;
/// @brief 最後のボス撃破時のWIPEOUT演出の長さ。
///        複数カットのカメラ切り替えと、最後のズーム＋
///        フェードアウトまで含める。
constexpr float kWipeoutSeconds = 5.6f;
/// @brief リザルト項目が全て出そろうまでの秒数。
constexpr float kResultRevealSeconds = 2.1f;
/// @brief 射撃型の弾速。見てから回避できる速さにする。
constexpr float kEnemyProjectileSpeed = 16.0f;
constexpr float kEnemyProjectileDamage = 10.0f;
constexpr float kEnemyProjectileRadius = 0.34f;
/// @brief 操作説明を表示する戦闘開始直後の秒数。慣れた頃には消す。
constexpr float kControlHintSeconds = 6.0f;
/// @brief HP表示を警告色へ切り替える残り割合。
constexpr float kLowHitPointRate = 0.3f;
// ラッシュモードとロードの数値は config/tuning.json の title / loading
// で調整できる。既定値は従来値（5ウェーブ、240秒、停滞4秒など）。
/// @brief 100%表示を見せてから戦闘遷移へ入るまでの秒数。
constexpr float kLoadingReadyHoldSeconds = 0.35f;

/// @brief スタイルポイントに応じたランク文字。表示専用の判定。
const char* StyleRankLabel(float stylePoints)
{
    if (stylePoints >= 1200.0f) {
        return "S";
    }
    if (stylePoints >= 700.0f) {
        return "A";
    }
    if (stylePoints >= 350.0f) {
        return "B";
    }
    if (stylePoints >= 150.0f) {
        return "C";
    }
    return "D";
}

/// @brief スタイルランクに応じた表示色。上位ほど金・マゼンタで際立たせる。
unsigned int StyleRankColor(float stylePoints)
{
    if (stylePoints >= 1200.0f) {
        return UiDraw::ColorGold();
    }
    if (stylePoints >= 700.0f) {
        return UiDraw::ColorMagenta();
    }
    if (stylePoints >= 150.0f) {
        return UiDraw::ColorCyan();
    }
    return UiDraw::ColorMuted();
}

/// @brief 次のランクまでの進み具合と、次ランクの文字を求める。
/// @param nextRankLabel 次ランクの文字の格納先。最高ランクではnullptrを入れる。
/// @return 現在ランク帯の中での進み具合（0.0〜1.0）。
float StyleBandRate(float stylePoints, const char** nextRankLabel)
{
    // ランク帯の下限と上限。Player側のランク判定と同じ境界を使う。
    constexpr std::array<float, 5> kThresholds = {0.0f, 150.0f, 350.0f, 700.0f,
                                                  1200.0f};
    constexpr std::array<const char*, 5> kLabels = {"D", "C", "B", "A", "S"};
    for (size_t i = 0; i + 1 < kThresholds.size(); ++i) {
        if (stylePoints < kThresholds[i + 1]) {
            *nextRankLabel = kLabels[i + 1];
            return std::clamp((stylePoints - kThresholds[i]) /
                                  (kThresholds[i + 1] - kThresholds[i]),
                              0.0f, 1.0f);
        }
    }
    *nextRankLabel = nullptr;
    return 1.0f;
}

/// @brief 経過秒を「分:秒.十分の一秒」の形へ整える。
void FormatBattleTime(char* buffer, size_t bufferSize, float seconds)
{
    const float clampedSeconds = std::max(0.0f, seconds);
    const int minutes = static_cast<int>(clampedSeconds) / 60;
    const float remainder = clampedSeconds - static_cast<float>(minutes * 60);
    std::snprintf(buffer, bufferSize, "%d:%04.1f", minutes, remainder);
}

/// @brief 0.0〜1.0へ収める。
float WipeoutClamp01(float value)
{
    return std::clamp(value, 0.0f, 1.0f);
}

/// @brief なめらかな立ち上がり（0.0〜1.0）。
float WipeoutSmooth(float edge0, float edge1, float value)
{
    const float rate = WipeoutClamp01((value - edge0) / (edge1 - edge0));
    return rate * rate * (3.0f - 2.0f * rate);
}

/// @brief 線形補間。
float WipeoutLerp(float from, float to, float rate)
{
    return from + (to - from) * rate;
}

/// @brief RGB色同士の補間。
unsigned int WipeoutColorLerp(int fromRed, int fromGreen, int fromBlue,
                              int toRed, int toGreen, int toBlue, float rate)
{
    const auto channel = [rate](int from, int to) {
        return static_cast<int>(std::lround(WipeoutLerp(
            static_cast<float>(from), static_cast<float>(to), rate)));
    };
    return GetColor(channel(fromRed, toRed), channel(fromGreen, toGreen),
                    channel(fromBlue, toBlue));
}

} // namespace

SceneManager::SceneManager() = default;
SceneManager::~SceneManager()
{
    Shutdown();
}

void SceneManager::Shutdown()
{
    // アダプティブトリガーの抵抗と振動を残さずに終了する。
    dualSenseFeedback_.Shutdown();
    audioManager_.StopAll();
}

void SceneManager::OnScreenModeChanged()
{
    // モニター移動で解像度が変わった直後。フォント・キー表示・
    // タイトル画像・ポストプロセスのバッファは画面モード変更で
    // 復元されないことがあるため、次に描くときに作り直させる。
    // 戦闘中でも同じ経路を通るので、HUDとリザルトの文字も守れる。
    UiDraw::InvalidateCaches();
    shaderManager_.OnScreenModeChanged();
    SceneLighting::OnScreenModeChanged();
    if (titleScene_) {
        titleScene_->ReloadGraphs();
    }
}

int SceneManager::WaveCount() const
{
    if (gameMode_ == GameMode::Tutorial) {
        // チュートリアルにウェーブは無い。表示と判定の分母用に1とする。
        return 1;
    }
    if (gameMode_ == GameMode::Rush) {
        return std::clamp(tuningConfig_.GetValues().title.rushWaveCount, 1, 20);
    }
    return std::clamp(
        static_cast<int>(tuningConfig_.GetValues().waves.size()), 0, 20);
}

void SceneManager::WaveComposition(int wave, int& meleeCount,
                                   int& shooterCount, int& heavyCount,
                                   int& shieldCount, int& bossCount) const
{
    meleeCount = 0;
    shooterCount = 0;
    heavyCount = 0;
    shieldCount = 0;
    bossCount = 0;
    const std::vector<WaveTuning>& waves = tuningConfig_.GetValues().waves;
    if (gameMode_ == GameMode::Tutorial || waves.empty() || wave < 1) {
        // チュートリアルの敵はステップごとに個別に出す。
        return;
    }
    // ラッシュは設定の最終ウェーブを土台に、ウェーブが進むほど敵を増やす。
    const size_t baseIndex =
        static_cast<size_t>(std::min(wave, static_cast<int>(waves.size())) - 1);
    const WaveTuning& base = waves[baseIndex];
    meleeCount = base.meleeCount;
    shooterCount = base.shooterCount;
    heavyCount = base.heavyCount;
    shieldCount = base.shieldCount;
    bossCount = base.bossCount;
    if (gameMode_ == GameMode::Rush) {
        meleeCount += 2 + wave;
        shooterCount += (wave >= 2 ? 1 : 0) + (wave >= 4 ? 1 : 0);
        heavyCount += wave >= 4 ? 1 : 0;
        float enemyScale = tuningConfig_.GetValues().title.rushEnemyScale;
        if (!std::isfinite(enemyScale)) {
            enemyScale = 1.0f;
        }
        enemyScale = std::clamp(enemyScale, 0.0f, 3.0f);
        meleeCount = static_cast<int>(std::lround(meleeCount * enemyScale));
        shooterCount =
            static_cast<int>(std::lround(shooterCount * enemyScale));
        heavyCount = static_cast<int>(std::lround(heavyCount * enemyScale));
        // 同時出現は描画と追跡の上限内に収める。
        meleeCount = std::min(meleeCount, 10);
        shooterCount = std::min(shooterCount, 5);
        heavyCount = std::min(heavyCount, 2);
        if (shieldCount >= 0 && wave >= 3) {
            shieldCount = std::min(shieldCount + 1, 3);
        }
    }
    // 旧設定（盾・ボスの指定なし）は従来の自動編成へ戻す。
    // 盾持ちは2ウェーブ目から、ボスは最終ウェーブに1体だけ出す。
    if (shieldCount < 0) {
        shieldCount = wave >= 2 ? (wave >= 3 ? 2 : 1) : 0;
        meleeCount = std::max(0, meleeCount - shieldCount);
    }
    if (bossCount < 0) {
        bossCount = (wave >= WaveCount() && WaveCount() > 0) ? 1 : 0;
        if (bossCount > 0) {
            heavyCount = std::max(0, heavyCount - 1);
        }
    }
    shieldCount = std::clamp(shieldCount, 0, 4);
    bossCount = std::clamp(bossCount, 0, 1);
}

int SceneManager::TotalEnemyCount() const
{
    if (gameMode_ == GameMode::Tutorial) {
        // 近接・射撃・盾・大型・ボスなど、ステップで出す敵の目安。
        return 6;
    }
    int total = 0;
    for (int wave = 1; wave <= WaveCount(); ++wave) {
        int meleeCount = 0;
        int shooterCount = 0;
        int heavyCount = 0;
        int shieldCount = 0;
        int bossCount = 0;
        WaveComposition(wave, meleeCount, shooterCount, heavyCount,
                        shieldCount, bossCount);
        total += meleeCount + shooterCount + heavyCount + shieldCount +
                 bossCount;
    }
    return total;
}

void SceneManager::Initialize(bool isTuningPreview, bool isAnimationPreview)
{
    BeginInitialize(isTuningPreview, isAnimationPreview);
    while (!StepInitialize()) {
    }
}

void SceneManager::BeginInitialize(bool isTuningPreview,
                                   bool isAnimationPreview)
{
    if (isInitialized_) {
        return;
    }
    isInitialized_ = true;
    isTuningPreview_ = isTuningPreview;
    isAnimationPreview_ = isAnimationPreview;
    initializeStep_ = 0;
    initializeNavRow_ = 0;

    SetUseLighting(FALSE);

    // 設定と音声だけ先に用意する。起動ロゴの長さ・表示可否と効果音は
    // ここで決まるため、残りの重い初期化より前に済ませる。
    tuningConfig_.Load();
    LoadHighScores();
    Arena::SetTuningConfig(&tuningConfig_);
    UiDraw::SetTuningConfig(&tuningConfig_);
    audioManager_.Initialize(tuningConfig_);
    // オプションの音量は通常Updateで反映されるが、起動ロゴの音にも
    // 同じ音量で鳴るよう、ここで一度合わせておく。
    const OptionsTuning& options = tuningConfig_.GetValues().options;
    audioManager_.SetVolumes(options.masterVolume, options.bgmVolume,
                             options.seVolume);
}

float SceneManager::InitializeProgress() const
{
    if (initializeStep_ < 0) {
        return 1.0f;
    }
    // NavMesh構築（段階2）は行数で細かく進むため、その分を足す。
    constexpr float kStepCount = 6.0f;
    float progress = static_cast<float>(initializeStep_) / kStepCount;
    if (initializeStep_ == 2) {
        progress += static_cast<float>(initializeNavRow_) / 100.0f /
                    kStepCount;
    }
    return progress < 0.0f ? 0.0f : (progress > 1.0f ? 1.0f : progress);
}

bool SceneManager::StepInitialize()
{
    if (initializeStep_ < 0) {
        return true;
    }
    switch (initializeStep_) {
    case 0:
        effectManager_.Initialize(tuningConfig_);
        shaderManager_.Initialize(tuningConfig_);
        break;
    case 1:
        camera_ = std::make_unique<CameraRig>();
        camera_->SetTuningConfig(&tuningConfig_);
        player_ = std::make_unique<Player>(assetManager_, tuningConfig_);
        player_->SetCamera(camera_.get());
        player_->SetAudioManager(&audioManager_);
        player_->SetEffectManager(&effectManager_);
        break;
    case 2: {
        // NavMesh構築は行単位に分ける。1回で全行を処理すると
        // 起動ロゴの描画が止まって見えるため。
        if (initializeNavRow_ == 0) {
            navMesh_.Initialize(100, 100, 1.0f, VGet(-50.0f, 0.0f, -50.0f));
        }
        const int endRow = initializeNavRow_ + 20;
        for (int cellZ = initializeNavRow_; cellZ < endRow && cellZ < 100;
             ++cellZ) {
            for (int cellX = 0; cellX < 100; ++cellX) {
                const VECTOR cellCenter = navMesh_.CellToWorld(cellX, cellZ);
                navMesh_.SetGroundHeight(
                    cellX, cellZ,
                    Arena::GroundHeight(cellCenter.x, cellCenter.z));
                if (std::abs(cellCenter.x) > Arena::kHalfSize - 0.5f ||
                    std::abs(cellCenter.z) > Arena::kHalfSize - 0.5f ||
                    Arena::IsPositionBlocked(cellCenter.x, cellCenter.z,
                                             0.45f)) {
                    navMesh_.SetBlocked(cellX, cellZ, true);
                }
            }
        }
        initializeNavRow_ = endRow;
        if (initializeNavRow_ < 100) {
            return false;
        }
        // 崖とスロープ側面の際は、敵の半径分だけ経路を内側へ寄せる。
        navMesh_.ErodeCliffEdges();
        break;
    }
    case 3:
        titleScene_ = std::make_unique<TitleScene>();
        titleScene_->SetTuningConfig(&tuningConfig_);
        titleScene_->SetAudioManager(&audioManager_);
        titleScene_->Initialize();
        titleScene_->SetHighScores(normalHighScore_, rushHighScore_);
        titleScene_->SetCoinUnlockLevel(coinUnlockLevel_);
        if (bootLogoPlayed_) {
            // 起動ロゴを流した場合は、タイトル側の導入アニメーションを
            // 省略してメニューから始める（二重に流さない）。
            titleScene_->Reset(false);
        }
        break;
    case 4:
        // 敵全種類の事前読み込みは重いため、単独の段階にする。
        // ResetBattle側でも同じ旗を見るため、二重には走らない。
        if (!isTuningPreview_ && !isAnimationPreview_ &&
            !isEnemyPreloaded_) {
            Enemy::PreloadAllTypes(assetManager_, tuningConfig_);
            isEnemyPreloaded_ = true;
        }
        break;
    case 5:
        previousTimeMicroseconds_ = GetNowHiPerformanceCount();
        if (isAnimationPreview_) {
            ResetAnimationPreview();
        } else if (isTuningPreview_) {
            ResetPreview();
        } else {
            ResetBattle();
            // タイトル背景に戦闘の敵は出さない。開始時にロード中の
            // ResetBattleで改めて湧かせるため、ここで消しておく。
            ClearBattleObjects();
        }
        break;
    default:
        initializeStep_ = -1;
        return true;
    }
    ++initializeStep_;
    if (initializeStep_ >= 6) {
        initializeStep_ = -1;
        return true;
    }
    return false;
}


namespace {

/// @brief 出現位置を歩行可能な場所へ寄せる。
/// @details 希望位置が建築物・遮蔽物の中なら、周囲の候補から
///          塞がれておらず、基準高さに近く、希望位置に近い場所を選ぶ。
///          中央基壇の反応炉やフィンの中へ湧く事故を防ぐ。
VECTOR FindWalkableSpawnPosition(
    const VECTOR& desired, float margin, float referenceGroundHeight,
    const std::vector<VECTOR>* avoidPositions = nullptr,
    const VECTOR* viewOrigin = nullptr,
    const VECTOR* viewForward = nullptr,
    bool checkCollisionPushOut = false, float avoidDistance = 3.0f)
{
    // 練習場では境界が本編より内側にあるため、現在のステージで収める。
    const float limit = Arena::ActiveHalfSize() - 2.0f;
    const auto evaluate = [&](float x, float z, float& score) {
        x = std::clamp(x, -limit, limit);
        z = std::clamp(z, -limit, limit);
        if (Arena::IsPositionBlocked(x, z, margin)) {
            return false;
        }
        if (checkCollisionPushOut) {
            // 障害物判定だけでは台・スロープ側面・壁との重なりを
            // 見られない。実際に押し出し判定へ通し、動かされる
            // 候補は初期位置で引っ掛かるため外す（ボス用）。
            VECTOR candidate =
                VGet(x, Arena::GroundHeight(x, z), z);
            VECTOR resolved = candidate;
            Arena::ResolveCollision(resolved, margin);
            const float pushX = resolved.x - candidate.x;
            const float pushZ = resolved.z - candidate.z;
            if (pushX * pushX + pushZ * pushZ > 0.05f * 0.05f) {
                return false;
            }
        }
        if (viewOrigin != nullptr && viewForward != nullptr) {
            // 建築物の裏側へ回り込まないよう、視点の前方に残す。
            const float ahead = (x - viewOrigin->x) * viewForward->x +
                                (z - viewOrigin->z) * viewForward->z;
            if (ahead < 5.0f) {
                return false;
            }
            // 建築物の裏側に隠れないよう、視点から見える場所だけにする。
            const VECTOR eye =
                VGet(viewOrigin->x, viewOrigin->y + 1.6f, viewOrigin->z);
            const VECTOR target =
                VGet(x, Arena::GroundHeight(x, z) + 1.2f, z);
            const VECTOR toTarget = VSub(target, eye);
            const float targetDistance = VSize(toTarget);
            if (targetDistance > 0.001f) {
                const float obstacleDistance = Arena::RaycastDistance(
                    eye, VScale(toTarget, 1.0f / targetDistance),
                    targetDistance);
                if (obstacleDistance >= 0.0f &&
                    obstacleDistance < targetDistance - 0.5f) {
                    return false;
                }
            }
        }
        if (avoidPositions != nullptr) {
            for (const VECTOR& avoid : *avoidPositions) {
                const float avoidX = x - avoid.x;
                const float avoidZ = z - avoid.z;
                if (avoidX * avoidX + avoidZ * avoidZ <
                    avoidDistance * avoidDistance) {
                    return false;
                }
            }
        }
        const float groundHeight = Arena::GroundHeight(x, z);
        const float deltaX = x - desired.x;
        const float deltaZ = z - desired.z;
        // 希望位置からの距離を主、足場の高さの差を従として比べる。
        score = std::sqrt(deltaX * deltaX + deltaZ * deltaZ) +
                std::abs(groundHeight - referenceGroundHeight) * 2.0f;
        return true;
    };
    float bestScore = 1.0e9f;
    VECTOR best = desired;
    bool isFound = false;
    const float radii[] = {0.0f, 1.5f, 3.0f, 4.5f, 6.0f, 8.0f, 11.0f};
    for (float radius : radii) {
        const int angleCount = radius <= 0.0f ? 1 : 16;
        for (int i = 0; i < angleCount; ++i) {
            const float angle =
                static_cast<float>(i) / static_cast<float>(angleCount) *
                DX_PI_F * 2.0f;
            const float x = desired.x + std::cos(angle) * radius;
            const float z = desired.z + std::sin(angle) * radius;
            float score = 0.0f;
            if (!evaluate(x, z, score)) {
                continue;
            }
            if (score < bestScore) {
                bestScore = score;
                best = VGet(std::clamp(x, -limit, limit), 0.0f,
                            std::clamp(z, -limit, limit));
                isFound = true;
            }
        }
        if (isFound && radius >= 3.0f) {
            break;
        }
    }
    if (!isFound) {
        // 候補が全滅したら南搬入口の開けた場所へ倒す。
        best = VGet(0.0f, 0.0f, -20.0f);
    }
    best.y = Arena::GroundHeight(best.x, best.z);
    return best;
}

/// @brief 敵の大きさに応じた出現位置の余白。
float SpawnMarginForType(EnemyType type)
{
    switch (type) {
    case EnemyType::Heavy:
    case EnemyType::Boss:
        return 1.5f;
    case EnemyType::Shield:
        return 1.0f;
    default:
        return 0.8f;
    }
}

} // namespace

void SceneManager::SpawnWave(int wave, bool playStartSound)
{
    lockOnTarget_ = nullptr;
    DebugLog::Write("Battle: SpawnWave開始 wave=%d 旧敵=%d\n", wave,
                    static_cast<int>(enemies_.size()));
    enemies_.clear();
    DebugLog::Write("Battle: 旧敵を解放\n");
    enemyProjectiles_.clear();
    currentWave_ = wave;
    waveBannerTimer_ = kWaveBannerSeconds;
    // アンロック段階に応じ、ウェーブ開始時の初期ストックを補充する。
    // 段階0で3枚、Sランク到達で4枚、ラッシュクリアで5枚まで。
    if (player_ != nullptr) {
        player_->TopUpCoinsTo(3 + std::clamp(coinUnlockLevel_, 0, 2));
    }
    if (playStartSound) {
        audioManager_.Play(SoundEffect::WaveStart);
    }

    if (playStartSound) {
        effectManager_.Play(EffectEvent::WaveStart, player_->GetPosition(),
                            0.0f);
    }

    // ウェーブ編成と出現地点は外部設定から読む。
    const TuningValues& tuning = tuningConfig_.GetValues();
    std::vector<EnemyType> composition;
    int meleeCount = 0;
    int shooterCount = 0;
    int heavyCount = 0;
    int shieldCount = 0;
    int bossCount = 0;
    WaveComposition(wave, meleeCount, shooterCount, heavyCount, shieldCount,
                    bossCount);
    // 設定値が壊れていても、負数をsize_tへ変換して大量確保しない。
    meleeCount = std::clamp(meleeCount, 0, 16);
    shooterCount = std::clamp(shooterCount, 0, 16);
    heavyCount = std::clamp(heavyCount, 0, 16);
    shieldCount = std::clamp(shieldCount, 0, 16);
    bossCount = std::clamp(bossCount, 0, 1);
    DebugLog::Write(
        "Battle: SpawnWave wave=%d melee=%d shooter=%d heavy=%d shield=%d "
        "boss=%d\n",
        wave, meleeCount, shooterCount, heavyCount, shieldCount, bossCount);
    composition.insert(composition.end(), static_cast<size_t>(bossCount),
                       EnemyType::Boss);
    composition.insert(composition.end(), static_cast<size_t>(heavyCount),
                       EnemyType::Heavy);
    composition.insert(composition.end(), static_cast<size_t>(shieldCount),
                       EnemyType::Shield);
    composition.insert(composition.end(), static_cast<size_t>(meleeCount),
                       EnemyType::Melee);
    composition.insert(composition.end(), static_cast<size_t>(shooterCount),
                       EnemyType::Shooter);

    // 出現地点はプレイヤーから遠い順に使い、出現直後の即攻撃を避ける。
    std::vector<VECTOR> spawnPoints;
    for (const TuningVector3& point : tuning.spawnPoints) {
        // 高台のスポーン地点でも地面へ合わせる。
        spawnPoints.push_back(VGet(point.x,
                                   Arena::GroundHeight(point.x, point.z),
                                   point.z));
    }
    if (spawnPoints.empty()) {
        spawnPoints.push_back(VGet(0.0f, 0.0f, 28.0f));
    }
    const VECTOR playerPosition = player_->GetPosition();
    std::vector<size_t> order(spawnPoints.size());
    for (size_t i = 0; i < order.size(); ++i) {
        order[i] = i;
    }
    std::sort(order.begin(), order.end(),
              [&spawnPoints, &playerPosition](size_t left, size_t right) {
                  const VECTOR toLeft = VSub(spawnPoints[left], playerPosition);
                  const VECTOR toRight = VSub(spawnPoints[right], playerPosition);
                  return VDot(toLeft, toLeft) > VDot(toRight, toRight);
              });

    // 密集ウェーブ: 敵を出現地点ごとに固めて出し、連鎖跳弾と破片、
    // 置きコイン起爆・誘爆がまとめて効く瞬間を作る。固める数を0〜1に
    // すると従来どおり全出現地点へ分散する。ボスだけは固めず単独で出す。
    const int packSize = std::clamp(tuning.coin.denseWavePackSize, 0, 8);
    const float packRadius =
        std::clamp(tuning.coin.denseWavePackRadius, 0.0f, 6.0f);
    const bool useDensePacks =
        packSize >= 2 && packRadius > 0.1f && composition.size() >= 2;
    std::vector<VECTOR> desiredPositions(composition.size());
    std::vector<float> avoidDistances(composition.size(), 3.0f);
    if (!useDensePacks) {
        for (size_t i = 0; i < composition.size(); ++i) {
            // 同じ出現地点へ重なって湧かないよう、周回ごとに少しずらす。
            const size_t lap = i / order.size();
            VECTOR desired = spawnPoints[order[i % order.size()]];
            if (lap > 0) {
                const float angle = static_cast<float>(lap) * 2.4f;
                desired.x +=
                    std::cos(angle) * 1.8f * static_cast<float>(lap);
                desired.z +=
                    std::sin(angle) * 1.8f * static_cast<float>(lap);
            }
            desiredPositions[i] = desired;
        }
    } else {
        // 固まりの中心は、プレイヤーから遠く、互いに離れた出現地点から
        // 順に選ぶ。離れた候補が足りなければ遠い順で補う。
        std::vector<size_t> anchorIndices;
        for (const size_t index : order) {
            bool isSeparated = true;
            for (const size_t anchorIndex : anchorIndices) {
                const VECTOR delta =
                    VSub(spawnPoints[index], spawnPoints[anchorIndex]);
                if (delta.x * delta.x + delta.z * delta.z < 14.0f * 14.0f) {
                    isSeparated = false;
                    break;
                }
            }
            if (isSeparated) {
                anchorIndices.push_back(index);
            }
        }
        for (const size_t index : order) {
            if (anchorIndices.size() >= order.size()) {
                break;
            }
            if (std::find(anchorIndices.begin(), anchorIndices.end(),
                          index) == anchorIndices.end()) {
                anchorIndices.push_back(index);
            }
        }
        // ボス以外を編成順に固める。近接・盾・大型・射撃の順なので、
        // 盾持ちと近接が同じ固まりに入り、コインの使いどころになる。
        std::vector<size_t> packableIndices;
        for (size_t i = 0; i < composition.size(); ++i) {
            if (composition[i] != EnemyType::Boss) {
                packableIndices.push_back(i);
            }
        }
        const size_t packCount =
            (packableIndices.size() + static_cast<size_t>(packSize) - 1) /
            static_cast<size_t>(packSize);
        for (size_t position = 0; position < packableIndices.size();
             ++position) {
            const size_t packIndex =
                position / static_cast<size_t>(packSize);
            const size_t memberIndex =
                position % static_cast<size_t>(packSize);
            const size_t packMemberCount = std::min(
                static_cast<size_t>(packSize),
                packableIndices.size() -
                    packIndex * static_cast<size_t>(packSize));
            VECTOR anchor =
                spawnPoints[anchorIndices[packIndex %
                                          anchorIndices.size()]];
            const size_t lap = packIndex / anchorIndices.size();
            if (lap > 0) {
                const float lapAngle = static_cast<float>(lap) * 2.4f;
                anchor.x +=
                    std::cos(lapAngle) * 1.8f * static_cast<float>(lap);
                anchor.z +=
                    std::sin(lapAngle) * 1.8f * static_cast<float>(lap);
            }
            // 黄金角で散らし、破片と起爆の範囲へまとめて入る広さにする。
            const float memberRadius =
                packMemberCount <= 1
                    ? 0.0f
                    : packRadius *
                          std::sqrt((static_cast<float>(memberIndex) +
                                     0.5f) /
                                    static_cast<float>(packMemberCount));
            const float memberAngle =
                static_cast<float>(memberIndex) * 2.399963f +
                static_cast<float>(packIndex) * 0.7f;
            VECTOR desired = anchor;
            desired.x += std::cos(memberAngle) * memberRadius;
            desired.z += std::sin(memberAngle) * memberRadius;
            desiredPositions[packableIndices[position]] = desired;
            // 固まりの中では従来の3m間隔だと散ってしまうため、重ならない
            // 程度の間隔だけを守る。
            avoidDistances[packableIndices[position]] = 1.4f;
        }
        size_t bossOrdinal = 0;
        for (size_t i = 0; i < composition.size(); ++i) {
            if (composition[i] != EnemyType::Boss) {
                continue;
            }
            // ボスは固まりとは別の出現地点へ単独で出す。
            desiredPositions[i] = spawnPoints[anchorIndices[
                (packCount + bossOrdinal) % anchorIndices.size()]];
            ++bossOrdinal;
        }
        DebugLog::Write(
            "Battle: 密集ウェーブ packSize=%d packRadius=%.1f packs=%d\n",
            packSize, packRadius, static_cast<int>(packCount));
    }

    enemies_.reserve(composition.size());
    for (size_t i = 0; i < composition.size(); ++i) {
        const VECTOR desired = desiredPositions[i];
        std::vector<VECTOR> spawnedPositions;
        for (const std::unique_ptr<Enemy>& spawned : enemies_) {
            spawnedPositions.push_back(spawned->GetPosition());
        }
        // 建築物の中へ湧かないよう歩行可能な場所へ寄せる。敵の先読みは
        // ロード中に済んでいるため、ここで読み込みは発生しない。
        const VECTOR spawnPosition = FindWalkableSpawnPosition(
            desired, SpawnMarginForType(composition[i]), desired.y,
            &spawnedPositions, nullptr, nullptr,
            composition[i] == EnemyType::Boss, avoidDistances[i]);
        auto enemy = std::make_unique<Enemy>(assetManager_, spawnPosition,
                                             composition[i], tuningConfig_);
        enemy->SetNavMesh(&navMesh_);
        enemies_.push_back(std::move(enemy));
    }
}

void SceneManager::ResetBattle()
{
    DebugLog::Write("Battle: ResetBattle開始 mode=%s\n",
                    gameMode_ == GameMode::Rush
                        ? "RUSH"
                        : (IsTutorialMode() ? "TUTORIAL" : "NORMAL"));
    // ステージ配置は敵を湧かせる前に決める。チュートリアルだけ
    // 専用の練習場にし、本編は必ず本編アリーナへ戻す。設定で
    // 練習場を切った場合は、従来どおり本編アリーナで練習する。
    Arena::SetStageLayout(
        IsTutorialMode() &&
                tuningConfig_.GetValues().arena.tutorialStageEnabled
            ? Arena::StageLayout::TutorialYard
            : Arena::StageLayout::MainArena);
    // 敵の出現時に読み込みと検証で固まらないよう、ロード中の
    // ここで全種類分を一度だけ済ませる。2回目以降はキャッシュが
    // 効くため繰り返さない。
    if (!isEnemyPreloaded_) {
        Enemy::PreloadAllTypes(assetManager_, tuningConfig_);
        isEnemyPreloaded_ = true;
    }
    player_->ResetForBattle();
    DebugLog::Write("Battle: プレイヤーをリセット\n");
    timescaleManager_.SetTimescaleImmediately(1.0f);
    camera_->ResetForBattle();
    DebugLog::Write("Battle: カメラをリセット\n");
    defeatedCount_ = 0;
    defeatedByType_.fill(0);
    wipeoutTimer_ = 0.0f;
    resultRevealTimer_ = 0.0f;
    isNewHighScore_ = false;
    isNewCoinUnlock_ = false;
    battleTimeSeconds_ = 0.0f;
    isResultClear_ = false;
    isTimeUp_ = false;
    if (IsTutorialMode()) {
        // チュートリアルはウェーブを湧かせず、ステップ0から始める。
        lockOnTarget_ = nullptr;
        enemies_.clear();
        enemyProjectiles_.clear();
        currentWave_ = 1;
        waveBannerTimer_ = 0.0f;
        player_->TopUpCoinsTo(player_->GetMaxCoinCount());
        StartTutorialStep(0);
        isBattleReady_ = true;
        previousTimeMicroseconds_ = GetNowHiPerformanceCount();
        DebugLog::Write("Tutorial: 開始\n");
        return;
    }
    SpawnWave(1);
    DebugLog::Write("Battle: ResetBattle完了 enemies=%d\n",
                    static_cast<int>(enemies_.size()));
    isBattleReady_ = true;
    previousTimeMicroseconds_ = GetNowHiPerformanceCount();
}

void SceneManager::Update()
{
    // 入力はここで1回だけ読み、押下エッジを全消費者で共有する。
    // 戦闘中（オプション表示中を除く）はマウスを中央固定するため、
    // その状態を入力側へ知らせて移動検知の基準を切り替える。
    {
        const OptionsTuning& o = tuningConfig_.GetValues().options;
        InputBindings bindings;
        bindings.keyJump = o.keyJump;
        bindings.keyDash = o.keyDash;
        bindings.keyCoinThrow = o.keyCoinThrow;
        bindings.keyReload = o.keyReload;
        bindings.keyCoinReload = o.keyCoinReload;
        bindings.keyLockOn = o.keyLockOn;
        bindings.padJump = o.padJump;
        bindings.padDash = o.padDash;
        bindings.padCoinThrow = o.padCoinThrow;
        bindings.padReload = o.padReload;
        bindings.padCoinReload = o.padCoinReload;
        bindings.padLockOn = o.padLockOn;
        inputPoller_.SetBindings(bindings);
    }
    inputPoller_.SetMouseCaptureActive(
        currentScene_ == Scene::Battle && !isOptionsOpen_ &&
        !isTuningPreview_ && !isAnimationPreview_);
    InputState input = inputPoller_.Poll(
        tuningConfig_.GetValues().gameplay.shootTriggerThreshold);
    lastInputDevice_ = static_cast<int>(input.lastInputDevice);
    if (input.isMutePressed) {
        audioManager_.ToggleMute();
    }

    // 経過時間はマイクロ秒精度で測る。ミリ秒精度だと60fpsでも
    // 16ミリ秒と17ミリ秒が混ざり、移動やタイマーの進みが波打つ。
    const long long nowMicroseconds = GetNowHiPerformanceCount();
    float rawDeltaTime =
        static_cast<float>(nowMicroseconds - previousTimeMicroseconds_) /
        1000000.0f;
    previousTimeMicroseconds_ = nowMicroseconds;
    rawDeltaTime = std::clamp(rawDeltaTime, 0.0f, 0.05f);
    // カメラ・銃・コイン等の数値は、外部ツールの保存を実行中へ反映する。
    tuningConfig_.UpdateHotReload(rawDeltaTime);
    // コントローラー設定（トリガーの硬さ・振動のオンオフとゲイン）は
    // 自動保存された値をそのまま実行中へ反映する。
    {
        const auto& gameplay = tuningConfig_.GetValues().gameplay;
        dualSenseFeedback_.SetSettings(gameplay.triggerStiffness,
                                       gameplay.vibrationEnabled,
                                       gameplay.vibrationGain);
    }
    // オプションの開閉（ESC／Optionsボタン）。戦闘中だけ開ける。
    // 開閉直後は短い間隔を空け、同じ押下が開閉の両方に
    // 判定されて一瞬で閉じることがないようにする。
    optionsToggleCooldownSeconds_ =
        std::max(0.0f, optionsToggleCooldownSeconds_ - rawDeltaTime);
    if (currentScene_ == Scene::Battle && !isTuningPreview_ &&
        !isAnimationPreview_ && input.isPausePressed &&
        !isOptionsReturnConfirm_ &&
        optionsToggleCooldownSeconds_ <= 0.0f) {
        isOptionsOpen_ = !isOptionsOpen_;
        optionsToggleCooldownSeconds_ = 0.25f;
        if (isOptionsOpen_) {
            optionsIndex_ = 0;
            optionsTab_ = 0;
            optionsScroll_ = 0;
            // 開いたフレームの入力（決定など）をオプション側で
            // 受け取らないよう、最初の1フレームは捨てる。
            suppressOptionsInputFrames_ = 1;
        }
        audioManager_.Play(SoundEffect::UiConfirm, 0.6f);
    }
    {
        const OptionsTuning& o = tuningConfig_.GetValues().options;
        // オプション中はBGMを小さくする。
        audioManager_.SetVolumes(
            o.masterVolume * (isOptionsOpen_ ? 0.3f : 1.0f), o.bgmVolume,
            o.seVolume);
    }
    // カーソル表示とマウス入力の有効／無効を、最後に使ったデバイスで
    // 決める。コントローラー操作中はどの画面でもカーソルを出さず、
    // メニュー画面ではマウスのホバーやクリックも無効にする。マウスを
    // 動かせばカーソルが戻り、戦闘中は常にマウス視点が有効で
    // カーソルだけ隠す。プレビュー起動では操作のため常に表示する。
    {
        const bool isPreview = isTuningPreview_ || isAnimationPreview_;
        const bool isBattleGameplay =
            currentScene_ == Scene::Battle && !isOptionsOpen_ && !isPreview;
        // WIPEOUT演出中はカーソルを出さないが、クリックでの
        // スキップだけは受け付ける。
        const bool isWipeout = currentScene_ == Scene::Wipeout;
        const bool isControllerLast =
            input.lastInputDevice == LastInputDevice::Controller;
        input.isMouseInputEnabled =
            isPreview || isBattleGameplay || isWipeout || !isControllerLast;
        input.isMouseLookEnabled = isBattleGameplay;
        const bool showCursor =
            isPreview || (!isBattleGameplay && !isWipeout && !isControllerLast);
        if (previousShowCursor_ != (showCursor ? 1 : 0)) {
            previousShowCursor_ = showCursor ? 1 : 0;
            SetMouseDispFlag(showCursor ? TRUE : FALSE);
        }
    }
    const auto vibrateXbox = [this](int power, int milliseconds) {
        const auto& gameplay = tuningConfig_.GetValues().gameplay;
        if (!gameplay.vibrationEnabled || gameplay.vibrationGain <= 0.0f) {
            return;
        }
        inputPoller_.Vibrate(
            static_cast<int>(static_cast<float>(power) *
                             gameplay.vibrationGain),
            milliseconds);
    };

    const bool isCoinSlowMotion =
        currentScene_ == Scene::Battle && player_->IsCoinSlowMotionActive();
    timescaleManager_.SetTargetTimescale(
        isCoinSlowMotion
            ? std::clamp(tuningConfig_.GetValues().coin.slowTimescale,
                         0.05f, 1.0f)
            : 1.0f);
    timescaleManager_.Update(rawDeltaTime);

    const MusicMode musicMode = isTuningPreview_ || isAnimationPreview_
                                    ? MusicMode::Battle
                                : currentScene_ == Scene::Title    ? MusicMode::Title
                                : currentScene_ == Scene::Battle ||
                                          currentScene_ == Scene::Wipeout
                                      ? MusicMode::Battle
                                      : MusicMode::Result;
    audioManager_.Update(rawDeltaTime, musicMode,
                         isCoinSlowMotion ? 1.0f : 0.0f);

    // モーションブラー量はダッシュだけでなく、カメラ回転と移動速度からも
    // 作る。WIPEOUTのカット切り替えでは向きが跳ぶため、その瞬間に
    // 速度感が出る。HUDや文字は合成後に描くためぼけない。
    float cameraMotionAmount = 0.0f;
    if (camera_ != nullptr && rawDeltaTime > 0.0001f) {
        VECTOR forward = camera_->GetForwardVector();
        const float forwardLength = VSize(forward);
        if (forwardLength > 0.0001f) {
            forward = VScale(forward, 1.0f / forwardLength);
            if (hasPreviousCameraPose_) {
                const float dot = std::clamp(
                    VDot(forward, previousCameraForward_), -1.0f, 1.0f);
                const float angularSpeed =
                    std::acos(dot) / rawDeltaTime; // rad/s
                const float cameraSpeed =
                    VSize(VSub(camera_->GetPosition(),
                               previousCameraPosition_)) /
                    rawDeltaTime; // m/s
                cameraMotionAmount = std::clamp(
                    (angularSpeed - 0.35f) / 2.2f +
                        std::max(0.0f, cameraSpeed - 6.0f) / 18.0f,
                    0.0f, 1.0f);
            }
            previousCameraForward_ = forward;
            previousCameraPosition_ = camera_->GetPosition();
            hasPreviousCameraPose_ = true;
        }
    }
    // ポストプロセスの演出量を進め、発生イベントを検知する。
    shaderManager_.UpdateEffects(
        rawDeltaTime, isCoinSlowMotion ? 1.0f : 0.0f,
        player_ != nullptr ? player_->GetAimBlend() : 0.0f,
        std::max(player_ != nullptr ? player_->GetDashBlend() : 0.0f,
                 cameraMotionAmount));
    if (player_ != nullptr) {
        if (player_->GetJustCount() > previousJustCount_) {
            shaderManager_.TriggerJustEffect();
            dualSenseFeedback_.PulseJust();
            vibrateXbox(650, 110);
        }
        previousJustCount_ = player_->GetJustCount();
        const float hitPoints = player_->GetHitPoints();
        if (previousHitPoints_ >= 0.0f &&
            hitPoints < previousHitPoints_ - 0.01f &&
            player_->GetMaxHitPoints() > 0.0f) {
            shaderManager_.TriggerDamageEffect(
                (previousHitPoints_ - hitPoints) /
                player_->GetMaxHitPoints());
            dualSenseFeedback_.PulseDamage();
            vibrateXbox(800, 170);
        }
        previousHitPoints_ = hitPoints;
        const float stylePoints = player_->GetStylePoints();
        const int styleRank = stylePoints >= 1200.0f   ? 4
                              : stylePoints >= 700.0f  ? 3
                              : stylePoints >= 350.0f  ? 2
                              : stylePoints >= 150.0f  ? 1
                                                       : 0;
        if (styleRank > previousStyleRank_ && currentScene_ == Scene::Battle) {
            shaderManager_.TriggerStyleRankEffect();
        }
        previousStyleRank_ = styleRank;
    }
    // パッドのフィードバック。DualSenseはアダプティブトリガーと振動、
    // Xbox等はDxLib経由の振動を使う。どちらも失敗しても止まらない。
    if (currentScene_ == Scene::Battle && !isOptionsOpen_ &&
        player_ != nullptr) {
        if (input.isShootPressed) {
            dualSenseFeedback_.PulseShoot();
            vibrateXbox(300, 50);
        }
        const auto& gameplayTuning = tuningConfig_.GetValues().gameplay;
        // コイン投げ確定の瞬間（連打受付が終わって枚数が0に戻る）に、
        // 枚数に応じた段階的な振動をまとめて出す。
        const int pendingCoinThrowCount =
            player_->GetPendingCoinThrowCount();
        // 連打で枚数が増えるたびに、投げ振動より弱い段階振動で
        // 現在の枚数を指でも分かるようにする。
        if (pendingCoinThrowCount > previousPendingCoinThrowCount_ &&
            pendingCoinThrowCount > 0) {
            dualSenseFeedback_.PulseCoinThrow(
                pendingCoinThrowCount,
                gameplayTuning.coinThrowVibrationScale * 0.35f);
            static constexpr int kCoinSelectPower[5] = {50, 75, 105, 140,
                                                        180};
            vibrateXbox(
                static_cast<int>(
                    kCoinSelectPower[std::clamp(pendingCoinThrowCount, 1,
                                                5) -
                                     1] *
                    gameplayTuning.coinThrowVibrationScale),
                25);
        }
        if (previousPendingCoinThrowCount_ > 0 &&
            pendingCoinThrowCount == 0 && player_->HasCoinInAir()) {
            const int coinCount = previousPendingCoinThrowCount_;
            dualSenseFeedback_.PulseCoinThrow(
                coinCount, gameplayTuning.coinThrowVibrationScale);
            // Xbox側も枚数で段階的に強く・長くする。
            static constexpr int kCoinVibratePower[5] = {120, 180, 250, 330,
                                                         430};
            static constexpr int kCoinVibrateMs[5] = {35, 50, 70, 95, 130};
            const int coinIndex = std::clamp(coinCount, 1, 5) - 1;
            vibrateXbox(
                static_cast<int>(kCoinVibratePower[coinIndex] *
                                 gameplayTuning.coinThrowVibrationScale),
                kCoinVibrateMs[coinIndex]);
        }
        previousPendingCoinThrowCount_ = pendingCoinThrowCount;
        // 材質別足音振動。移動距離で足音タイミングを作り、着地でも出す。
        const VECTOR playerPosition = player_->GetPosition();
        const float supportHeight = Arena::SupportHeight(
            playerPosition.x, playerPosition.z, playerPosition.y);
        const bool isGrounded = playerPosition.y <= supportHeight + 0.08f;
        if (hasPreviousPlayerPosition_ && rawDeltaTime > 0.0f &&
            !player_->IsDead()) {
            const float moveX = playerPosition.x - previousPlayerX_;
            const float moveZ = playerPosition.z - previousPlayerZ_;
            const float horizontalDistance =
                std::sqrt(moveX * moveX + moveZ * moveZ);
            const float speed = horizontalDistance / rawDeltaTime;
            const float fallSpeed =
                (previousPlayerY_ - playerPosition.y) / rawDeltaTime;
            // 材質ごとの微振動。DualSenseは材質ごとの波形
            // （モーター比率・立ち上がり・減衰・質感）で描き分け、
            // Xboxは弱めの単発で長さだけ材質に寄せる。
            struct FootstepProfile {
                DualSenseFeedback::FootstepSurface surface;
                int xboxPower;     // 0〜1000。従来の半分以下に抑える。
                int xboxMilliseconds;
            };
            const auto profileFor = [](Arena::GroundMaterial material) {
                using Surface = DualSenseFeedback::FootstepSurface;
                switch (material) {
                case Arena::GroundMaterial::Concrete:
                    return FootstepProfile{Surface::Concrete, 45, 70};
                case Arena::GroundMaterial::MetalPlate:
                    return FootstepProfile{Surface::MetalPlate, 55, 90};
                case Arena::GroundMaterial::DarkMetal:
                    return FootstepProfile{Surface::DarkMetal, 60, 100};
                case Arena::GroundMaterial::RustMetal:
                    return FootstepProfile{Surface::RustMetal, 50, 85};
                case Arena::GroundMaterial::Grate:
                    return FootstepProfile{Surface::Grate, 48, 95};
                case Arena::GroundMaterial::Slope:
                    return FootstepProfile{Surface::Slope, 52, 130};
                }
                return FootstepProfile{Surface::Concrete, 45, 70};
            };
            const float footstepScale = std::clamp(
                gameplayTuning.footstepVibrationScale, 0.0f, 2.0f);
            const auto emitFootstep = [&](float strengthRate) {
                if (footstepScale <= 0.0f) {
                    return;
                }
                const FootstepProfile profile = profileFor(
                    Arena::GroundMaterialAt(playerPosition.x,
                                            playerPosition.z,
                                            playerPosition.y));
                dualSenseFeedback_.PulseFootstep(
                    profile.surface, strengthRate * footstepScale,
                    isNextFootLeft_);
                vibrateXbox(
                    static_cast<int>(profile.xboxPower * strengthRate *
                                     footstepScale),
                    profile.xboxMilliseconds);
                isNextFootLeft_ = !isNextFootLeft_;
            };
            if (!wasPlayerGrounded_ && isGrounded && fallSpeed > 2.5f) {
                // 着地。落下が速いほど強く、足音より少し長く。
                const float landingRate =
                    std::clamp(1.2f + fallSpeed * 0.08f, 1.2f, 1.9f);
                emitFootstep(landingRate);
                footstepDistance_ = 0.0f;
            } else if (isGrounded &&
                       speed > 0.8f && speed < 20.0f) {
                // 歩行・走行。速いほど歩幅を広く、振動も少し強くする。
                footstepDistance_ += horizontalDistance;
                const float strideLength =
                    std::clamp(1.5f + speed * 0.14f, 1.6f, 3.0f);
                if (footstepDistance_ >= strideLength) {
                    footstepDistance_ = 0.0f;
                    const float strengthRate =
                        std::clamp(0.7f + speed * 0.04f, 0.7f, 1.2f);
                    emitFootstep(strengthRate);
                }
            } else if (!isGrounded) {
                footstepDistance_ = 0.0f;
            }
        }
        previousPlayerX_ = playerPosition.x;
        previousPlayerY_ = playerPosition.y;
        previousPlayerZ_ = playerPosition.z;
        hasPreviousPlayerPosition_ = true;
        wasPlayerGrounded_ = isGrounded;
        dualSenseFeedback_.Update(
            rawDeltaTime,
            currentScene_ != Scene::Wipeout && input.isAimHeld,
                                  isCoinSlowMotion, player_->IsReloading(),
                                  player_->GetMagazineAmmo() <= 0);
    } else {
        hasPreviousPlayerPosition_ = false;
        previousPendingCoinThrowCount_ = 0;
        footstepDistance_ = 0.0f;
        dualSenseFeedback_.Update(rawDeltaTime, false, false, false, false);
    }
    if (titleScene_ != nullptr && titleScene_->ConsumeAccentEvent()) {
        shaderManager_.TriggerTitleAccentEffect();
    }

    if (isAnimationPreview_) {
        shaderManager_.BeginFrame();
        UpdateAnimationPreview(input, rawDeltaTime);
        shaderManager_.EndFrame(battleTimeSeconds_);
        return;
    }
    if (isTuningPreview_) {
        shaderManager_.BeginFrame();
        UpdatePreview(input, rawDeltaTime);
        shaderManager_.EndFrame(battleTimeSeconds_);
        return;
    }
    shaderManager_.BeginFrame();
    switch (currentScene_) {
    case Scene::Title:
        UpdateTitle(input, rawDeltaTime);
        break;
    case Scene::Battle:
        if (isOptionsOpen_) {
            // ポーズ中は時間を進めずに戦闘画面だけ描き直し、
            // その上へオプションを重ねる。
            if (suppressOptionsInputFrames_ > 0) {
                --suppressOptionsInputFrames_;
            } else {
                UpdateOptions(input);
            }
            InputState neutral;
            neutral.mouseX = input.mouseX;
            neutral.mouseY = input.mouseY;
            // オプション中はマウス固定を抜き、自由に動かせるようにする。
            neutral.isMouseInputEnabled = false;
            neutral.isMouseLookEnabled = false;
            UpdateBattle(neutral, 0.0f);
            DrawOptions();
        } else {
            UpdateBattle(input, rawDeltaTime);
        }
        break;
    case Scene::Wipeout:
        UpdateWipeout(input, rawDeltaTime);
        break;
    case Scene::Result:
        UpdateResult(input, rawDeltaTime);
        break;
    }
    shaderManager_.EndFrame(battleTimeSeconds_);
    // F12でスクリーンショットを screenshots/ へ保存する。
    const bool isScreenshotKeyDown = CheckHitKey(KEY_INPUT_F12) != 0;
    if (isScreenshotKeyDown && !wasScreenshotKeyDown_) {
        std::error_code error;
        std::filesystem::create_directories("screenshots", error);
        char fileName[128];
        std::snprintf(fileName, sizeof(fileName),
                      "screenshots/shot_%u.png", GetNowCount());
        int width = 0;
        int height = 0;
        GetDrawScreenSize(&width, &height);
        SaveDrawScreenToPNG(0, 0, width, height, fileName);
    }
    wasScreenshotKeyDown_ = isScreenshotKeyDown;
}

void SceneManager::UpdateTitle(const InputState& input, float deltaTime)
{
    titleElapsedSeconds_ += deltaTime;
    if (!titleBackdropReady_) {
        // 背景用にプレイヤーを中央へ置き、待機モーションを再生する。
        titleBackdropReady_ = true;
        camera_->ResetForBattle();
        player_->SetPreviewPose(VGet(0.0f, 0.0f, -16.0f), 0.0f);
        player_->PreviewPlayAnimation(0);
    }
    const TitleAction action = titleScene_->Update(deltaTime, input);
    try {
        if (action == TitleAction::ExitGame) {
            isExitRequested_ = true;
        }
        if (action == TitleAction::StartLoading && !isLoading_) {
            gameMode_ = titleScene_->GetSelectedMode();
            BeginLoading();
        }
        if (isLoading_) {
            UpdateLoading(deltaTime);
        }
    } catch (const std::exception& exception) {
        // ロード準備の例外で終了させず、戦闘準備へ直接進める。
        DebugLog::Write("Loading: 例外を捕捉して戦闘準備へ %s\n",
                        exception.what());
        isLoading_ = false;
        if (!isBattlePrepared_) {
            ResetBattle();
            isBattlePrepared_ = true;
        }
        titleScene_->BeginBattleTransition();
        isBattleTransition_ = true;
    } catch (...) {
        DebugLog::Write("Loading: 不明な例外を捕捉して戦闘準備へ\n");
        isLoading_ = false;
        if (!isBattlePrepared_) {
            ResetBattle();
            isBattlePrepared_ = true;
        }
        titleScene_->BeginBattleTransition();
        isBattleTransition_ = true;
    }

    // アリーナとモデルを3D背景として描き、その上へロゴとメニューを重ねる。
    const TuningValues& tuning = tuningConfig_.GetValues();
    // 新構成ではプレイヤーを左前景へ置き、ステージを見ている後ろ姿に
    // する。旧表示では従来どおり中央基壇の前に置く。影パスでも同じ
    // 位置で描けるよう、描画前に姿勢を決める。
    const bool useClassicTitle = tuning.title.useClassicTitle;
    // ロード中にチュートリアルの練習場を用意済みでも、タイトル背景は
    // 本編アリーナのままにする。実際のステージと合わせるためであり、
    // 練習場へ切り替わるのは戦闘へ入ってからである。
    const Arena::StageLayout preparedLayout = Arena::GetStageLayout();
    Arena::SetStageLayout(Arena::StageLayout::MainArena);
    const VECTOR titlePlayerPosition =
        useClassicTitle
            ? VGet(0.0f, 1.2f, -5.0f)
            : VGet(-2.55f, Arena::GroundHeight(-2.55f, -10.3f), -10.3f);
    const float titlePlayerYaw =
        useClassicTitle
            ? std::sin(titleElapsedSeconds_ * 0.35f) * 0.45f
            : 0.30f + std::sin(titleElapsedSeconds_ * 0.35f) * 0.06f;
    player_->SetPreviewPose(titlePlayerPosition, titlePlayerYaw);
    // ライトと影を先に用意する。影パスは描画先とカメラを切り替えるため、
    // 終了後に描画先を戻し、この後のカメラ設定で上書きする。
    SceneLighting::Apply(tuning, VGet(0.0f, 1.2f, -5.0f),
                         titleElapsedSeconds_);
    if (SceneLighting::BeginShadowPass(tuning, VGet(0.0f, 1.2f, -5.0f))) {
        Arena::DrawShadowCasters(VGet(0.0f, 1.2f, -5.0f),
                                 tuning.lights.shadowAreaSize);
        // 戦闘の敵はタイトル背景へ描かない。消し忘れがあっても
        // ここで止まるよう、描画側でも防御する。
        player_->Draw();
        SceneLighting::EndShadowPass();
        shaderManager_.RestoreWorldDrawScreen();
    }
    // 床の平面反射用に、鏡像カメラでステージとプレイヤーを描く。
    // 反射パスは描画先とカメラを切り替えるため、終了後に描画先を
    // 戻し、この後のカメラ設定で上書きする。開始に失敗した場合も
    // 描画先を戻すため、復帰は無条件に行う。
    if (SceneLighting::BeginReflectionPass(
            tuning, titleScene_->GetCameraPosition(),
            titleScene_->GetCameraTarget(),
            tuning.camera.normalFieldOfViewDegrees * DX_PI_F / 180.0f)) {
        Arena::DrawReflection();
        SceneLighting::SetReceiverEnabled(true);
        player_->Draw();
        SceneLighting::SetReceiverEnabled(false);
        SceneLighting::EndReflectionPass();
    }
    // ボリュメトリック用に、本カメラから見た深度を描く。ステージは
    // 前フレームの形状、プレイヤーは今の姿勢で描く。開始に失敗した
    // 場合も描画先を戻すため、復帰は無条件に行う。
    if (SceneLighting::BeginVolumetricDepthPass(
            tuning, titleScene_->GetCameraPosition(),
            titleScene_->GetCameraTarget(),
            tuning.camera.normalFieldOfViewDegrees * DX_PI_F / 180.0f)) {
        Arena::DrawVolumetricDepth();
        player_->Draw();
        SceneLighting::EndVolumetricDepthPass();
    }
    shaderManager_.RestoreWorldDrawScreen();
    SetCameraNearFar(0.1f, 400.0f);
    SetupCamera_Perspective(
        tuning.camera.normalFieldOfViewDegrees * DX_PI_F / 180.0f);
    SetCameraPositionAndTarget_UpVecY(titleScene_->GetCameraPosition(),
                                      titleScene_->GetCameraTarget());
    Arena::Draw(titleElapsedSeconds_);
    Arena::DrawContactShadow(titlePlayerPosition, 0.55f);
    Arena::SetStageLayout(preparedLayout);
    player_->UpdatePreviewAnimation(deltaTime);
    SceneLighting::SetReceiverEnabled(true);
    player_->Draw();
    SceneLighting::SetReceiverEnabled(false);
    titleScene_->DrawWorldEffects();
    effectManager_.Update();
    effectManager_.Draw();
    // 霧と光の滲みは世界像へ合成し、ロゴとメニューは影響を受けない。
    SceneLighting::DrawVolumetricOverlay(tuning, 1.0f, false);
    // ロゴとメニューはポストプロセスの後に描き、読みやすさを保つ。
    shaderManager_.CompositeWorld();
    titleScene_->DrawOverlay();

    if (isBattleTransition_ && titleScene_->IsBattleTransitionFinished()) {
        isBattleTransition_ = false;
        isBattleReady_ = false;
        titleBackdropReady_ = false;
        previousTimeMicroseconds_ = GetNowHiPerformanceCount();
        currentScene_ = Scene::Battle;
        DebugLog::Write("Battle: 戦闘シーンへ遷移\n");
    }
}

void SceneManager::BeginLoading()
{
    if (isLoading_ || titleScene_ == nullptr || player_ == nullptr ||
        camera_ == nullptr) {
        DebugLog::Write("Loading: 開始を中止 isLoading=%d title=%p player=%p camera=%p\n",
                        isLoading_ ? 1 : 0,
                        static_cast<void*>(titleScene_.get()),
                        static_cast<void*>(player_.get()),
                        static_cast<void*>(camera_.get()));
        return;
    }
    isLoading_ = true;
    DebugLog::Write("Loading: モード決定 mode=%s\n",
                    gameMode_ == GameMode::Rush ? "RUSH" : "NORMAL");
    DebugLog::Write("Loading: 開始SEを再生\n");
    audioManager_.Play(SoundEffect::LoadingStart);
    DebugLog::Write("Loading: 開始SEを再生済み\n");
    isBattleTransition_ = false;
    loadingSeconds_ = 0.0f;
    loadingStallSeconds_ = 0.0f;
    loadingReadySeconds_ = 0.0f;
    loadingDoneCount_ = 0;
    loadingStepIndex_ = 0;
    isBattlePrepared_ = false;
    asyncLoadItems_.clear();

    // 戦闘用アセットは起動時に読み込み済みであり、タイトル背景でも使用中である。
    // ここで同じモデル・画像・音声を非同期で二重に読み込み、確認用ハンドルを
    // 削除すると、使用中の複製モデルや派生元を壊す場合がある。特に未完了の
    // 非同期ハンドル削除と、タイムアウト時の同期二重読み込みは危険なため行わない。
    // 代わりに、存在確認と戦闘準備を1フレーム1段階ずつ進める。
    const TuningValues& tuning = tuningConfig_.GetValues();
    const auto addCheck = [this](const std::string& path, const char* label) {
        if (path.empty()) {
            return;
        }
        AsyncLoadItem item;
        item.path = path;
        // 設定パスはUTF-8や外部フォルダの文字列であり得る。
        // std::filesystem::pathへの変換は、変換できない文字列で例外を
        // 投げて未捕捉のまま終了する場合があるため、ここでは使わない。
        const size_t separator = path.find_last_of("/\\");
        const std::string fileName = separator == std::string::npos
                                         ? path
                                         : path.substr(separator + 1);
        item.label = fileName.empty() ? label
                                      : std::string(label) + " : " + fileName;
        asyncLoadItems_.push_back(item);
    };
    addCheck(tuning.title.logoPath, "TITLE LOGO");
    addCheck(tuning.player.modelPath, "PLAYER MODEL");
    addCheck(tuning.player.idle.path, "PLAYER ANIMATION");
    addCheck(tuning.player.move.path, "PLAYER ANIMATION");
    addCheck(tuning.player.jump.path, "PLAYER ANIMATION");
    addCheck(tuning.player.dodge.path, "PLAYER ANIMATION");
    addCheck(tuning.player.aim.path, "PLAYER ANIMATION");
    addCheck(tuning.enemy.modelPath, "ENEMY MODEL");
    addCheck(tuning.enemy.idle.path, "ENEMY ANIMATION");
    addCheck(tuning.enemy.move.path, "ENEMY ANIMATION");
    addCheck(tuning.enemy.attack.path, "ENEMY ANIMATION");
    addCheck(tuning.gun.modelPath, "GUN MODEL");
    const AudioFileTuning* audioFiles[] = {
        &tuning.audio.titleMusic, &tuning.audio.battleMusic,
        &tuning.audio.shoot,      &tuning.audio.coinThrow,
        &tuning.audio.coinHit,    &tuning.audio.reflect,
        &tuning.audio.justReflect, &tuning.audio.enemyHit,
        &tuning.audio.enemyKill,  &tuning.audio.waveStart,
        &tuning.audio.missionClear, &tuning.audio.gameOver,
        &tuning.audio.titleIntroShoot, &tuning.audio.titleIntroReflect,
        &tuning.audio.titleLogoLand, &tuning.audio.menuMove,
        &tuning.audio.menuConfirm, &tuning.audio.menuCancel,
        &tuning.audio.modeSelect, &tuning.audio.loadingStart,
        &tuning.audio.loadingComplete, &tuning.audio.battleStart,
    };
    for (const AudioFileTuning* audioFile : audioFiles) {
        addCheck(audioFile->path, "SOUND");
    }
    // 最後の段階で戦闘状態を用意する。
    AsyncLoadItem prepareItem;
    prepareItem.label = "PREPARING ARENA";
    asyncLoadItems_.push_back(prepareItem);
    DebugLog::Write("Loading: 段階準備を開始 steps=%d\n",
                    static_cast<int>(asyncLoadItems_.size()));
    titleScene_->SetLoadingProgress(0.0f, "PREPARING ARENA");
}

void SceneManager::UpdateLoading(float deltaTime)
{
    if (!isLoading_ || titleScene_ == nullptr) {
        return;
    }
    loadingSeconds_ += std::max(0.0f, deltaTime);

    // 1フレームに1段階だけ進め、ロード画面のアニメーションを止めない。
    // ファイルが無い項目は失敗として記録するだけで、戦闘開始は止めない。
    // 実体は起動時に読み込み済みか、代替表示・合成音でまかなわれる。
    if (loadingStepIndex_ < static_cast<int>(asyncLoadItems_.size())) {
        AsyncLoadItem& item =
            asyncLoadItems_[static_cast<size_t>(loadingStepIndex_)];
        const bool isPrepareStep =
            loadingStepIndex_ ==
            static_cast<int>(asyncLoadItems_.size()) - 1;
        DebugLog::Write("Loading: 段階開始 %d/%d %s path=%s\n",
                        loadingStepIndex_ + 1,
                        static_cast<int>(asyncLoadItems_.size()),
                        item.label.c_str(), item.path.c_str());
        try {
            if (isPrepareStep) {
                if (!isBattlePrepared_) {
                    ResetBattle();
                    isBattlePrepared_ = true;
                }
            } else {
                // 存在確認もfilesystem変換を通さない。開けない場合は
                // 欠落として代替表示・合成音で継続する。
                std::ifstream file(item.path, std::ios::binary);
                item.isFailed = !file.good();
                if (item.isFailed) {
                    DebugLog::Write(
                        "Loading: ファイルが無いため代替で継続 path=%s\n",
                        item.path.c_str());
                }
            }
        } catch (const std::exception& exception) {
            // 異常な設定や確保失敗でも、ロードで終了させず戦闘へ進める。
            item.isFailed = true;
            if (isPrepareStep) {
                isBattlePrepared_ = true;
            }
            DebugLog::Write("Loading: 段階で例外を捕捉 %s\n",
                            exception.what());
        } catch (...) {
            item.isFailed = true;
            if (isPrepareStep) {
                isBattlePrepared_ = true;
            }
            DebugLog::Write("Loading: 段階で不明な例外を捕捉\n");
        }
        item.isDone = true;
        ++loadingStepIndex_;
        DebugLog::Write("Loading: 段階完了 %d/%d %s failed=%d\n",
                        loadingStepIndex_,
                        static_cast<int>(asyncLoadItems_.size()),
                        item.label.c_str(), item.isFailed ? 1 : 0);
    }

    const int totalCount = static_cast<int>(asyncLoadItems_.size());
    const int doneCount = std::clamp(loadingStepIndex_, 0, totalCount);
    loadingDoneCount_ = doneCount;
    const float loadRate = totalCount <= 0
                               ? 1.0f
                               : static_cast<float>(doneCount) /
                                     static_cast<float>(totalCount);
    float minimumSeconds = tuningConfig_.GetValues().loading.minimumSeconds;
    if (!std::isfinite(minimumSeconds)) {
        minimumSeconds = 1.4f;
    }
    minimumSeconds = std::clamp(minimumSeconds, 0.01f, 30.0f);
    const float timeRate =
        std::clamp(loadingSeconds_ / minimumSeconds, 0.0f, 1.0f);
    const float progress = std::min(loadRate, timeRate);
    const bool isLoadFinished =
        doneCount >= totalCount && loadingSeconds_ >= minimumSeconds;

    std::string currentLabel = "PREPARING ARENA";
    if (doneCount < totalCount) {
        currentLabel = asyncLoadItems_[static_cast<size_t>(doneCount)].label;
    }
    std::string debugText;
#ifdef _DEBUG
    {
        char buffer[192];
        std::snprintf(buffer, sizeof(buffer),
                      "DEBUG step=%d/%d time=%.2fs prepared=%d",
                      doneCount, totalCount, loadingSeconds_,
                      isBattlePrepared_ ? 1 : 0);
        debugText = buffer;
    }
#endif

    if (!isLoadFinished) {
        titleScene_->SetLoadingProgress(progress, currentLabel, debugText);
        return;
    }
    loadingReadySeconds_ += std::max(0.0f, deltaTime);
    titleScene_->SetLoadingProgress(1.0f, "READY", debugText);
    if (loadingReadySeconds_ < kLoadingReadyHoldSeconds) {
        return;
    }

    asyncLoadItems_.clear();
    loadingStepIndex_ = 0;
    isLoading_ = false;
    DebugLog::Write("Loading: 完了、戦闘遷移へ\n");
    audioManager_.Play(SoundEffect::LoadingComplete);
    if (!isBattlePrepared_) {
        ResetBattle();
        isBattlePrepared_ = true;
    }
    titleScene_->SetLoadingProgress(1.0f, "READY");
    titleScene_->BeginBattleTransition();
    isBattleTransition_ = true;
}

namespace {
/// @brief オプションの行数。描画と入力で同じ数を使う。
constexpr int kOptionsRowCount = 25;
constexpr int kOptionsVisibleRows = 9;
const char* const kOptionsLabels[kOptionsRowCount] = {
    "ゲームに戻る",       "全体音量",           "BGM音量",
    "SE音量",             "カメラ感度",         "モーションブラー",
    "明るさ",             "ブルーム",           "被写界深度",
    "VFXの量",            "振動",               "トリガーの硬さ",
    "キー：ジャンプ",     "キー：ダッシュ",     "キー：コイン投げ",
    "キー：リロード",     "キー：コインリロード", "キー：ロックオン",
    "PS5：ジャンプ",      "PS5：ダッシュ",      "PS5：コイン投げ",
    "PS5：リロード",      "PS5：コインリロード", "PS5：ロックオン",
    "タイトルへ戻る",
};
// キーキャップ風の操作ヒント。最後に使ったデバイスで記号を切り替える。
struct KeyHint {
    const char* controllerKey;
    const char* keyboardKey;
    const char* mouseKey;
    const char* label;
};

int KeyHintTextWidth(const char* text, const UiDraw::Layout& layout)
{
    int width = 0;
    for (const unsigned char* p =
             reinterpret_cast<const unsigned char*>(text);
         *p != 0; ++p) {
        if (*p < 0x80) {
            width += layout.Scale(9.0f);
        } else if ((*p & 0xC0) != 0x80) {
            width += layout.Scale(17.0f);
        }
    }
    return width;
}

/// @brief ヒント列を中央揃えで描く。device: 0マウス 1キーボード 2コントローラー。
void DrawKeyHints(int centerX, int y, int device, const KeyHint* hints,
                  int hintCount, const UiDraw::Layout& layout,
                  const TuningConfig* tuningConfig)
{
    const int capHeight = layout.Scale(30.0f);
    const int gap = layout.Scale(22.0f);
    int totalWidth = 0;
    for (int i = 0; i < hintCount; ++i) {
        const char* key = device == 2   ? hints[i].controllerKey
                          : device == 0 ? hints[i].mouseKey
                                        : hints[i].keyboardKey;
        const int iconWidth = UiDraw::KeyIconDrawWidth(
            tuningConfig, device, key, capHeight);
        totalWidth += (iconWidth > 0
                           ? iconWidth
                           : KeyHintTextWidth(key, layout) +
                                 layout.Scale(22.0f)) +
                      layout.Scale(8.0f) +
                      KeyHintTextWidth(hints[i].label, layout);
        if (i + 1 < hintCount) {
            totalWidth += gap;
        }
    }
    int x = centerX - totalWidth / 2;
    for (int i = 0; i < hintCount; ++i) {
        const char* key = device == 2   ? hints[i].controllerKey
                          : device == 0 ? hints[i].mouseKey
                                        : hints[i].keyboardKey;
        const int iconWidth = UiDraw::KeyIconDrawWidth(
            tuningConfig, device, key, capHeight);
        const int capWidth =
            iconWidth > 0
                ? iconWidth
                : KeyHintTextWidth(key, layout) + layout.Scale(22.0f);
        if (!UiDraw::DrawKeyIcon(tuningConfig, device, key, x, y,
                                 capHeight)) {
            UiDraw::DrawSlantedPanel(x, y, capWidth, capHeight,
                                     layout.Scale(6.0f),
                                     UiDraw::ColorPanelLight(), 235,
                                     device == 2 ? UiDraw::ColorGold()
                                                 : UiDraw::ColorCyan(),
                                     255);
            UiDraw::DrawText(x + capWidth / 2, y + layout.Scale(4.0f), key,
                             UiDraw::ColorText(), UiDraw::FontRole::Caption,
                             1.0f, 255, UiDraw::TextAlign::Center);
        }
        x += capWidth + layout.Scale(8.0f);
        UiDraw::DrawText(x, y + layout.Scale(4.0f), hints[i].label,
                         UiDraw::ColorMuted(), UiDraw::FontRole::Caption,
                         1.0f, 240);
        x += KeyHintTextWidth(hints[i].label, layout) + gap;
    }
}

/// @brief オプションのタブ。行番号は kOptionsLabels の添字。
struct OptionsTab {
    const char* label;
    const int* rows;
    int rowCount;
};
const int kOptionsGameRows[] = {0, 24};
const int kOptionsAudioRows[] = {1, 2, 3};
const int kOptionsVideoRows[] = {5, 6, 7, 8, 9};
const int kOptionsControlRows[] = {4, 12, 13, 14, 15, 16, 17,
                                   18, 19, 20, 21, 22, 23};
const int kOptionsControllerRows[] = {10, 11};
const OptionsTab kOptionsTabs[] = {
    {"ゲーム", kOptionsGameRows, 2},
    {"音量", kOptionsAudioRows, 3},
    {"映像", kOptionsVideoRows, 5},
    {"操作", kOptionsControlRows, 13},
    {"コントローラー", kOptionsControllerRows, 2},
};
constexpr int kOptionsTabCount =
    static_cast<int>(sizeof(kOptionsTabs) / sizeof(kOptionsTabs[0]));

/// @brief タブを範囲内へ丸めて返す。
const OptionsTab& OptionsTabAt(int tab)
{
    return kOptionsTabs[std::clamp(tab, 0, kOptionsTabCount - 1)];
}

/// @brief 行がタブ内の何番目か。無ければ0。
int OptionsRowPosition(const OptionsTab& tab, int row)
{
    for (int i = 0; i < tab.rowCount; ++i) {
        if (tab.rows[i] == row) {
            return i;
        }
    }
    return 0;
}

/// @brief スクロール位置を表示可能な範囲へ丸める。
int ClampOptionsScroll(const OptionsTab& tab, int scroll)
{
    return std::clamp(scroll, 0,
                      std::max(0, tab.rowCount - kOptionsVisibleRows));
}

const char* const kKeyChoices[] = {
    "Space", "Shift", "Enter", "Tab", "Q", "E", "R", "F", "G", "C",
    "X",     "Z",     "V",     "B",   "N", "M", "1", "2", "3", "4",
};
constexpr int kKeyChoiceCount =
    static_cast<int>(sizeof(kKeyChoices) / sizeof(kKeyChoices[0]));
const int kPadChoices[] = {0, 1, 2, 3, 4, 5, 10, 11};
const char* const kPadChoiceLabels[] = {"□", "×", "○", "△",
                                        "L1", "R1", "L3", "R3"};
constexpr int kPadChoiceCount =
    static_cast<int>(sizeof(kPadChoices) / sizeof(kPadChoices[0]));

std::string CycleKeyChoice(const std::string& current, int direction)
{
    int index = 0;
    for (int i = 0; i < kKeyChoiceCount; ++i) {
        if (current == kKeyChoices[i]) {
            index = i;
            break;
        }
    }
    index = (index + direction) % kKeyChoiceCount;
    if (index < 0) {
        index += kKeyChoiceCount;
    }
    return kKeyChoices[index];
}

int CyclePadChoice(int current, int direction)
{
    int index = 0;
    for (int i = 0; i < kPadChoiceCount; ++i) {
        if (current == kPadChoices[i]) {
            index = i;
            break;
        }
    }
    index = (index + direction) % kPadChoiceCount;
    if (index < 0) {
        index += kPadChoiceCount;
    }
    return kPadChoices[index];
}

const char* PadChoiceLabel(int button)
{
    for (int i = 0; i < kPadChoiceCount; ++i) {
        if (button == kPadChoices[i]) {
            return kPadChoiceLabels[i];
        }
    }
    return "?";
}
} // namespace

void SceneManager::AdjustOption(int row, int direction)
{
    TuningValues& values = tuningConfig_.GetMutableValues();
    const auto step = [direction](float& value, float amount, float low,
                                  float high) {
        value = std::clamp(value + amount * static_cast<float>(direction),
                           low, high);
    };
    switch (row) {
    case 1: step(values.options.masterVolume, 0.05f, 0.0f, 1.0f); break;
    case 2: step(values.options.bgmVolume, 0.05f, 0.0f, 1.0f); break;
    case 3: step(values.options.seVolume, 0.05f, 0.0f, 1.0f); break;
    case 4: {
        const float rate = direction > 0 ? 1.1f : (1.0f / 1.1f);
        values.camera.mouseSensitivity = std::clamp(
            values.camera.mouseSensitivity * rate, 0.0005f, 0.01f);
        values.camera.stickYawSpeed = std::clamp(
            values.camera.stickYawSpeed * rate, 0.5f, 8.0f);
        values.camera.stickPitchSpeed = std::clamp(
            values.camera.stickPitchSpeed * rate, 0.5f, 8.0f);
        break;
    }
    case 5: step(values.shader.motionBlurStrength, 0.05f, 0.0f, 1.0f); break;
    case 6: step(values.lights.brightness, 0.05f, 0.3f, 2.0f); break;
    case 7: step(values.shader.bloomStrength, 0.05f, 0.0f, 2.0f); break;
    case 8: step(values.shader.depthOfFieldStrength, 0.05f, 0.0f, 1.0f); break;
    case 9: step(values.shader.vfxAmount, 0.1f, 0.0f, 2.0f); break;
    case 10:
        values.gameplay.vibrationEnabled =
            direction > 0 ? true : !values.gameplay.vibrationEnabled;
        if (direction < 0) {
            values.gameplay.vibrationEnabled = false;
        }
        break;
    case 11: step(values.gameplay.triggerStiffness, 0.05f, 0.0f, 3.0f); break;
    case 12: values.options.keyJump = CycleKeyChoice(values.options.keyJump, direction); break;
    case 13: values.options.keyDash = CycleKeyChoice(values.options.keyDash, direction); break;
    case 14: values.options.keyCoinThrow = CycleKeyChoice(values.options.keyCoinThrow, direction); break;
    case 15: values.options.keyReload = CycleKeyChoice(values.options.keyReload, direction); break;
    case 16: values.options.keyCoinReload = CycleKeyChoice(values.options.keyCoinReload, direction); break;
    case 17: values.options.keyLockOn = CycleKeyChoice(values.options.keyLockOn, direction); break;
    case 18: values.options.padJump = CyclePadChoice(values.options.padJump, direction); break;
    case 19: values.options.padDash = CyclePadChoice(values.options.padDash, direction); break;
    case 20: values.options.padCoinThrow = CyclePadChoice(values.options.padCoinThrow, direction); break;
    case 21: values.options.padReload = CyclePadChoice(values.options.padReload, direction); break;
    case 22: values.options.padCoinReload = CyclePadChoice(values.options.padCoinReload, direction); break;
    case 23: values.options.padLockOn = CyclePadChoice(values.options.padLockOn, direction); break;
    default: return;
    }
    tuningConfig_.SaveOptions();
    audioManager_.Play(SoundEffect::MenuMove, 0.5f);
}

void SceneManager::ClearBattleObjects()
{
    // 借用ポインタを先に外し、敵・敵弾・コイン・弾道・パーティクル・
    // ダメージ表示・Effekseerエフェクトをまとめて消す。タイトルへ戻る
    // 全経路（オプション・リザルト・WIPEOUT後・チュートリアル途中）で
    // 必ずここを通す。次に始める敵はロード中のResetBattleで湧かせる。
    lockOnTarget_ = nullptr;
    enemies_.clear();
    enemyProjectiles_.clear();
    if (player_ != nullptr) {
        player_->EndWipeoutPose();
        // コイン・弾道・パーティクル・ダメージ表示も含めて戻す。
        player_->ResetForBattle();
    }
    effectManager_.StopAllEffects();
    timescaleManager_.SetTimescaleImmediately(1.0f);
    waveBannerTimer_ = 0.0f;
    wipeoutTimer_ = 0.0f;
    previousPendingCoinThrowCount_ = 0;
    previousJustCount_ = 0;
    previousHitPoints_ = -1.0f;
    hasPreviousPlayerPosition_ = false;
    footstepDistance_ = 0.0f;
    isBattleReady_ = false;
    isBattlePrepared_ = false;
}

void SceneManager::ReturnToTitle()
{
    // 現在の結果は保存せずにタイトルへ戻る。
    isOptionsOpen_ = false;
    isOptionsReturnConfirm_ = false;
    isLoading_ = false;
    isBattleTransition_ = false;
    asyncLoadItems_.clear();
    ClearBattleObjects();
    // タイトル背景と次回の本編が練習場のままにならないよう戻す。
    Arena::SetStageLayout(Arena::StageLayout::MainArena);
    if (titleScene_ != nullptr) {
        titleScene_->Reset(false);
    }
    titleBackdropReady_ = false;
    titleElapsedSeconds_ = 0.0f;
    currentScene_ = Scene::Title;
    inputPoller_.Reset();
}

void SceneManager::ReturnToTitleFromOptions()
{
    ReturnToTitle();
}

// ---------------------------------------------------------------------------
// チュートリアル
// 遊び方が分からない人でも迷わないよう、急に始めず、敵は止まった的
// にして、1操作ずつ成功体験を積ませる。メインは銃撃で、コインは
// 切り札として後から渡す。順番は自由に動く→銃で倒す→コインを
// 投げて撃ち抜く（頂点ジャストはここで知らせる）→弱点マーク→
// 置きコイン→弾反射→止まった的を全部倒す。コインの使い分けは
// 全部実際に試してから締めの実戦へ入る。
// 表示は下部の細い帯に1行とキー表示だけとし、段階表示は出さない。
// 場所は本編アリーナではなく、平坦で密度の低い専用の練習場とし、
// 的の配置が中央基壇やスロープに引きずられないようにする。
// オプションの開き方は本編と同じで、クリア時はWIPEOUT演出を出す。
// スコアとハイスコアには影響しない（EnterResult側で保存を止める）。
// ---------------------------------------------------------------------------

namespace {

/// @brief チュートリアルのステップ数。
constexpr int kTutorialStepCount = 8;
/// @brief 最後のステップ（止まった的を全部倒す）の番号。
constexpr int kTutorialFinalStep = kTutorialStepCount - 1;

} // namespace

void SceneManager::SpawnTutorialEnemy(int enemyTypeIndex, float lateralOffset,
                                      float forwardDistance)
{
    const EnemyType type =
        static_cast<EnemyType>(std::clamp(enemyTypeIndex, 0, 4));
    // プレイヤーの正面、少し離れた場所へ出す。壁際でもアリーナ内へ収める。
    VECTOR forward = camera_ != nullptr ? camera_->GetForwardXZ()
                                        : VGet(0.0f, 0.0f, 1.0f);
    const float forwardLength =
        std::sqrt(forward.x * forward.x + forward.z * forward.z);
    forward = forwardLength > 0.001f
                  ? VGet(forward.x / forwardLength, 0.0f,
                         forward.z / forwardLength)
                  : VGet(0.0f, 0.0f, 1.0f);
    const VECTOR playerPosition = player_->GetPosition();
    const float limit = Arena::ActiveHalfSize() - 3.0f;
    // 実戦で複数体を並べられるよう、正面方向と直交する横ずれを受ける。
    const VECTOR side = VGet(forward.z, 0.0f, -forward.x);
    const VECTOR desiredPosition = VGet(
        std::clamp(playerPosition.x + forward.x * forwardDistance +
                       side.x * lateralOffset,
                   -limit, limit),
        0.0f,
        std::clamp(playerPosition.z + forward.z * forwardDistance +
                       side.z * lateralOffset,
                   -limit, limit));
    // 練習場は平坦だが、壁際や標識柱の近くでは希望位置が境界の
    // 外へ出ることがある。歩行可能で見える場所へ寄せてから置く。
    std::vector<VECTOR> existingPositions;
    for (const std::unique_ptr<Enemy>& existing : enemies_) {
        existingPositions.push_back(existing->GetPosition());
    }
    const VECTOR spawnPosition = FindWalkableSpawnPosition(
        desiredPosition, SpawnMarginForType(type), playerPosition.y,
        &existingPositions, &playerPosition, &forward,
        type == EnemyType::Boss);
    auto enemy = std::make_unique<Enemy>(assetManager_, spawnPosition, type,
                                         tuningConfig_);
    enemy->SetNavMesh(&navMesh_);
    // チュートリアルの敵は動かさず、止まった的として置く。
    enemy->SetStationaryTarget(true);
    if (type == EnemyType::Boss) {
        // チュートリアルのボスは倒し切れるよう、最初から削っておく。
        enemy->ApplyHit(enemy->GetMaxHitPoints() * 0.62f, 0.0f);
    }
    enemies_.push_back(std::move(enemy));
    DebugLog::Write("Tutorial: 敵を配置 step=%d type=%d\n", tutorialStep_,
                    enemyTypeIndex);
}

void SceneManager::StartTutorialStep(int step)
{
    tutorialStep_ = std::clamp(step, 0, kTutorialFinalStep);
    tutorialStepSeconds_ = 0.0f;
    tutorialProgress_ = 0.0f;
    tutorialCount_ = 0;
    tutorialFlagA_ = false;
    tutorialPrevRicochetHitCount_ =
        player_ != nullptr ? player_->GetRicochetHitCount() : 0;
    tutorialPrevPlacedDetonationCount_ =
        player_ != nullptr ? player_->GetPlacedCoinDetonationCount() : 0;
    tutorialPrevBulletReflectCount_ =
        player_ != nullptr ? player_->GetBulletReflectCount() : 0;
    tutorialPrevWeakMarkCount_ =
        player_ != nullptr ? player_->GetWeakMarkCount() : 0;
    tutorialPrevCoinReloadSuccessCount_ =
        player_ != nullptr ? player_->GetCoinReloadSuccessCount() : 0;
    tutorialHasCameraYaw_ = false;
    tutorialHasPlayerPosition_ = false;
    waveBannerTimer_ = 0.0f;
    lockOnTarget_ = nullptr;
    enemyProjectiles_.clear();
    if (player_ != nullptr) {
        // 区切りごとに回復し、コインも満タンから始められるようにする。
        player_->RestoreHitPoints();
        player_->TopUpCoinsTo(player_->GetMaxCoinCount());
    }
    // EnemyTypeの並び: 0近接 1射撃 2大型 3盾 4ボス。
    switch (tutorialStep_) {
    case 0: // 自由に動く。敵は出さず、まず操作に慣れてもらう。
        enemies_.clear();
        break;
    case 1: // 銃で倒す。的を1体だけ置く。
        enemies_.clear();
        SpawnTutorialEnemy(0);
        break;
    case 2: // コインを投げて撃ち抜く。
    case 4: // 弱点マーク。構えて投げ、マークして銃で倒す。
        if (enemies_.empty()) {
            SpawnTutorialEnemy(0);
        }
        break;
    case 3: // コインリロード。満タンだと始まらないため、少し減らしておく。
        enemies_.clear();
        if (player_ != nullptr) {
            player_->ConsumeCoins(
                std::max(0, player_->GetMaxCoinCount() - 2));
        }
        break;
    case 5: // 置きコイン。起爆が敵へ届く近さに的を1体置く。
        enemies_.clear();
        SpawnTutorialEnemy(0, 0.0f, 5.5f);
        break;
    case 6: // 弾反射。止まった射撃型が一定間隔で弾を出す。
        enemies_.clear();
        SpawnTutorialEnemy(1, 0.0f, 12.0f);
        break;
    default: // 最後は止まった的を3体並べて、全部倒して締める。
        enemies_.clear();
        SpawnTutorialEnemy(0, -5.0f);
        SpawnTutorialEnemy(1, 0.0f);
        SpawnTutorialEnemy(3, 5.0f);
        break;
    }
    DebugLog::Write("Tutorial: ステップ開始 %d/%d\n", tutorialStep_ + 1,
                    kTutorialStepCount);
}

void SceneManager::AdvanceTutorialStep()
{
    audioManager_.Play(SoundEffect::UiConfirm);
    audioManager_.Play(SoundEffect::CoinHit, 0.7f);
    if (tutorialStep_ >= kTutorialFinalStep) {
        // チュートリアルクリア。強さ設定によらずWIPEOUTを出す。
        DebugLog::Write("Tutorial: クリア、WIPEOUTへ\n");
        BeginWipeout(true);
        return;
    }
    StartTutorialStep(tutorialStep_ + 1);
}

void SceneManager::UpdateTutorial(const InputState& input, float rawDeltaTime)
{
    (void)input; // 進行は達成した出来事で数え、入力そのものでは進めない。
    if (rawDeltaTime <= 0.0f || player_ == nullptr ||
        currentScene_ != Scene::Battle) {
        // オプション表示中（rawDeltaTime=0）は進めない。
        return;
    }
    tutorialStepSeconds_ += rawDeltaTime;

    if (player_->IsDead()) {
        // チュートリアルではゲームオーバーにせず、そのステップからやり直す。
        player_->ResetForBattle();
        camera_->ResetForBattle();
        StartTutorialStep(tutorialStep_);
        return;
    }
    // HPが減りすぎたら、詰まらないよう回復する。
    if (player_->GetHitPoints() < player_->GetMaxHitPoints() * 0.35f) {
        player_->RestoreHitPoints();
    }

    // 最初の自由時間では、移動距離とカメラ回転量を測る。
    const VECTOR playerPosition = player_->GetPosition();
    float frameMoveDistance = 0.0f;
    if (tutorialHasPlayerPosition_) {
        const float moveX = playerPosition.x - tutorialPrevPlayerPosition_.x;
        const float moveZ = playerPosition.z - tutorialPrevPlayerPosition_.z;
        frameMoveDistance = std::sqrt(moveX * moveX + moveZ * moveZ);
        if (frameMoveDistance > 2.0f) {
            frameMoveDistance = 0.0f; // 遷移直後の跳びは数えない。
        }
    }
    tutorialPrevPlayerPosition_ = playerPosition;
    tutorialHasPlayerPosition_ = true;
    float frameCameraTurn = 0.0f;
    if (camera_ != nullptr) {
        const VECTOR forward = camera_->GetForwardXZ();
        const float yaw = std::atan2(forward.x, forward.z);
        if (tutorialHasCameraYaw_) {
            float difference = yaw - tutorialPrevCameraYaw_;
            while (difference > DX_PI_F) {
                difference -= DX_PI_F * 2.0f;
            }
            while (difference < -DX_PI_F) {
                difference += DX_PI_F * 2.0f;
            }
            frameCameraTurn = std::abs(difference);
        }
        tutorialPrevCameraYaw_ = yaw;
        tutorialHasCameraYaw_ = true;
    }

    // 跳弾命中とジャスト射撃は、発生した側の累計回数との差で判定する。
    // 判定は戦闘更新の後に走るため、その時点では撃たれたコインは
    // 消えており、入力と空中コインの有無から推測すると命中を取りこぼす。
    const int ricochetHitCount =
        std::max(0, player_->GetRicochetHitCount() -
                        tutorialPrevRicochetHitCount_);
    const int placedDetonationCount =
        std::max(0, player_->GetPlacedCoinDetonationCount() -
                        tutorialPrevPlacedDetonationCount_);
    const int bulletReflectCount =
        std::max(0, player_->GetBulletReflectCount() -
                        tutorialPrevBulletReflectCount_);
    const int weakMarkCount =
        std::max(0, player_->GetWeakMarkCount() -
                        tutorialPrevWeakMarkCount_);
    const int coinReloadSuccessCount =
        std::max(0, player_->GetCoinReloadSuccessCount() -
                        tutorialPrevCoinReloadSuccessCount_);

    // コインが尽きて練習できなくならないよう、コインを使う場面では補充する。
    if (tutorialStep_ >= 2 && tutorialStep_ != 3 &&
        player_->GetAvailableCoinCount() <= 0 && !player_->HasCoinInAir()) {
        player_->TopUpCoinsTo(3);
    }

    switch (tutorialStep_) {
    case 0: // 自由に動く。少し歩くかカメラを回したら次へ。
        // 急に始めないよう、最初の数秒は案内も出さず自由にさせる。
        // 動かないまま詰まらないよう、時間でも次へ進める。
        tutorialProgress_ += frameMoveDistance;
        tutorialCount_ += frameCameraTurn > 0.01f ? 1 : 0;
        if ((tutorialStepSeconds_ >= 3.0f &&
             (tutorialProgress_ >= 4.0f || tutorialCount_ >= 45)) ||
            tutorialStepSeconds_ >= 12.0f) {
            AdvanceTutorialStep();
        }
        break;
    case 1: // 銃で倒す。メイン攻撃で1体倒し切ったら次へ。
        if (enemies_.empty()) {
            AdvanceTutorialStep();
        }
        break;
    case 2: // コインを投げて撃ち抜く。跳弾が当たれば次へ。
        tutorialCount_ = ricochetHitCount;
        if (ricochetHitCount >= 1) {
            AdvanceTutorialStep();
        } else if (enemies_.empty()) {
            // 銃で倒してしまったら、的を出し直す。
            tutorialProgress_ += rawDeltaTime;
            if (tutorialProgress_ >= 1.0f) {
                tutorialProgress_ = 0.0f;
                SpawnTutorialEnemy(0);
            }
        }
        break;
    case 3: // コインリロード。バーが光る所で止めて成功したら次へ。
        // 自動回復で満タンに戻ると始められないため、その都度減らし直す。
        if (coinReloadSuccessCount >= 1 ||
            tutorialStepSeconds_ >= 20.0f) {
            AdvanceTutorialStep();
        } else if (!player_->IsCoinReloadActive() &&
                   player_->GetAvailableCoinCount() >=
                       player_->GetMaxCoinCount()) {
            player_->ConsumeCoins(
                std::max(0, player_->GetMaxCoinCount() - 2));
        }
        break;
    case 4: // 弱点マーク。構えて投げて付け、銃で倒し切ったら次へ。
        // マークが付いた瞬間（累計回数の差）で第一段階を達成とし、
        // その的を倒すまで進めない。詰まらないよう救済でも進める。
        if (weakMarkCount >= 1) {
            tutorialFlagA_ = true;
        }
        if ((tutorialFlagA_ && enemies_.empty()) ||
            tutorialStepSeconds_ >= 20.0f) {
            AdvanceTutorialStep();
        } else if (enemies_.empty()) {
            // マーク前に銃で倒してしまったら、的を出し直す。
            tutorialProgress_ += rawDeltaTime;
            if (tutorialProgress_ >= 1.0f) {
                tutorialProgress_ = 0.0f;
                SpawnTutorialEnemy(0);
            }
        }
        break;
    case 5: // 置きコイン。長押しで置いて、撃って起爆できれば次へ。
        // 敵を倒し切っても即終了せず、起爆を実際に試してもらう。
        // 詰まらないよう、長くかかったら次へ進める。
        if (placedDetonationCount >= 1 ||
            tutorialStepSeconds_ >= 18.0f) {
            AdvanceTutorialStep();
        } else if (enemies_.empty()) {
            tutorialProgress_ += rawDeltaTime;
            if (tutorialProgress_ >= 1.0f) {
                tutorialProgress_ = 0.0f;
                SpawnTutorialEnemy(0, 0.0f, 5.5f);
            }
        }
        break;
    case 6: { // 弾反射。止まった射撃型が一定間隔で弾を出す。
        if (bulletReflectCount >= 1 ||
            tutorialStepSeconds_ >= 20.0f) {
            AdvanceTutorialStep();
            break;
        }
        if (enemies_.empty()) {
            tutorialProgress_ += rawDeltaTime;
            if (tutorialProgress_ >= 1.0f) {
                tutorialProgress_ = 0.0f;
                SpawnTutorialEnemy(1, 0.0f, 12.0f);
            }
            break;
        }
        // 的自体は動かさず、練習用の弾だけをゆっくり出す。
        // コインを投げて当てる余裕がある速さと間隔にする。
        tutorialProgress_ += rawDeltaTime;
        if (tutorialProgress_ >= 2.2f) {
            tutorialProgress_ = 0.0f;
            const VECTOR origin = enemies_.front()->GetShotOriginPosition();
            const VECTOR target = VAdd(
                playerPosition,
                VGet(0.0f, player_->GetModelTopOffset() * 0.65f, 0.0f));
            VECTOR direction = VSub(target, origin);
            const float length = VSize(direction);
            if (length > 0.001f) {
                direction = VScale(direction, 1.0f / length);
                enemyProjectiles_.push_back(
                    {origin, VScale(direction, 9.0f), 4.0f, false, 5.0f});
                audioManager_.Play(SoundEffect::EnemyShoot, 0.7f);
            }
        }
        break;
    }
    default: // 止まった的を全部倒せばクリア。
        if (enemies_.empty()) {
            AdvanceTutorialStep();
        }
        break;
    }
}

void SceneManager::DrawTutorialGuide() const
{
    struct TutorialGuide {
        const char* line;
        KeyHint hints[3];
        int hintCount;
    };
    // 表示は「やること1行＋キー表示」だけにする。サブ文章と画面上部の
    // パネルは廃止し、敵の頭上の矢印で視覚的に誘導する。
    // 操作はPS5コントローラー準拠の日本語を主表記にする。
    static const TutorialGuide kGuides[kTutorialStepCount] = {
        {"自由に動いてみよう",
         {{"左スティック", "WASD", "WASD", "移動"},
          {"右スティック", "マウス", "マウス", "カメラ"},
          {"○／L3長押し", "Shift長押し", "Shift長押し", "ダッシュ"}}, 3},
        {"銃で倒そう",
         {{"L2", "右クリック", "右クリック", "構える"},
          {"R2", "クリック", "クリック", "撃つ"}}, 2},
        {"連打枚数を投げ、構えてスロー。頂点で破片増",
         {{"L1", "F", "F", "連打で投げる"},
          {"L2", "右クリック", "右クリック", "構えてスロー"},
          {"R2", "クリック", "クリック", "コインを撃つ"}}, 3},
        {"コインリロードで満タンに戻そう",
         {{"R1", "G", "G", "バー開始／光る所で止める"}}, 1},
        {"弱点マークを付けよう",
         {{"L2", "右クリック", "右クリック", "構える"},
          {"L1", "F", "F", "構えて投げる"}}, 2},
        {"置きコインを置こう",
         {{"L1", "F", "F", "長押しで置く"},
          {"R2", "クリック", "クリック", "撃って起爆"}}, 2},
        {"敵の弾へコインを投げよう",
         {{"L1", "F", "F", "コイン投げ"},
          {"L2", "右クリック", "右クリック", "構える"}}, 2},
        {"全部倒そう。コインは時間で戻る",
         {{"R2", "クリック", "クリック", "撃つ"},
          {"L1", "F", "F", "コインは切り札"},
          {"△／R3", "Q", "Q", "ロックオン"}}, 3},
    };
    if (isOptionsOpen_ || currentScene_ != Scene::Battle) {
        // オプション表示中とWIPEOUT中は案内を出さない。
        return;
    }
    if (tutorialStep_ == 0 && tutorialStepSeconds_ < 2.5f) {
        // 始まってすぐ案内を出さず、まず自由に動ける時間にする。
        return;
    }
    const TutorialGuide& guide =
        kGuides[std::clamp(tutorialStep_, 0, kTutorialFinalStep)];
    const UiDraw::Layout layout = UiDraw::GetLayout();
    const float guideScale =
        std::clamp(tuningConfig_.GetValues().ui.tutorialGuideScale, 0.5f,
                   2.0f);
    const float scale = layout.scale * guideScale;
    const int centerX = layout.screenWidth / 2;
    // エディタ設定の秒数は、切替直後の強調表示の長さとして使う。
    // 過ぎたら少し小さく・薄くなり、視界を塞がない。
    const float expandSeconds = std::clamp(
        tuningConfig_.GetValues().ui.tutorialGuideSeconds, 0.5f, 10.0f);
    constexpr float kShrinkSeconds = 0.45f;
    const float shrinkRate = std::clamp(
        (tutorialStepSeconds_ - expandSeconds) / kShrinkSeconds, 0.0f,
        1.0f);
    const float shrinkEase =
        shrinkRate * shrinkRate * (3.0f - 2.0f * shrinkRate);
    const int alpha =
        static_cast<int>(255.0f - 70.0f * shrinkEase);

    // 敵の頭上に跳ねる矢印を出し、文章なしで狙う相手を示す。
    // 実戦では盾持ちを優先し、跳弾で崩す相手だと分かるようにする。
    const Enemy* guideTarget = nullptr;
    for (const std::unique_ptr<Enemy>& enemy : enemies_) {
        if (enemy->IsDead()) {
            continue;
        }
        if (guideTarget == nullptr ||
            enemy->GetType() == EnemyType::Shield) {
            guideTarget = enemy.get();
        }
        if (guideTarget->GetType() == EnemyType::Shield) {
            break;
        }
    }
    if (guideTarget != nullptr) {
        const VECTOR head = guideTarget->GetOverheadPosition();
        const VECTOR screen = ConvWorldPosToScreenPos(
            VGet(head.x, head.y + 0.7f, head.z));
        if (screen.z > 0.0f && screen.z < 1.0f &&
            screen.x > 0.0f && screen.x < layout.screenWidth &&
            screen.y > 0.0f && screen.y < layout.screenHeight) {
            const int bounce = static_cast<int>(
                std::sin(tutorialStepSeconds_ * 6.0f) *
                layout.Scale(6.0f));
            const int arrowX = static_cast<int>(screen.x);
            const int arrowY = static_cast<int>(screen.y) + bounce;
            const int arrowHalf = layout.Scale(14.0f);
            const int arrowHeight = layout.Scale(20.0f);
            SetDrawBlendMode(DX_BLENDMODE_ALPHA, alpha);
            DrawTriangleAA(static_cast<float>(arrowX - arrowHalf),
                           static_cast<float>(arrowY - arrowHeight),
                           static_cast<float>(arrowX + arrowHalf),
                           static_cast<float>(arrowY - arrowHeight),
                           static_cast<float>(arrowX),
                           static_cast<float>(arrowY),
                           UiDraw::ColorGold(), TRUE);
            SetDrawBlendMode(DX_BLENDMODE_NOBLEND, 0);
        }
    }

    // 実戦ではコインの使い方を1行だけ順に知らせる。足止めはしない。
    const char* line = guide.line;
    if (tutorialStep_ == 4 && tutorialFlagA_) {
        line = "マークした敵を銃で倒そう";
    }
    if (tutorialStep_ == 3 && player_ != nullptr &&
        player_->IsCoinReloadActive()) {
        line = "光る所で止めよう";
    }
    if (tutorialStep_ == 5 && player_ != nullptr &&
        player_->HasPlacedCoin()) {
        line = "置きコインを撃とう";
    } else if (tutorialStep_ == 5 && tutorialStepSeconds_ >= 9.0f) {
        // 救済までの途中で、もう一段階だけ具体的にする。
        line = "敵の近くへ置いて、輪の中で撃とう";
    }
    if (tutorialStep_ == 6 && tutorialStepSeconds_ >= 10.0f) {
        line = "コインを弾の進路へ投げよう";
    }
    if (tutorialStep_ == kTutorialFinalStep &&
        guideTarget != nullptr &&
        guideTarget->GetType() == EnemyType::Shield) {
        line = "盾は正面が固い。回り込むかコインで崩そう";
    }

    // 画面下部の細い帯に、1行とキー表示だけを出す。段階表示は出さない。
    const int panelWidth = std::min(
        static_cast<int>(layout.Scale(560.0f) * guideScale *
                         (1.0f - 0.12f * shrinkEase)),
        layout.screenWidth - layout.Scale(48.0f));
    const int panelHeight =
        static_cast<int>(layout.Scale(80.0f) * guideScale);
    const int panelX = centerX - panelWidth / 2;
    const int panelY =
        layout.screenHeight - layout.Scale(150.0f) - panelHeight;
    UiDraw::DrawSlantedPanel(panelX, panelY, panelWidth, panelHeight,
                             layout.Scale(12.0f), UiDraw::ColorPanel(),
                             175 * alpha / 255, UiDraw::ColorGold(),
                             210 * alpha / 255);
    UiDraw::DrawText(centerX,
                     panelY + static_cast<int>(layout.Scale(10.0f) *
                                               guideScale),
                     line, UiDraw::ColorText(), UiDraw::FontRole::Heading,
                     scale, alpha, UiDraw::TextAlign::Center);
    if (tutorialStep_ == 3) {
        // コインリロードのキーはキーコンフィグに合わせる。
        const OptionsTuning& options =
            tuningConfig_.GetValues().options;
        const KeyHint reloadHints[] = {
            {PadChoiceLabel(options.padCoinReload),
             options.keyCoinReload.c_str(),
             options.keyCoinReload.c_str(),
             "バー開始／光る所で止める"}};
        DrawKeyHints(centerX,
                     panelY + panelHeight - layout.Scale(36.0f),
                     lastInputDevice_, reloadHints, 1, layout,
                     &tuningConfig_);
    } else {
        DrawKeyHints(centerX,
                     panelY + panelHeight - layout.Scale(36.0f),
                     lastInputDevice_, guide.hints, guide.hintCount,
                     layout, &tuningConfig_);
    }
}


void SceneManager::UpdateOptions(const InputState& input)
{
    const UiDraw::Layout layout = UiDraw::GetLayout();
    const int panelWidth = layout.Scale(760.0f);
    const int panelX = layout.screenWidth / 2 - panelWidth / 2;
    const int panelY = layout.Scale(56.0f);
    const int tabTop = panelY + layout.Scale(74.0f);
    const int tabHeight = layout.Scale(44.0f);
    const int tabWidth = (panelWidth - layout.Scale(48.0f)) / kOptionsTabCount;
    const int rowTop = panelY + layout.Scale(140.0f);
    const int rowHeight = layout.Scale(44.0f);

    if (isOptionsReturnConfirm_) {
        // 「はい」「いいえ」は左右で明示的に選び、マウスは
        // ボタンの上でのみホバー選択とクリックを受け付ける。
        // ボタン外のクリックでは閉じない。
        const int dialogWidth = layout.Scale(560.0f);
        const int dialogHeight = layout.Scale(264.0f);
        const int dialogX = layout.screenWidth / 2 - dialogWidth / 2;
        const int dialogY = layout.screenHeight / 2 - dialogHeight / 2;
        const int buttonWidth = layout.Scale(190.0f);
        const int buttonHeight = layout.Scale(56.0f);
        const int buttonY = dialogY + layout.Scale(146.0f);
        const int yesX = layout.screenWidth / 2 - layout.Scale(110.0f) -
                         buttonWidth / 2;
        const int noX = layout.screenWidth / 2 + layout.Scale(110.0f) -
                        buttonWidth / 2;
        const auto isInside = [&input](int x, int y, int width, int height) {
            return input.mouseX >= x && input.mouseX < x + width &&
                   input.mouseY >= y && input.mouseY < y + height;
        };
        if (input.isMenuLeftPressed) {
            isOptionsReturnYes_ = true;
            audioManager_.Play(SoundEffect::MenuMove, 0.5f);
        }
        if (input.isMenuRightPressed) {
            isOptionsReturnYes_ = false;
            audioManager_.Play(SoundEffect::MenuMove, 0.5f);
        }
        if (input.isMouseInputEnabled) {
            if (isInside(yesX, buttonY, buttonWidth, buttonHeight)) {
                isOptionsReturnYes_ = true;
                if (input.isMouseLeftPressed) {
                    ReturnToTitleFromOptions();
                    return;
                }
            } else if (isInside(noX, buttonY, buttonWidth, buttonHeight)) {
                isOptionsReturnYes_ = false;
                if (input.isMouseLeftPressed) {
                    isOptionsReturnConfirm_ = false;
                    audioManager_.Play(SoundEffect::MenuCancel, 0.6f);
                    return;
                }
            }
        }
        if (input.isCancelPressed) {
            isOptionsReturnConfirm_ = false;
            audioManager_.Play(SoundEffect::MenuCancel, 0.6f);
        } else if (input.isConfirmPressed) {
            if (isOptionsReturnYes_) {
                ReturnToTitleFromOptions();
            } else {
                isOptionsReturnConfirm_ = false;
                audioManager_.Play(SoundEffect::MenuCancel, 0.6f);
            }
        }
        return;
    }

    optionsTab_ = std::clamp(optionsTab_, 0, kOptionsTabCount - 1);
    const auto switchTab = [this](int tab) {
        optionsTab_ = (tab % kOptionsTabCount + kOptionsTabCount) %
                      kOptionsTabCount;
        const OptionsTab& next = OptionsTabAt(optionsTab_);
        optionsIndex_ = next.rowCount > 0 ? next.rows[0] : 0;
        optionsScroll_ = 0;
        audioManager_.Play(SoundEffect::MenuMove, 0.5f);
    };
    if (input.isTabLeftPressed) {
        switchTab(optionsTab_ - 1);
    }
    if (input.isTabRightPressed) {
        switchTab(optionsTab_ + 1);
    }
    // マウスでタブを選ぶ。
    if (input.isMouseInputEnabled && input.isMouseLeftPressed &&
        input.mouseY >= tabTop && input.mouseY < tabTop + tabHeight &&
        input.mouseX >= panelX + layout.Scale(24.0f) &&
        input.mouseX < panelX + layout.Scale(24.0f) +
                           tabWidth * kOptionsTabCount) {
        const int clickedTab =
            (input.mouseX - panelX - layout.Scale(24.0f)) /
            std::max(1, tabWidth);
        if (clickedTab >= 0 && clickedTab < kOptionsTabCount &&
            clickedTab != optionsTab_) {
            switchTab(clickedTab);
            return;
        }
    }

    const OptionsTab& tab = OptionsTabAt(optionsTab_);
    if (tab.rowCount <= 0) {
        return;
    }
    int position = OptionsRowPosition(tab, optionsIndex_);
    // 上下移動はタブ内だけを回り、選択行が見えるようスクロールを追従させる。
    if (input.isMenuUpPressed) {
        position = (position + tab.rowCount - 1) % tab.rowCount;
        optionsIndex_ = tab.rows[position];
        audioManager_.Play(SoundEffect::MenuMove, 0.5f);
    }
    if (input.isMenuDownPressed) {
        position = (position + 1) % tab.rowCount;
        optionsIndex_ = tab.rows[position];
        audioManager_.Play(SoundEffect::MenuMove, 0.5f);
    }
    if (input.isMenuUpPressed || input.isMenuDownPressed) {
        if (position < optionsScroll_) {
            optionsScroll_ = position;
        }
        if (position >= optionsScroll_ + kOptionsVisibleRows) {
            optionsScroll_ = position - kOptionsVisibleRows + 1;
        }
    }
    // スクロールはマウスホイールだけ。カーソルの位置では動かさない。
    if (input.isMouseInputEnabled && input.mouseWheelDelta != 0) {
        optionsScroll_ = ClampOptionsScroll(
            tab, optionsScroll_ - input.mouseWheelDelta);
    }
    optionsScroll_ = ClampOptionsScroll(tab, optionsScroll_);

    // マウスで表示中の行を選ぶ。ホバーではスクロールしない。
    // 左クリックは増やす／決定、右クリックは減らす。
    const int visibleCount =
        std::min(kOptionsVisibleRows, tab.rowCount - optionsScroll_);
    if (input.isMouseInputEnabled &&
        input.mouseX >= panelX + layout.Scale(24.0f) &&
        input.mouseX < panelX + panelWidth - layout.Scale(24.0f) &&
        input.mouseY >= rowTop &&
        input.mouseY < rowTop + rowHeight * std::max(0, visibleCount)) {
        const int hoverPosition =
            optionsScroll_ +
            (input.mouseY - rowTop) / std::max(1, rowHeight);
        if (hoverPosition >= 0 && hoverPosition < tab.rowCount) {
            optionsIndex_ = tab.rows[hoverPosition];
            if (input.isMouseLeftPressed) {
                if (optionsIndex_ == 0) {
                    isOptionsOpen_ = false;
                    return;
                }
                if (optionsIndex_ == kOptionsRowCount - 1) {
                    isOptionsReturnConfirm_ = true;
                    isOptionsReturnYes_ = false;
                    return;
                }
                AdjustOption(optionsIndex_, 1);
            } else if (input.isMouseRightPressed) {
                AdjustOption(optionsIndex_, -1);
            }
        }
    }
    if (input.isMenuLeftPressed) {
        AdjustOption(optionsIndex_, -1);
    }
    if (input.isMenuRightPressed) {
        AdjustOption(optionsIndex_, 1);
    }
    if (input.isCancelPressed) {
        isOptionsOpen_ = false;
        audioManager_.Play(SoundEffect::MenuCancel, 0.6f);
        return;
    }
    if (input.isConfirmPressed) {
        if (optionsIndex_ == 0) {
            isOptionsOpen_ = false;
            audioManager_.Play(SoundEffect::UiConfirm, 0.6f);
        } else if (optionsIndex_ == kOptionsRowCount - 1) {
            isOptionsReturnConfirm_ = true;
            isOptionsReturnYes_ = false;
            audioManager_.Play(SoundEffect::MenuConfirm, 0.6f);
        } else {
            AdjustOption(optionsIndex_, 1);
        }
    }
}

void SceneManager::DrawOptions() const
{
    const UiDraw::Layout layout = UiDraw::GetLayout();
    const float scale = 1.0f;
    SetDrawBlendMode(DX_BLENDMODE_ALPHA, 180);
    DrawBox(0, 0, layout.screenWidth, layout.screenHeight,
            GetColor(4, 6, 10), TRUE);
    SetDrawBlendMode(DX_BLENDMODE_NOBLEND, 0);
    const int panelWidth = layout.Scale(760.0f);
    const int panelHeight = layout.Scale(608.0f);
    const int panelX = layout.screenWidth / 2 - panelWidth / 2;
    const int panelY = layout.Scale(56.0f);
    // 奥行き用のずらした影パネルと、上端の警告色ライン。
    UiDraw::DrawSlantedPanel(panelX - layout.Scale(14.0f),
                             panelY + layout.Scale(14.0f), panelWidth,
                             panelHeight, layout.Scale(18.0f),
                             UiDraw::ColorPanelLight(), 60,
                             UiDraw::ColorCyanDim(), 80);
    UiDraw::DrawSlantedPanel(panelX, panelY, panelWidth, panelHeight,
                             layout.Scale(18.0f), UiDraw::ColorPanel(), 238,
                             UiDraw::ColorGold(), 255);
    UiDraw::DrawSlantedQuad(panelX + layout.Scale(60.0f), panelY,
                            panelWidth - layout.Scale(120.0f),
                            layout.Scale(4.0f), layout.Scale(4.0f),
                            GetColor(235, 45, 45), 235);
    UiDraw::DrawText(panelX + layout.Scale(40.0f),
                     panelY + layout.Scale(18.0f), "オプション",
                     UiDraw::ColorGold(), UiDraw::FontRole::Heading, scale,
                     255);
    UiDraw::DrawText(panelX + panelWidth - layout.Scale(40.0f),
                     panelY + layout.Scale(28.0f), "一時停止中",
                     UiDraw::ColorCyan(), UiDraw::FontRole::Caption, scale,
                     230, UiDraw::TextAlign::Right);

    // タブ。現在タブは金の下線と明るい地で一目で分かるようにする。
    const int tabTop = panelY + layout.Scale(74.0f);
    const int tabHeight = layout.Scale(44.0f);
    const int tabWidth = (panelWidth - layout.Scale(48.0f)) / kOptionsTabCount;
    const int currentTab = std::clamp(optionsTab_, 0, kOptionsTabCount - 1);
    for (int i = 0; i < kOptionsTabCount; ++i) {
        const int tabX = panelX + layout.Scale(24.0f) + i * tabWidth;
        const bool isCurrent = i == currentTab;
        UiDraw::DrawSlantedPanel(
            tabX + layout.Scale(3.0f), tabTop, tabWidth - layout.Scale(6.0f),
            tabHeight, layout.Scale(8.0f),
            isCurrent ? GetColor(46, 14, 16) : UiDraw::ColorPanelLight(),
            isCurrent ? 235 : 130,
            isCurrent ? UiDraw::ColorGold() : UiDraw::ColorCyanDim(),
            isCurrent ? 255 : 150);
        if (isCurrent) {
            UiDraw::DrawSlantedQuad(
                tabX + layout.Scale(14.0f),
                tabTop + tabHeight - layout.Scale(5.0f),
                tabWidth - layout.Scale(28.0f), layout.Scale(3.0f),
                layout.Scale(3.0f), GetColor(235, 45, 45), 255);
        }
        UiDraw::DrawText(tabX + tabWidth / 2, tabTop + layout.Scale(9.0f),
                         kOptionsTabs[i].label,
                         isCurrent ? UiDraw::ColorGold() : UiDraw::ColorMuted(),
                         UiDraw::FontRole::Body, scale, 255,
                         UiDraw::TextAlign::Center);
    }

    const TuningValues& values = tuningConfig_.GetValues();
    const auto percent = [](float value) {
        return std::to_string(static_cast<int>(value * 100.0f + 0.5f)) + "%";
    };
    std::string valueTexts[kOptionsRowCount];
    float sliderRates[kOptionsRowCount];
    for (float& rate : sliderRates) {
        rate = -1.0f;
    }
    valueTexts[1] = percent(values.options.masterVolume);
    sliderRates[1] = values.options.masterVolume;
    valueTexts[2] = percent(values.options.bgmVolume);
    sliderRates[2] = values.options.bgmVolume;
    valueTexts[3] = percent(values.options.seVolume);
    sliderRates[3] = values.options.seVolume;
    valueTexts[4] = percent(values.camera.mouseSensitivity / 0.0028f);
    sliderRates[4] =
        std::clamp(values.camera.mouseSensitivity / 0.01f, 0.0f, 1.0f);
    valueTexts[5] = percent(values.shader.motionBlurStrength);
    sliderRates[5] = values.shader.motionBlurStrength;
    valueTexts[6] = percent(values.lights.brightness);
    sliderRates[6] =
        std::clamp((values.lights.brightness - 0.3f) / 1.7f, 0.0f, 1.0f);
    valueTexts[7] = percent(values.shader.bloomStrength);
    sliderRates[7] = std::clamp(values.shader.bloomStrength / 2.0f, 0.0f, 1.0f);
    valueTexts[8] = percent(values.shader.depthOfFieldStrength);
    sliderRates[8] = values.shader.depthOfFieldStrength;
    valueTexts[9] = percent(values.shader.vfxAmount);
    sliderRates[9] = std::clamp(values.shader.vfxAmount / 2.0f, 0.0f, 1.0f);
    valueTexts[10] = values.gameplay.vibrationEnabled ? "オン" : "オフ";
    valueTexts[11] = percent(values.gameplay.triggerStiffness);
    sliderRates[11] =
        std::clamp(values.gameplay.triggerStiffness / 3.0f, 0.0f, 1.0f);
    valueTexts[12] = values.options.keyJump;
    valueTexts[13] = values.options.keyDash;
    valueTexts[14] = values.options.keyCoinThrow;
    valueTexts[15] = values.options.keyReload;
    valueTexts[16] = values.options.keyCoinReload;
    valueTexts[17] = values.options.keyLockOn;
    valueTexts[18] = PadChoiceLabel(values.options.padJump);
    valueTexts[19] = PadChoiceLabel(values.options.padDash);
    valueTexts[20] = PadChoiceLabel(values.options.padCoinThrow);
    valueTexts[21] = PadChoiceLabel(values.options.padReload);
    valueTexts[22] = PadChoiceLabel(values.options.padCoinReload);
    valueTexts[23] = PadChoiceLabel(values.options.padLockOn);

    const OptionsTab& tab = OptionsTabAt(currentTab);
    const int scroll = ClampOptionsScroll(tab, optionsScroll_);
    const int rowTop = panelY + layout.Scale(140.0f);
    const int rowHeight = layout.Scale(44.0f);
    for (int visible = 0; visible < kOptionsVisibleRows; ++visible) {
        const int position = scroll + visible;
        if (position < 0 || position >= tab.rowCount) {
            continue;
        }
        const int row = tab.rows[position];
        if (row < 0 || row >= kOptionsRowCount) {
            continue;
        }
        const int y = rowTop + visible * rowHeight;
        const bool isSelected = row == optionsIndex_;
        if (isSelected) {
            UiDraw::DrawSlantedPanel(
                panelX + layout.Scale(28.0f), y - layout.Scale(3.0f),
                panelWidth - layout.Scale(56.0f), rowHeight - layout.Scale(4.0f),
                layout.Scale(8.0f), GetColor(46, 14, 16), 220,
                UiDraw::ColorGold(), 255);
            UiDraw::DrawDiamond(panelX + layout.Scale(52.0f),
                                y + rowHeight / 2 - layout.Scale(4.0f),
                                layout.Scale(8.0f), UiDraw::ColorGold(), true,
                                2.0f, 255);
        }
        UiDraw::DrawText(panelX + layout.Scale(76.0f), y + layout.Scale(4.0f),
                         kOptionsLabels[row],
                         isSelected ? UiDraw::ColorGold()
                                    : UiDraw::ColorText(),
                         UiDraw::FontRole::Body, scale, 255);
        // 数値項目はスライダーバーで量が見えるようにする。
        if (sliderRates[row] >= 0.0f) {
            const int barX = panelX + layout.Scale(360.0f);
            const int barWidth = layout.Scale(220.0f);
            const int barY = y + layout.Scale(14.0f);
            const int barHeight = layout.Scale(10.0f);
            DrawBox(barX, barY, barX + barWidth, barY + barHeight,
                    UiDraw::ColorPanelLight(), TRUE);
            const int filled = static_cast<int>(
                barWidth * std::clamp(sliderRates[row], 0.0f, 1.0f));
            if (filled > 0) {
                DrawBox(barX, barY, barX + filled, barY + barHeight,
                        isSelected ? UiDraw::ColorGold()
                                   : UiDraw::ColorCyan(),
                        TRUE);
            }
            DrawBox(barX + filled - layout.Scale(3.0f),
                    barY - layout.Scale(4.0f),
                    barX + filled + layout.Scale(3.0f),
                    barY + barHeight + layout.Scale(4.0f),
                    UiDraw::ColorText(), TRUE);
        }
        if (row == 10) {
            // 振動オン／オフは状態色のピルで示す。
            const bool isOn = values.gameplay.vibrationEnabled;
            UiDraw::DrawSlantedPanel(
                panelX + panelWidth - layout.Scale(190.0f),
                y + layout.Scale(2.0f), layout.Scale(120.0f),
                layout.Scale(32.0f), layout.Scale(8.0f),
                isOn ? GetColor(8, 52, 54) : GetColor(40, 40, 46), 235,
                isOn ? UiDraw::ColorCyan() : UiDraw::ColorMuted(), 255);
        }
        if (!valueTexts[row].empty()) {
            const bool isToggle = row == 10;
            UiDraw::DrawText(
                isToggle ? panelX + panelWidth - layout.Scale(130.0f)
                         : panelX + panelWidth - layout.Scale(76.0f),
                y + layout.Scale(4.0f), valueTexts[row].c_str(),
                isSelected ? UiDraw::ColorGold() : UiDraw::ColorText(),
                UiDraw::FontRole::Body, scale, 255,
                isToggle ? UiDraw::TextAlign::Center
                         : UiDraw::TextAlign::Right);
            if (!isToggle) {
                UiDraw::DrawText(panelX + panelWidth - layout.Scale(52.0f),
                                 y + layout.Scale(4.0f), "›",
                                 UiDraw::ColorMuted(), UiDraw::FontRole::Body,
                                 scale, 220, UiDraw::TextAlign::Center);
            }
        }
    }
    // スクロールバー（項目が多いタブだけ）。
    if (tab.rowCount > kOptionsVisibleRows) {
        const int trackX = panelX + panelWidth - layout.Scale(18.0f);
        const int trackHeight = rowHeight * kOptionsVisibleRows;
        DrawBox(trackX, rowTop, trackX + layout.Scale(5.0f),
                rowTop + trackHeight, UiDraw::ColorPanelLight(), TRUE);
        const int thumbHeight = std::max(
            layout.Scale(36.0f),
            trackHeight * kOptionsVisibleRows / tab.rowCount);
        const int maxScroll = tab.rowCount - kOptionsVisibleRows;
        const int thumbY = rowTop + (maxScroll > 0
                                         ? (trackHeight - thumbHeight) *
                                               scroll / maxScroll
                                         : 0);
        DrawBox(trackX, thumbY, trackX + layout.Scale(5.0f),
                thumbY + thumbHeight, UiDraw::ColorGold(), TRUE);
    }
    {
        const KeyHint hints[] = {
            {"L1／R1", "Q／E", "タブをクリック", "タブ"},
            {"十字キー", "↑↓", "ホイール", "選択／スクロール"},
            {"←→", "←→", "クリック", "変更"},
            {"×", "Enter", "クリック", "決定"},
            {"○／Options", "ESC", "ESC", "閉じる"},
        };
        DrawKeyHints(layout.screenWidth / 2,
                     panelY + panelHeight - layout.Scale(48.0f),
                     lastInputDevice_, hints, 5, layout, &tuningConfig_);
    }

    if (isOptionsReturnConfirm_) {
        SetDrawBlendMode(DX_BLENDMODE_ALPHA, 150);
        DrawBox(0, 0, layout.screenWidth, layout.screenHeight,
                GetColor(0, 0, 0), TRUE);
        SetDrawBlendMode(DX_BLENDMODE_NOBLEND, 0);
        const int dialogWidth = layout.Scale(560.0f);
        const int dialogHeight = layout.Scale(264.0f);
        const int dialogX = layout.screenWidth / 2 - dialogWidth / 2;
        const int dialogY = layout.screenHeight / 2 - dialogHeight / 2;
        UiDraw::DrawSlantedPanel(dialogX, dialogY, dialogWidth, dialogHeight,
                                 layout.Scale(14.0f), UiDraw::ColorPanel(),
                                 248, UiDraw::ColorRed(), 255);
        UiDraw::DrawSlantedQuad(dialogX + layout.Scale(50.0f), dialogY,
                                dialogWidth - layout.Scale(100.0f),
                                layout.Scale(4.0f), layout.Scale(4.0f),
                                GetColor(235, 45, 45), 255);
        UiDraw::DrawText(layout.screenWidth / 2,
                         dialogY + layout.Scale(30.0f),
                         "タイトルへ戻りますか？", UiDraw::ColorText(),
                         UiDraw::FontRole::Heading, scale, 255,
                         UiDraw::TextAlign::Center);
        UiDraw::DrawText(layout.screenWidth / 2,
                         dialogY + layout.Scale(82.0f),
                         "タイトルへ戻ると現在の結果は保存されません",
                         UiDraw::ColorRed(), UiDraw::FontRole::Body, scale,
                         255, UiDraw::TextAlign::Center);
        const int buttonWidth = layout.Scale(190.0f);
        const int buttonHeight = layout.Scale(56.0f);
        const int buttonY = dialogY + layout.Scale(146.0f);
        const int yesX = layout.screenWidth / 2 - layout.Scale(110.0f) -
                         buttonWidth / 2;
        const int noX = layout.screenWidth / 2 + layout.Scale(110.0f) -
                        buttonWidth / 2;
        const auto drawButton = [&](int x, const char* label, bool isSelected,
                                    unsigned int accent) {
            UiDraw::DrawSlantedPanel(
                x, buttonY, buttonWidth, buttonHeight, layout.Scale(10.0f),
                isSelected ? GetColor(46, 14, 16) : UiDraw::ColorPanelLight(),
                isSelected ? 245 : 150,
                isSelected ? accent : UiDraw::ColorCyanDim(),
                isSelected ? 255 : 160);
            UiDraw::DrawText(x + buttonWidth / 2,
                             buttonY + layout.Scale(12.0f), label,
                             isSelected ? accent : UiDraw::ColorMuted(),
                             UiDraw::FontRole::Body, scale, 255,
                             UiDraw::TextAlign::Center);
        };
        drawButton(yesX, "はい", isOptionsReturnYes_, UiDraw::ColorRed());
        drawButton(noX, "いいえ", !isOptionsReturnYes_, UiDraw::ColorGold());
        {
            const KeyHint hints[] = {
                {"←→", "←→", "ホバー", "選択"},
                {"×", "Enter", "クリック", "決定"},
                {"○", "ESC", "ESC", "戻る"},
            };
            DrawKeyHints(layout.screenWidth / 2,
                         dialogY + layout.Scale(216.0f), lastInputDevice_,
                         hints, 3, layout, &tuningConfig_);
        }
    }
}


void SceneManager::UpdateResult(const InputState& input, float rawDeltaTime)
{
    resultRevealTimer_ =
        std::min(resultRevealTimer_ + rawDeltaTime, kResultRevealSeconds);
    // 項目が出る段に合わせて短い音を重ね、最後にランクで締める。
    const float kResultSoundTimes[] = {0.15f, 0.49f, 0.77f, 1.05f, 1.15f};
    while (resultSoundStep_ < 5 &&
           resultRevealTimer_ >= kResultSoundTimes[resultSoundStep_]) {
        audioManager_.Play(resultSoundStep_ == 4
                               ? SoundEffect::StyleRankUp
                               : SoundEffect::MenuMove,
                           resultSoundStep_ == 4 ? 0.8f : 0.45f);
        ++resultSoundStep_;
    }
    DrawResult();
    if (input.isConfirmPressed ||
        (input.isMouseInputEnabled && input.isMouseLeftPressed)) {
        // 項目が出そろう前の決定は、まず全項目を表示する。
        if (resultRevealTimer_ < kResultRevealSeconds) {
            resultRevealTimer_ = kResultRevealSeconds;
            return;
        }
        audioManager_.Play(SoundEffect::UiConfirm);
        // ここで次のウェーブを湧かせるとタイトルに敵が残るため、
        // 戦闘オブジェクトを消してから戻る。
        ReturnToTitle();
    }
}

void SceneManager::EnterResult(bool isClear, bool isTimeUp,
                               bool playClearSound)
{
    if (currentScene_ == Scene::Result) {
        return;
    }
    isResultClear_ = isClear;
    isTimeUp_ = isTimeUp;
    resultRevealTimer_ = 0.0f;
    resultSoundStep_ = 0;
    currentScene_ = Scene::Result;
    // スコアを確定し、モード別ハイスコアを超えたら保存する。
    // プレビューとチュートリアルでは保存しない。
    isNewHighScore_ = false;
    isNewCoinUnlock_ = false;
    if (!isTuningPreview_ && !isAnimationPreview_ && !IsTutorialMode()) {
        const int score = CurrentScore();
        int& highScore =
            gameMode_ == GameMode::Rush ? rushHighScore_ : normalHighScore_;
        isNewHighScore_ = score > highScore;
        if (isNewHighScore_) {
            highScore = score;
        }
        // コイン上限アンロック: Sランク到達で段階1、ラッシュクリアで
        // 段階2。最大5枚は変えず、ウェーブ開始時の初期ストックが増える。
        const int previousUnlockLevel = coinUnlockLevel_;
        if (player_->GetMaxStylePoints() >= 1200.0f) {
            coinUnlockLevel_ = std::max(coinUnlockLevel_, 1);
        }
        if (isClear && gameMode_ == GameMode::Rush) {
            coinUnlockLevel_ = std::max(coinUnlockLevel_, 2);
        }
        isNewCoinUnlock_ = coinUnlockLevel_ > previousUnlockLevel;
        if (isNewHighScore_ || isNewCoinUnlock_) {
            SaveHighScores();
            if (titleScene_ != nullptr) {
                titleScene_->SetHighScores(normalHighScore_,
                                           rushHighScore_);
                titleScene_->SetCoinUnlockLevel(coinUnlockLevel_);
            }
        }
    }
    // WIPEOUT演出で既に鳴らした場合は二重に鳴らさない。
    if (!isClear || playClearSound) {
        audioManager_.Play(isClear ? SoundEffect::MissionClear
                                   : SoundEffect::GameOver);
    }
    effectManager_.Play(isClear ? EffectEvent::MissionClear
                                : EffectEvent::GameOver,
                        player_->GetPosition(), 0.0f);
}

bool SceneManager::CurrentWaveHasBoss() const
{
    int meleeCount = 0;
    int shooterCount = 0;
    int heavyCount = 0;
    int shieldCount = 0;
    int bossCount = 0;
    WaveComposition(currentWave_, meleeCount, shooterCount, heavyCount,
                    shieldCount, bossCount);
    return bossCount > 0;
}

bool SceneManager::BeginWipeout(bool forceWipeout)
{
    const auto& shader = tuningConfig_.GetValues().shader;
    // エディタのWIPEOUT強さと、既存のVFX量の両方で調整できる。
    // どちらかが0なら演出なしで次へ進む。チュートリアルクリアだけは
    // 強さ設定によらず必ず演出を出す。
    float strength = std::clamp(shader.wipeoutStrength, 0.0f, 2.0f) *
                     std::clamp(shader.vfxAmount, 0.0f, 1.5f);
    if (forceWipeout) {
        strength = std::max(strength, 0.8f);
    }
    if ((strength <= 0.01f && !forceWipeout) || isTuningPreview_ ||
        isAnimationPreview_) {
        EnterResult(true);
        return false;
    }
    wipeoutTimer_ = 0.0f;
    wipeoutDuration_ = kWipeoutSeconds;
    wipeoutStrength_ = strength;
    isWipeoutClearSoundPlayed_ = false;
    wipeoutCameraStartPosition_ = camera_->GetPosition();
    wipeoutPlayerPosition_ = player_->GetPosition();
    lockOnTarget_ = nullptr;
    // 構えたまま倒すと照準追従が演出カメラへ付いてくるため、
    // 演出開始時に構えを解除して向きを固定する。
    player_->ReleaseAimForWipeout();
    currentScene_ = Scene::Wipeout;
    // 全滅の瞬間の衝撃。文字に色が満ちる音は少し遅らせて重ねる。
    audioManager_.Play(SoundEffect::JustReflect, 0.85f);
    effectManager_.Play(EffectEvent::MissionClear, player_->GetPosition(),
                        0.0f);
    camera_->AddShake(0.10f * std::min(strength, 1.5f), 0.35f);
    camera_->AddFovPunch(-0.05f * std::min(strength, 1.5f));
    dualSenseFeedback_.PulseJust();
    const auto& gameplay = tuningConfig_.GetValues().gameplay;
    if (gameplay.vibrationEnabled && gameplay.vibrationGain > 0.0f) {
        inputPoller_.Vibrate(
            static_cast<int>(650.0f * gameplay.vibrationGain), 140);
    }
    return true;
}

void SceneManager::FinishWipeout()
{
    wipeoutTimer_ = 0.0f;
    player_->EndWipeoutPose();
    // クリア音は演出中に鳴らしているため二重に鳴らさない。
    // 早くスキップしてまだ鳴っていない場合だけここで鳴らす。
    EnterResult(true, false, !isWipeoutClearSoundPlayed_);
    DrawResult();
}

void SceneManager::UpdateWipeout(const InputState& input, float rawDeltaTime)
{
    wipeoutTimer_ += rawDeltaTime;
    const float progress =
        wipeoutDuration_ > 0.0f ? wipeoutTimer_ / wipeoutDuration_ : 1.0f;
    // 文字に色が満ちる瞬間にクリア音を重ねる。
    if (!isWipeoutClearSoundPlayed_ && progress >= 0.14f) {
        isWipeoutClearSoundPlayed_ = true;
        audioManager_.Play(SoundEffect::MissionClear, 0.9f);
    }
    const bool isSkipPressed =
        input.isConfirmPressed || input.isCancelPressed ||
        input.isPausePressed ||
        (input.isMouseInputEnabled && input.isMouseLeftPressed);
    if ((wipeoutTimer_ > 0.35f && isSkipPressed) || progress >= 1.0f) {
        FinishWipeout();
        return;
    }
    // 世界はほぼ止めたまま描き、カメラだけが回り込む。
    // 文字はUpdateBattle内でプレイヤーの前に、フェードと案内は末尾で描く。
    InputState neutral;
    neutral.mouseX = input.mouseX;
    neutral.mouseY = input.mouseY;
    neutral.isMouseInputEnabled = false;
    neutral.isMouseLookEnabled = false;
    UpdateBattle(neutral, rawDeltaTime * 0.055f);
}

void SceneManager::DrawWipeoutTextLayer() const
{
    const UiDraw::Layout layout = UiDraw::GetLayout();
    const float progress = wipeoutDuration_ > 0.0f
                               ? WipeoutClamp01(wipeoutTimer_ /
                                                wipeoutDuration_)
                               : 1.0f;
    const float strength = std::clamp(wipeoutStrength_, 0.0f, 2.0f);
    const int width = layout.screenWidth;
    const int height = layout.screenHeight;

    // 脱色の近似。灰色〜暗い青緑を薄く重ね、後半は黄色〜
    // マスタード色調へ移してから抜けていく。
    const float desaturateRate =
        WipeoutSmooth(0.0f, 0.05f, progress) *
        (1.0f - WipeoutSmooth(0.62f, 0.95f, progress));
    const int desaturateAlpha = std::clamp(
        static_cast<int>(125.0f * desaturateRate * std::min(strength, 1.4f)),
        0, 200);
    const float mustardRate = WipeoutSmooth(0.22f, 0.55f, progress) *
                              (1.0f - WipeoutSmooth(0.80f, 1.0f, progress));
    const int mustardAlpha = std::clamp(
        static_cast<int>(78.0f * mustardRate * std::min(strength, 1.4f)), 0,
        160);
    // 脱色とマスタード色調は全画面を2回塗っていたため、色と
    // 不透明度を合成して1回で描く。見た目はほぼ同じで、
    // 全画面の描画量が半分になる。
    if (desaturateAlpha > 0 || mustardAlpha > 0) {
        const float alpha1 = desaturateAlpha / 255.0f;
        const float alpha2 = mustardAlpha / 255.0f;
        const float combinedAlpha = 1.0f - (1.0f - alpha1) * (1.0f - alpha2);
        const float weight1 = combinedAlpha > 0.001f
                                  ? alpha1 * (1.0f - alpha2) / combinedAlpha
                                  : 0.0f;
        const float weight2 = combinedAlpha > 0.001f
                                  ? alpha2 / combinedAlpha
                                  : 0.0f;
        const int red = std::clamp(
            static_cast<int>(64.0f * weight1 + 196.0f * weight2), 0, 255);
        const int green = std::clamp(
            static_cast<int>(82.0f * weight1 + 142.0f * weight2), 0, 255);
        const int blue = std::clamp(
            static_cast<int>(80.0f * weight1 + 28.0f * weight2), 0, 255);
        SetDrawBlendMode(
            DX_BLENDMODE_ALPHA,
            std::clamp(static_cast<int>(combinedAlpha * 255.0f), 0, 255));
        DrawBox(0, 0, width, height, GetColor(red, green, blue), TRUE);
        SetDrawBlendMode(DX_BLENDMODE_NOBLEND, 0);
    }

    // 横方向グリッチと走査線。冒頭だけ強く、色が満ちると収まる。
    const float glitchRate =
        (1.0f - WipeoutSmooth(0.05f, 0.30f, progress)) *
        std::min(strength, 1.5f);
    if (glitchRate > 0.02f) {
        const int frame = static_cast<int>(wipeoutTimer_ * 24.0f);
        for (int i = 0; i < 14; ++i) {
            const unsigned int hash =
                static_cast<unsigned int>(frame * 2654435761u +
                                          static_cast<unsigned int>(i) *
                                              40503u);
            const int barY = static_cast<int>(hash % static_cast<unsigned int>(
                                                      std::max(height, 1)));
            const int barHeight = 2 + static_cast<int>((hash >> 8) % 9u);
            const int barX = static_cast<int>((hash >> 16) % 160u) - 80;
            const int alpha = std::clamp(
                static_cast<int>(90.0f * glitchRate), 0, 160);
            SetDrawBlendMode(DX_BLENDMODE_ALPHA, alpha);
            DrawBox(barX, barY, barX + width, barY + barHeight,
                    i % 3 == 0 ? GetColor(0, 215, 190)
                    : i % 3 == 1 ? GetColor(255, 72, 40)
                                 : GetColor(240, 240, 230),
                    TRUE);
        }
        SetDrawBlendMode(DX_BLENDMODE_NOBLEND, 0);
        const int scanAlpha =
            std::clamp(static_cast<int>(30.0f * glitchRate), 0, 60);
        SetDrawBlendMode(DX_BLENDMODE_ALPHA, scanAlpha);
        // 走査線は間隔と太さを倍にして描画回数を半分にする。
        // 覆う割合は同じため見た目はほぼ変わらない。
        for (int y = 0; y < height; y += 8) {
            DrawBox(0, y, width, y + 2, GetColor(0, 0, 0), TRUE);
        }
        SetDrawBlendMode(DX_BLENDMODE_NOBLEND, 0);
    }

    // 巨大なWIPEOUT文字。最初は薄い輪郭だけ、約0.5秒で左から
    // 虹色に色づき、鮮やかな黄色〜オレンジへ落ち着く。後半は
    // 暗いシルエットになって薄れる。
    const char* const kText = "WIPEOUT";
    constexpr int kLetterCount = 7;
    const float punchRate =
        1.0f + 0.045f * (1.0f - WipeoutSmooth(0.10f, 0.30f, progress)) *
                   std::min(strength, 1.5f);
    const float fontScale =
        (static_cast<float>(height) * 0.32f / 56.0f) * punchRate;
    int letterWidths[kLetterCount];
    int lettersWidth = 0;
    for (int i = 0; i < kLetterCount; ++i) {
        const char letter[2] = {kText[i], '\0'};
        letterWidths[i] =
            UiDraw::TextWidth(letter, UiDraw::FontRole::Hero, fontScale);
        lettersWidth += letterWidths[i];
    }
    // 画面幅いっぱいに広げ、両端が少し切れるくらいの迫力にする。
    const float targetWidth = static_cast<float>(width) * 1.02f;
    const float tracking =
        std::max(0.0f, (targetWidth - static_cast<float>(lettersWidth)) /
                           static_cast<float>(kLetterCount - 1));
    const int totalWidth = lettersWidth +
                           static_cast<int>(tracking *
                                            static_cast<float>(
                                                kLetterCount - 1));
    const int textHeight = static_cast<int>(56.0f * fontScale);
    const int textX = width / 2 - totalWidth / 2;
    const int textY = height / 2 - textHeight / 2;
    const float fillRate = WipeoutSmooth(0.10f, 0.26f, progress);
    const float fadeRate = WipeoutSmooth(0.66f, 0.88f, progress);
    const int baseAlpha = std::clamp(
        static_cast<int>(255.0f * WipeoutSmooth(0.0f, 0.04f, progress) *
                         (1.0f - 0.75f * fadeRate)),
        0, 255);
    // イタリック風の傾きは、横帯ごとに描画位置をずらして作る。
    constexpr int kSliceCount = 8;
    const float shear = static_cast<float>(textHeight) * 0.16f;
    const int glitchFrame = static_cast<int>(wipeoutTimer_ * 24.0f);
    for (int slice = 0; slice < kSliceCount; ++slice) {
        const int sliceTop = textY + textHeight * slice / kSliceCount;
        const int sliceBottom =
            textY + textHeight * (slice + 1) / kSliceCount + 2;
        SetDrawArea(0, sliceTop, width, sliceBottom);
        const float sliceRate =
            (static_cast<float>(slice) + 0.5f) /
            static_cast<float>(kSliceCount);
        int sliceGlitchX = 0;
        if (glitchRate > 0.05f) {
            const unsigned int hash =
                static_cast<unsigned int>(glitchFrame * 2246822519u +
                                          static_cast<unsigned int>(slice) *
                                              3266489917u);
            sliceGlitchX = static_cast<int>(
                (static_cast<float>(hash % 41u) - 20.0f) * glitchRate);
        }
        const int drawX = textX +
                          static_cast<int>(shear * (1.0f - sliceRate)) +
                          sliceGlitchX;
        int letterX = drawX;
        for (int i = 0; i < kLetterCount; ++i) {
            const char letter[2] = {kText[i], '\0'};
            // 輪郭。色が満ちる前から薄く見せ、満ちた後も縁として残す。
            const int outlineAlpha = std::clamp(
                static_cast<int>(static_cast<float>(baseAlpha) *
                                 (fillRate < 1.0f ? 0.55f : 0.35f)),
                0, 255);
            const int outlineOffset =
                std::max(2, static_cast<int>(fontScale * 0.7f));
            for (int offsetIndex = 0; offsetIndex < 4; ++offsetIndex) {
                const int offsetX = offsetIndex == 0   ? -outlineOffset
                                    : offsetIndex == 1 ? outlineOffset
                                                       : 0;
                const int offsetY = offsetIndex == 2   ? -outlineOffset
                                    : offsetIndex == 3 ? outlineOffset
                                                       : 0;
                const TuningColor& outline =
                    tuningConfig_.GetValues().shader.wipeoutOutlineColor;
                // 影付き描画だと1文字で影と本体の2回描くため、
                // 巨大文字の重ね描きでは影なしを使う。
                UiDraw::DrawTextPlain(
                    letterX + offsetX, textY + offsetY, letter,
                    GetColor(outline.red, outline.green, outline.blue),
                    UiDraw::FontRole::Hero, fontScale, outlineAlpha);
            }
            // 色満ち。文字ごとに順に色づき、虹色から黄色へ寄る。
            const float letterFill = WipeoutClamp01(
                fillRate * static_cast<float>(kLetterCount) -
                static_cast<float>(i));
            if (letterFill > 0.0f) {
                const float settleRate =
                    WipeoutSmooth(0.20f, 0.42f, progress);
                // 虹色の各成分を黄色〜オレンジへ寄せる。
                static constexpr int kRainbow[7][3] = {
                    {255, 70, 60},  {255, 140, 40}, {255, 220, 60},
                    {90, 230, 110}, {60, 200, 255}, {90, 110, 255},
                    {220, 90, 255},
                };
                const TuningColor& textColor =
                    tuningConfig_.GetValues().shader.wipeoutTextColor;
                const TuningColor& outlineColor =
                    tuningConfig_.GetValues().shader.wipeoutOutlineColor;
                unsigned int color = WipeoutColorLerp(
                    kRainbow[i][0], kRainbow[i][1], kRainbow[i][2],
                    textColor.red, textColor.green, textColor.blue,
                    settleRate);
                // 後半は輪郭色のシルエットへ落とす。虹色はこの頃には
                // 文字色へ収束しているため、文字色からの補間で近似する。
                if (fadeRate > 0.0f) {
                    color = WipeoutColorLerp(
                        textColor.red, textColor.green, textColor.blue,
                        outlineColor.red, outlineColor.green,
                        outlineColor.blue, fadeRate);
                }
                const int letterAlpha = std::clamp(
                    static_cast<int>(static_cast<float>(baseAlpha) *
                                     letterFill),
                    0, 255);
                UiDraw::DrawTextPlain(letterX, textY, letter, color,
                                 UiDraw::FontRole::Hero, fontScale,
                                 letterAlpha);
            }
            letterX += letterWidths[i] + static_cast<int>(tracking);
        }
    }
    SetDrawArea(0, 0, width, height);
}

void SceneManager::DrawWipeoutForeground() const
{
    const UiDraw::Layout layout = UiDraw::GetLayout();
    const float progress = wipeoutDuration_ > 0.0f
                               ? WipeoutClamp01(wipeoutTimer_ /
                                                wipeoutDuration_)
                               : 1.0f;
    // 最後はプレイヤーへズームしながら黒へフェードアウトし、
    // そのままリザルト画面へつなぐ。プレイヤーも含めて覆うため
    // 最前面で描く。
    const float fadeOutRate = WipeoutSmooth(0.86f, 1.0f, progress);
    if (fadeOutRate > 0.0f) {
        SetDrawBlendMode(DX_BLENDMODE_ALPHA,
                         static_cast<int>(255.0f * fadeOutRate));
        DrawBox(0, 0, layout.screenWidth, layout.screenHeight,
                GetColor(0, 0, 0), TRUE);
        SetDrawBlendMode(DX_BLENDMODE_NOBLEND, 0);
    }
    // スキップ案内は少し遅れて小さく出す。
    if (progress > 0.14f && progress < 0.84f) {
        const KeyHint hints[] = {
            {"×", "Enter", "クリック", "スキップ"},
        };
        DrawKeyHints(layout.screenWidth / 2,
                     layout.screenHeight - layout.Scale(64.0f),
                     lastInputDevice_, hints, 1, layout, &tuningConfig_);
    }
}


void SceneManager::PruneDefeatedEnemies()
{
    for (auto iterator = enemies_.begin(); iterator != enemies_.end();) {
        if ((*iterator)->IsDead()) {
            if (lockOnTarget_ == iterator->get()) {
                lockOnTarget_ = nullptr;
            }
            // 撃破数は死亡した時点で数え、モデルは死亡アニメーションの
            // 再生が終わってから消す（未設定なら従来どおり即座に消える）。
            if (!(*iterator)->IsDefeatCounted()) {
                (*iterator)->MarkDefeatCounted();
                const int typeIndex = std::clamp(
                    static_cast<int>((*iterator)->GetType()), 0, 4);
                ++defeatedByType_[static_cast<size_t>(typeIndex)];
                ++defeatedCount_;
            }
            if ((*iterator)->IsDeathAnimationFinished()) {
                iterator = enemies_.erase(iterator);
            } else {
                ++iterator;
            }
        } else {
            ++iterator;
        }
    }
}

Enemy* SceneManager::FindLockOnCandidate() const
{
    Enemy* bestEnemy = nullptr;
    float bestScore = 1.0e9f;
    const VECTOR cameraForward = camera_->GetForwardXZ();
    const VECTOR playerPosition = player_->GetPosition();

    for (const std::unique_ptr<Enemy>& enemy : enemies_) {
        if (enemy->IsDead()) {
            continue;
        }
        // ロックオン判定も被弾カプセル基準にする。距離はカプセル表面
        // までとし、大型敵は少し遠くからでも対象になる。
        VECTOR toEnemy = VSub(enemy->GetChestPosition(), playerPosition);
        toEnemy.y = 0.0f;
        const float centerDistance = VSize(toEnemy);
        const float distance =
            std::max(0.0f, centerDistance - enemy->GetCapsuleRadius());
        if (centerDistance < 0.001f || distance > kLockOnRange) {
            continue;
        }
        const float forwardDot =
            (cameraForward.x * toEnemy.x + cameraForward.z * toEnemy.z) /
            centerDistance;
        if (forwardDot < kLockOnMinimumForwardDot) {
            continue;
        }
        // 角度そのものではなく内積から評価し、acosの計算を避ける。
        const float score = (1.0f - forwardDot) * 6.7f + distance * 0.05f;
        if (score < bestScore) {
            bestScore = score;
            bestEnemy = enemy.get();
        }
    }
    return bestEnemy;
}

void SceneManager::UpdateBattle(const InputState& input, float rawDeltaTime)
{
    if (battleTimeSeconds_ <= 0.0f) {
        DebugLog::Write("Battle: 戦闘更新の初フレーム enemies=%d\n",
                        static_cast<int>(enemies_.size()));
    }
    battleTimeSeconds_ += rawDeltaTime;
    // ラッシュモードは制限時間を超えたら時間切れで終了する。
    if (gameMode_ == GameMode::Rush && currentScene_ != Scene::Wipeout &&
        battleTimeSeconds_ >=
        tuningConfig_.GetValues().title.rushTimeLimitSeconds) {
        EnterResult(false, true);
        DrawResult();
        return;
    }
    // FPS表示用の平滑化。瞬間値の跳ねを避ける。
    if (rawDeltaTime > 0.0001f) {
        const float frameRate = 1.0f / rawDeltaTime;
        smoothedFrameRate_ = smoothedFrameRate_ <= 0.0f
                                 ? frameRate
                                 : smoothedFrameRate_ * 0.9f + frameRate * 0.1f;
    }
    const float worldDeltaTime =
        rawDeltaTime * timescaleManager_.GetCurrentTimescale();

    if (lockOnTarget_ != nullptr) {
        VECTOR toLockTarget = VSub(lockOnTarget_->GetPosition(), player_->GetPosition());
        toLockTarget.y = 0.0f;
        if (lockOnTarget_->IsDead() || VSize(toLockTarget) > kLockOnReleaseDistance) {
            lockOnTarget_ = nullptr;
        }
    }

    // 敵と世界は遅いまま、プレイヤーだけ相対的に速く動けるようにする。
    const float playerTimescale = player_->IsCoinSlowMotionActive()
        ? std::max(timescaleManager_.GetCurrentTimescale(),
                   GameParameters::kPlayerSlowMotionTimescale)
        : timescaleManager_.GetCurrentTimescale();
    player_->UpdateLogic(rawDeltaTime * playerTimescale, input);
    // 敵弾の写しを渡し、コイン連鎖で反射された分を引き取る。
    {
        std::vector<Player::EnemyBulletSnapshot> bulletSnapshot;
        bulletSnapshot.reserve(enemyProjectiles_.size());
        for (size_t i = 0; i < enemyProjectiles_.size(); ++i) {
            const EnemyProjectile& projectile = enemyProjectiles_[i];
            if (!projectile.isReflected) {
                bulletSnapshot.push_back({static_cast<int>(i),
                                          projectile.position,
                                          projectile.damage});
            }
        }
        player_->SetEnemyBulletSnapshot(bulletSnapshot);
    }
    // コインは内部で専用倍率を一度だけ適用するため、実時間を渡す。
    player_->UpdateCombat(rawDeltaTime, input, enemies_, lockOnTarget_);
    {
        const std::vector<Player::ReflectedBullet> reflectedBullets =
            player_->ConsumeReflectedBullets();
        // 元の敵弾を後ろから消し、反射弾として入れ直す。
        std::vector<int> sourceIndices;
        for (const Player::ReflectedBullet& reflected : reflectedBullets) {
            sourceIndices.push_back(reflected.sourceIndex);
        }
        std::sort(sourceIndices.begin(), sourceIndices.end(),
                  [](int left, int right) { return left > right; });
        for (const int sourceIndex : sourceIndices) {
            if (sourceIndex >= 0 &&
                sourceIndex < static_cast<int>(enemyProjectiles_.size())) {
                enemyProjectiles_.erase(enemyProjectiles_.begin() +
                                        sourceIndex);
            }
        }
        for (const Player::ReflectedBullet& reflected : reflectedBullets) {
            enemyProjectiles_.push_back({reflected.position,
                                        reflected.velocity, 3.0f, true,
                                        reflected.damage, true});
        }
    }
    // 命中直後は敵側だけほぼ止め、ヒットストップの手応えを作る。
    const float enemyDeltaTime =
        player_->IsHitStopActive() ? worldDeltaTime * 0.05f : worldDeltaTime;

    waveBannerTimer_ = std::max(0.0f, waveBannerTimer_ - rawDeltaTime);
    PruneDefeatedEnemies();
    if (enemies_.empty() && currentScene_ == Scene::Battle &&
        !IsTutorialMode()) {
        if (currentWave_ < WaveCount()) {
            // ウェーブクリアでは演出を出さず、そのまま次へ進む。
            SpawnWave(currentWave_ + 1, true);
        } else if (CurrentWaveHasBoss()) {
            // WIPEOUT演出は最後のボスを倒したときだけ。
            if (!BeginWipeout()) {
                DrawResult();
                return;
            }
        } else {
            EnterResult(true);
            DrawResult();
            return;
        }
    }

    if (input.isLockOnPressed) {
        lockOnTarget_ = lockOnTarget_ != nullptr ? nullptr : FindLockOnCandidate();
        if (lockOnTarget_ != nullptr) {
            audioManager_.Play(SoundEffect::LockOn);
            effectManager_.Play(EffectEvent::LockOn,
                                lockOnTarget_->GetChestPosition(), 0.0f);
        }
    }

    const VECTOR playerPosition = player_->GetPosition();
    // ライトと影を先に用意する。影パスは描画先とカメラを切り替えるため、
    // 終了後に描画先を戻し、この後のカメラ更新で上書きする。
    // 敵の影は前フレームの位置で落ちるが、1フレームの遅れは見えない。
    {
        const TuningValues& tuning = tuningConfig_.GetValues();
        SceneLighting::Apply(tuning, playerPosition, battleTimeSeconds_);
        if (SceneLighting::BeginShadowPass(tuning, playerPosition)) {
            Arena::DrawShadowCasters(playerPosition,
                                     tuning.lights.shadowAreaSize);
            for (const std::unique_ptr<Enemy>& enemy : enemies_) {
                if (!enemy->IsDead()) {
                    enemy->Draw();
                }
            }
            player_->Draw();
            SceneLighting::EndShadowPass();
            shaderManager_.RestoreWorldDrawScreen();
        }
    }
    // コインを撃つにはマウスで狙える必要があるため、通常は自由視点のまま。
    // ロックオン中だけ対象を捉える追跡カメラへ切り替える。
    AimCameraFrame aimFrame;
    aimFrame.blend = player_->GetAimBlend();
    aimFrame.anchor = player_->GetAimAnchor();
    aimFrame.sideOffset = player_->GetAimSideOffset();
    aimFrame.coinZoomRate = player_->GetCoinZoomRate();
    // 壁際で敵に挟まれてもカメラが暴走しないよう、敵カプセルも
    // カメラ衝突へ含める。
    {
        std::vector<CameraObstacleCapsule> capsules;
        capsules.reserve(enemies_.size());
        for (const std::unique_ptr<Enemy>& enemy : enemies_) {
            if (enemy && !enemy->IsDead()) {
                capsules.push_back({enemy->GetCapsuleBottom(),
                                    enemy->GetCapsuleTop(),
                                    enemy->GetCapsuleRadius()});
            }
        }
        camera_->SetObstacleCapsules(capsules);
    }
    camera_->SetPlayerCapsule(player_->GetCapsuleRadius(),
                              player_->GetCapsuleHeight());
    // 空中コインを構えている間は、ロックオン追跡で照準が敵へ
    // 吸い込まれないよう自由視点を優先する。ロックオン対象自体は
    // 連鎖の反射先候補として保持し、コインが無くなれば追跡へ戻る。
    const bool coinAimPriority =
        player_->HasCoinInAir() && aimFrame.blend > 0.05f;
    if (currentScene_ == Scene::Wipeout) {
        // 演出中はカメラを複数カットで切り替える。各カット内では
        // ゆっくり動き、カットの境目で角度・距離・高さが跳ぶ。
        // 最後のカットはプレイヤーへズームし、フェードアウトへつなぐ。
        const float progress =
            wipeoutDuration_ > 0.0f
                ? WipeoutClamp01(wipeoutTimer_ / wipeoutDuration_)
                : 1.0f;
        const VECTOR center = wipeoutPlayerPosition_;
        const float startOffsetX =
            wipeoutCameraStartPosition_.x - center.x;
        const float startOffsetZ =
            wipeoutCameraStartPosition_.z - center.z;
        const float startRadius = std::clamp(
            std::sqrt(startOffsetX * startOffsetX +
                      startOffsetZ * startOffsetZ),
            5.0f, 11.0f);
        const float startAngle = std::atan2(startOffsetX, startOffsetZ);
        // カット定義: 開始進行率、角度のずれ（開始・終了）、
        // 距離（開始・終了）、高さ（開始・終了）、注視点の高さ。
        struct WipeoutCut {
            float startProgress;
            float angleFrom;
            float angleTo;
            float radiusFrom;
            float radiusTo;
            float heightFrom;
            float heightTo;
            float targetHeight;
        };
        const WipeoutCut cuts[] = {
            // 1: 低位置から回り込みながら寄る。
            {0.00f, 0.0f, 0.55f, startRadius, 6.4f,
             wipeoutCameraStartPosition_.y - center.y, 1.15f, 1.25f},
            // 2: 反対側の斜め前から近くで捉える。
            {0.20f, 2.35f, 2.75f, 4.6f, 4.0f, 1.0f, 1.35f, 1.30f},
            // 3: 高い位置へ引いて全体と文字を見せる。
            {0.40f, -1.15f, -0.65f, 8.6f, 7.6f, 3.6f, 3.0f, 1.10f},
            // 4: 横から低く、ゆっくり回り込む。
            {0.60f, 1.25f, 1.70f, 5.4f, 4.7f, 0.85f, 1.05f, 1.35f},
            // 5: 正面寄りからプレイヤーへズームする。
            {0.80f, 0.35f, 0.12f, 4.8f, 1.9f, 1.45f, 1.55f, 1.45f},
        };
        constexpr int kCutCount =
            static_cast<int>(sizeof(cuts) / sizeof(cuts[0]));
        int cutIndex = 0;
        for (int i = 0; i < kCutCount; ++i) {
            if (progress >= cuts[i].startProgress) {
                cutIndex = i;
            }
        }
        const WipeoutCut& cut = cuts[cutIndex];
        const float cutEnd = cutIndex + 1 < kCutCount
                                 ? cuts[cutIndex + 1].startProgress
                                 : 1.0f;
        const float cutRate = WipeoutSmooth(
            cut.startProgress, cutEnd, progress);
        const float angle =
            startAngle + WipeoutLerp(cut.angleFrom, cut.angleTo, cutRate);
        float radius =
            WipeoutLerp(cut.radiusFrom, cut.radiusTo, cutRate);
        const VECTOR target =
            VAdd(center, VGet(0.0f, cut.targetHeight, 0.0f));
        const VECTOR direction =
            VGet(std::sin(angle), 0.0f, std::cos(angle));
        // 壁へめり込まないよう、障害物があれば手前で止める。
        // プレイヤーの内側へも入らないよう最小距離を保つ。
        const float hitDistance =
            Arena::RaycastDistance(target, direction, radius);
        if (hitDistance > 0.0f) {
            radius = std::clamp(hitDistance - 0.3f, 1.8f, radius);
        }
        radius = std::max(radius, 1.8f);
        const float cameraHeight =
            center.y + WipeoutLerp(cut.heightFrom, cut.heightTo, cutRate);
        // 全滅直後の衝撃だけ、短く小さく揺らす。
        const float shakeRate =
            std::exp(-wipeoutTimer_ * 6.0f) *
            std::min(wipeoutStrength_, 1.5f);
        const float shakeX =
            std::sin(wipeoutTimer_ * 71.0f) * 0.07f * shakeRate;
        const float shakeY =
            std::cos(wipeoutTimer_ * 83.0f) * 0.05f * shakeRate;
        const VECTOR cameraPosition = VGet(
            center.x + direction.x * radius + shakeX,
            cameraHeight + shakeY, center.z + direction.z * radius);
        camera_->SetOrbitView(cameraPosition, target);
        camera_->ApplyCamera();
    } else if (lockOnTarget_ != nullptr && !coinAimPriority) {
        // ロックオンは敵の体の中心（被弾カプセルの中心）を捉える。
        // 固定の高さだと大きい敵では足寄り、小さい敵では頭上になる。
        camera_->Update(playerPosition,
                        lockOnTarget_->GetBodyCenterPosition(),
                        true, input, rawDeltaTime, aimFrame);
    } else {
        camera_->Update(playerPosition, VGet(0.0f, 0.0f, 0.0f),
                        false, input, rawDeltaTime, aimFrame);
    }

    // 床の平面反射用に、鏡像カメラでステージ・敵・プレイヤーを描く。
    // 敵の姿勢は前フレーム分になるが、影パスと同じく1フレームの
    // 遅れは見えない。WIPEOUT中はモデルをモノクロで映す。
    {
        const TuningValues& tuning = tuningConfig_.GetValues();
        const bool isMonochrome = currentScene_ == Scene::Wipeout;
        const VECTOR reflectionCameraPosition =
            camera_->GetDrawPosition();
        if (SceneLighting::BeginReflectionPass(
                tuning, reflectionCameraPosition,
                VAdd(reflectionCameraPosition,
                     camera_->GetForwardVector()),
                camera_->GetFieldOfView())) {
            Arena::DrawReflection();
            SceneLighting::SetReceiverEnabled(true);
            for (const std::unique_ptr<Enemy>& enemy : enemies_) {
                enemy->Draw(isMonochrome);
            }
            player_->Draw(isMonochrome);
            SceneLighting::SetReceiverEnabled(false);
            player_->DrawCoins();
            player_->DrawCombatEffects(isMonochrome);
            SceneLighting::EndReflectionPass();
        }
        // 開始に失敗した場合も描画先を戻す。カメラは直後に反映し直す。
        shaderManager_.RestoreWorldDrawScreen();
        camera_->ApplyCamera();
    }
    // ボリュメトリック用に、本カメラから見た深度を描く。敵と
    // プレイヤーの姿勢は前フレーム分になるが、影・反射パスと同じく
    // 1フレームの遅れは霧の止まる位置には見えない。チュートリアル
    // 練習場でも同じ経路で描く。
    {
        const TuningValues& tuning = tuningConfig_.GetValues();
        const VECTOR volumetricCameraPosition =
            camera_->GetDrawPosition();
        if (SceneLighting::BeginVolumetricDepthPass(
                tuning, volumetricCameraPosition,
                VAdd(volumetricCameraPosition,
                     camera_->GetForwardVector()),
                camera_->GetFieldOfView())) {
            Arena::DrawVolumetricDepth();
            // 死亡モーション中の敵も画面では霧を止めるため含める。
            for (const std::unique_ptr<Enemy>& enemy : enemies_) {
                enemy->Draw();
            }
            player_->Draw();
            SceneLighting::EndVolumetricDepthPass();
        }
        shaderManager_.RestoreWorldDrawScreen();
        camera_->ApplyCamera();
    }

    // カメラを確定してからステージを描く。更新前に描くと前フレームや
    // タイトルのカメラで描かれ、戦闘でステージだけ消えたように見える。
    Arena::Draw(battleTimeSeconds_);

    for (const std::unique_ptr<Enemy>& enemy : enemies_) {
        enemy->SetTargetPosition(playerPosition);
        enemy->Update(enemyDeltaTime, enemies_, playerPosition,
                      player_->GetCapsuleRadius());
        if (enemy->ConsumeAttackStart()) {
            // 敵の攻撃開始ボイス。位置つきで鳴らし、方向が分かる
            // ようにする。盾持ちは攻撃開始でも嘲りの声を出す。
            const VECTOR enemyPosition = enemy->GetPosition();
            const VECTOR cameraForward = camera_->GetForwardXZ();
            const auto playEnemyVoice = [&](VoiceLine line) {
                audioManager_.PlayVoiceAt(
                    line, enemyPosition.x, enemyPosition.z,
                    playerPosition.x, playerPosition.z, cameraForward.x,
                    cameraForward.z);
            };
            switch (enemy->GetType()) {
            case EnemyType::Melee:
                playEnemyVoice(VoiceLine::MeleeCharge);
                break;
            case EnemyType::Shooter:
                playEnemyVoice(VoiceLine::ShooterLock);
                break;
            case EnemyType::Heavy:
                playEnemyVoice(VoiceLine::BruteShockwave);
                break;
            case EnemyType::Shield:
                playEnemyVoice(VoiceLine::ShieldBlock);
                break;
            default:
                break;
            }
        }
        if (enemy->ConsumeDownRecover()) {
            const VECTOR enemyPosition = enemy->GetPosition();
            const VECTOR cameraForward = camera_->GetForwardXZ();
            audioManager_.PlayVoiceAt(
                VoiceLine::BossRecover, enemyPosition.x, enemyPosition.z,
                playerPosition.x, playerPosition.z, cameraForward.x,
                cameraForward.z);
        }
        if (enemy->ConsumeShotRequest()) {
            // 予備動作の後に、プレイヤーの胸元へ向けて見える弾を撃つ。
            // 発生位置は種類別設定（既定は胸、手ボーン基準とずれも可）。
            const VECTOR origin = enemy->GetShotOriginPosition();
            const VECTOR target = VAdd(
                playerPosition,
                VGet(0.0f, player_->GetModelTopOffset() * 0.65f, 0.0f));
            VECTOR direction = VSub(target, origin);
            const float length = VSize(direction);
            if (length > 0.001f) {
                direction = VScale(direction, 1.0f / length);
                enemyProjectiles_.push_back(
                    {origin, VScale(direction, kEnemyProjectileSpeed), 4.0f,
                     false, enemy->GetAttackDamage()});
                audioManager_.Play(SoundEffect::EnemyShoot);
                effectManager_.Play(EffectEvent::EnemyShoot, origin, 0.0f);
            }
        }
        if (enemy->ConsumeAttackHit()) {
            // 距離・高さに加え、正面の扇（大型・ボスは全周）で判定する。
            // 予兆の扇とまったく同じ範囲なので、真後ろでは当たらない。
            if (enemy->IsPlayerInAttackHitArea(playerPosition)) {
                player_->TakeDamage(enemy->GetAttackDamage());
            }
        }
    }
    UpdateEnemyProjectiles(enemyDeltaTime);
    PruneDefeatedEnemies();
    if (enemies_.empty() && currentWave_ < WaveCount() && !player_->IsDead() &&
        currentScene_ == Scene::Battle && !IsTutorialMode()) {
        SpawnWave(currentWave_ + 1, true);
    }

    // 敵の描画順とHUD表示可否を、カメラからの深度で決める。
    struct EnemyDrawInfo {
        Enemy* enemy = nullptr;
        float depth = 0.0f;
        bool isHudVisible = false;
    };
    std::array<EnemyDrawInfo, 16> enemyDrawInfos{};
    size_t enemyDrawCount = 0;
    const VECTOR cameraPosition = camera_->GetPosition();
    VECTOR cameraForward = camera_->GetForwardVector();
    const float forwardLength = VSize(cameraForward);
    cameraForward = forwardLength > 0.000001f
                        ? VScale(cameraForward, 1.0f / forwardLength)
                        : VGet(0.0f, 0.0f, 1.0f);

    for (const std::unique_ptr<Enemy>& enemy : enemies_) {
        if (enemyDrawCount >= enemyDrawInfos.size()) {
            break;
        }
        EnemyDrawInfo& info = enemyDrawInfos[enemyDrawCount++];
        info.enemy = enemy.get();
        info.depth = VDot(cameraForward, VSub(enemy->GetPosition(), cameraPosition));

        const VECTOR headPosition = enemy->GetOverheadPosition();
        info.depth =
            VDot(cameraForward, VSub(headPosition, cameraPosition));
        // 表示可否はポストプロセス合成後、最終描画先の大きさで判定する。
        info.isHudVisible = info.depth > 0.35f;
    }

    // 接地影はモデルより先に描く。打ち上げ中も落下位置が読み取れる。
    for (const std::unique_ptr<Enemy>& enemy : enemies_) {
        Arena::DrawContactShadow(
            enemy->GetPosition(),
            enemy->GetCapsuleRadius() * 1.6f + 0.05f);
    }
    Arena::DrawContactShadow(
        playerPosition, player_->GetCapsuleRadius() * 1.45f + 0.05f);

    const float playerDepth =
        VDot(cameraForward, VSub(playerPosition, cameraPosition));
    std::sort(enemyDrawInfos.begin(), enemyDrawInfos.begin() + enemyDrawCount,
              [](const EnemyDrawInfo& left, const EnemyDrawInfo& right) {
                  return left.depth > right.depth;
              });
    // モデルだけライティングと影を受ける。コインと演出は発光表現のため外す。
    if (currentScene_ == Scene::Wipeout) {
        // WIPEOUT文字のレイヤーはステージ・敵より前、プレイヤーより
        // 後ろ。敵を全て描いてから文字を重ね、最後にプレイヤーを
        // 描くことで、プレイヤーが文字の手前に立つ見た目にする。
        // 敵とプレイヤーは白黒映画のようなモノクロで描く。文字の
        // レイヤー（ステージ・敵 → 文字 → プレイヤー）は維持し、
        // プレイヤーは文字の手前で灰色に見える。銃もプレイヤー側。
        SceneLighting::SetReceiverEnabled(true);
        for (size_t i = 0; i < enemyDrawCount; ++i) {
            enemyDrawInfos[i].enemy->Draw(true);
        }
        SceneLighting::SetReceiverEnabled(false);
        DrawWipeoutTextLayer();
        SceneLighting::SetReceiverEnabled(true);
        player_->Draw(true);
        SceneLighting::SetReceiverEnabled(false);
        player_->DrawCoins();
        player_->DrawCombatEffects(true);
    } else {
        SceneLighting::SetReceiverEnabled(true);
        for (size_t i = 0; i < enemyDrawCount; ++i) {
            if (enemyDrawInfos[i].depth > playerDepth) {
                enemyDrawInfos[i].enemy->Draw();
            }
        }
        player_->Draw();
        SceneLighting::SetReceiverEnabled(false);
        player_->DrawCoins();
        player_->DrawCombatEffects();
        SceneLighting::SetReceiverEnabled(true);
        for (size_t i = 0; i < enemyDrawCount; ++i) {
            if (enemyDrawInfos[i].depth <= playerDepth) {
                enemyDrawInfos[i].enemy->Draw();
            }
        }
        SceneLighting::SetReceiverEnabled(false);
    }
    DrawEnemyProjectiles();
    DrawDebugColliders();
    effectManager_.Update();
    effectManager_.Draw();
    // 霧と光の滲みは世界像へ合成する。WIPEOUT中は濃さを落として
    // 散乱光をモノクロにし、文字のレイヤーと脱色を壊さない。
    // 盾のもや・遮蔽シルエット・攻撃軌跡は世界側の表示のため
    // 霧の影響を受けるが、HUDは合成の後で影響を受けない。
    SceneLighting::DrawVolumetricOverlay(
        tuningConfig_.GetValues(),
        currentScene_ == Scene::Wipeout ? 0.35f : 1.0f,
        currentScene_ == Scene::Wipeout);
    // HUDはポストプロセスの後に描き、文字の読みやすさを保つ。
    shaderManager_.CompositeWorld();
    // SetDrawScreen はカメラ設定をリセットするため、合成後に投影する
    // 敵HUDとコインマーカーのために戦闘カメラを反映し直す。これを
    // しないと初期カメラで投影され、敵HUDが画面端へ寄ったり消えたりする。
    camera_->ApplyCamera();
    // 敵HUDはモデル描画の後に出し、頭上表示が体に隠れないようにする。
    // WIPEOUT演出中はHUDを全て消す。
    if (currentScene_ != Scene::Wipeout) {
        int screenWidth = 0;
        int screenHeight = 0;
        GetDrawScreenSize(&screenWidth, &screenHeight);
        for (size_t i = 0; i < enemyDrawCount; ++i) {
            const EnemyDrawInfo& info = enemyDrawInfos[i];
            if (!info.isHudVisible) {
                continue;
            }
            const VECTOR headPosition = info.enemy->GetOverheadPosition();
            const VECTOR screenPosition =
                ConvWorldPosToScreenPos(headPosition);
            if (ScreenProjection::IsVisible(info.depth, screenPosition.x,
                                            screenPosition.y, screenWidth,
                                            screenHeight)) {
                EnemyHud::Draw(*info.enemy, info.enemy == lockOnTarget_);
            }
        }
    }
    if (currentScene_ != Scene::Wipeout) {
        for (const std::unique_ptr<Enemy>& enemy : enemies_) {
            EnemyHud::DrawBossBar(*enemy);
        }
        DrawBattleHud();
    }

    if (IsTutorialMode() && currentScene_ == Scene::Battle) {
        // ステップの達成判定。実戦を終えるとここからWIPEOUTへ進む。
        // オプション表示中はrawDeltaTimeが0で渡るため進まない。
        UpdateTutorial(input, rawDeltaTime);
    } else if (enemies_.empty() && currentWave_ >= WaveCount() &&
               currentScene_ == Scene::Battle) {
        if (CurrentWaveHasBoss()) {
            BeginWipeout();
        } else {
            EnterResult(true);
            DrawResult();
            return;
        }
    } else if (player_->IsDead() && currentScene_ == Scene::Battle) {
        EnterResult(false);
    }
    if (currentScene_ == Scene::Wipeout) {
        DrawWipeoutForeground();
    }
}

void SceneManager::UpdateEnemyProjectiles(float deltaTime)
{
    const VECTOR playerCenter = VAdd(
        player_->GetPosition(),
        VGet(0.0f, player_->GetModelTopOffset() * 0.6f, 0.0f));
    for (auto iterator = enemyProjectiles_.begin();
         iterator != enemyProjectiles_.end();) {
        EnemyProjectile& projectile = *iterator;
        projectile.timer -= deltaTime;
        const float stepLength = VSize(projectile.velocity) * deltaTime;
        const VECTOR direction = stepLength > 0.000001f
                                     ? VScale(projectile.velocity,
                                              1.0f / VSize(projectile.velocity))
                                     : VGet(0.0f, 0.0f, 1.0f);
        const bool hitsObstacle =
            Arena::RaycastDistance(projectile.position, direction,
                                   stepLength + kEnemyProjectileRadius) >= 0.0f;
        projectile.position =
            VAdd(projectile.position, VScale(projectile.velocity, deltaTime));

        const VECTOR toPlayer = VSub(playerCenter, projectile.position);
        // 最接近点を過ぎて遠ざかり始めたら、通過音を一度だけ鳴らす。
        if (!projectile.hasPassedPlayer) {
            const float distance = VSize(toPlayer);
            const bool isMovingAway =
                VDot(projectile.velocity, toPlayer) < 0.0f;
            if (distance < 3.2f && isMovingAway) {
                projectile.hasPassedPlayer = true;
                const float volumeScale =
                    std::clamp(1.0f - distance / 3.2f, 0.25f, 1.0f);
                audioManager_.Play(SoundEffect::ProjectilePass, volumeScale);
            }
        }
        const bool hitsPlayer =
            !projectile.isReflected &&
            VDot(toPlayer, toPlayer) <=
                (kEnemyProjectileRadius + player_->GetCapsuleRadius() +
                 0.3f) *
                    (kEnemyProjectileRadius + player_->GetCapsuleRadius() +
                     0.3f);
        if (hitsPlayer && !player_->IsDead()) {
            player_->TakeDamage(projectile.damage);
        }
        // 反射弾は敵のカプセルへ当たるとダメージを与える。
        bool hitsEnemy = false;
        if (projectile.isReflected) {
            for (const std::unique_ptr<Enemy>& enemy : enemies_) {
                if (!enemy || enemy->IsDead()) {
                    continue;
                }
                const VECTOR toChest =
                    VSub(enemy->GetChestPosition(), projectile.position);
                const float hitRadius =
                    enemy->GetCapsuleRadius() + kEnemyProjectileRadius;
                if (VDot(toChest, toChest) <= hitRadius * hitRadius) {
                    const bool wasKilled =
                        enemy->ApplyHit(projectile.damage, 20.0f);
                    if (wasKilled) {
                        // 敵弾反射での撃破もコイン撃破として数える。
                        player_->RegisterReflectedBulletKill(
                            enemy->GetChestPosition());
                    }
                    audioManager_.Play(SoundEffect::EnemyHit);
                    hitsEnemy = true;
                    break;
                }
            }
        }
        if (projectile.timer <= 0.0f || hitsObstacle || hitsPlayer ||
            hitsEnemy || projectile.position.y < 0.0f) {
            iterator = enemyProjectiles_.erase(iterator);
        } else {
            ++iterator;
        }
    }
}

void SceneManager::DrawEnemyProjectiles() const
{
    // 敵弾は赤〜オレンジの発光体として描く。プレイヤーの金コインや
    // 青緑の差し色と混ざらず、遠くからでも「避けるもの」と分かる
    // 形にする。反射後は青白く変えて、味方側の弾だと分かるように
    // する。判定半径そのものは変えず、外側の光だけ少しはみ出す。
    for (const EnemyProjectile& projectile : enemyProjectiles_) {
        const bool isReflected = projectile.isReflected;
        const unsigned int glowColor =
            isReflected ? GetColor(70, 200, 255) : GetColor(255, 64, 28);
        const unsigned int bodyColor =
            isReflected ? GetColor(110, 225, 255) : GetColor(255, 110, 40);
        const unsigned int coreColor =
            isReflected ? GetColor(235, 250, 255)
                        : GetColor(255, 238, 200);
        const float speed = VSize(projectile.velocity);
        const VECTOR direction =
            speed > 0.001f ? VScale(projectile.velocity, 1.0f / speed)
                           : VGet(0.0f, 0.0f, 1.0f);
        // 尾は進行方向の後ろへ伸ばし、先へ行くほど細く薄くする。
        // 速度が変わっても長さが一定になるよう方向だけで決める。
        const float pulse =
            1.0f + 0.10f * std::sin(battleTimeSeconds_ * 18.0f +
                                    projectile.timer * 6.0f);
        // 発光体が深度を書くと、後から描くモデルが弾の範囲だけ
        // 消えてしまうため、深度は読むだけにする。
        SetWriteZBuffer3D(FALSE);
        SetDrawBlendMode(DX_BLENDMODE_ADD, 120);
        DrawCapsule3D(
            VSub(projectile.position, VScale(direction, 1.15f)),
            projectile.position, 0.10f, 8, glowColor, glowColor, TRUE);
        SetDrawBlendMode(DX_BLENDMODE_ADD, 170);
        DrawCapsule3D(
            VSub(projectile.position, VScale(direction, 0.70f)),
            projectile.position, 0.16f, 8, bodyColor, bodyColor, TRUE);
        // 外側の光。判定半径より少しだけ大きく、近づく弾の圧を出す。
        SetDrawBlendMode(DX_BLENDMODE_ADD, 80);
        DrawSphere3D(projectile.position,
                     kEnemyProjectileRadius * 1.35f * pulse, 12, glowColor,
                     glowColor, TRUE);
        // 本体は判定半径どおり。見た目と当たりがずれない基準にする。
        SetDrawBlendMode(DX_BLENDMODE_ADD, 210);
        DrawSphere3D(projectile.position, kEnemyProjectileRadius, 12,
                     bodyColor, coreColor, TRUE);
        // 芯は白熱した中心。暗い背景でも位置が一目で分かる。
        SetDrawBlendMode(DX_BLENDMODE_ADD, 255);
        DrawSphere3D(projectile.position,
                     kEnemyProjectileRadius * 0.52f * pulse, 10, coreColor,
                     coreColor, TRUE);
        SetWriteZBuffer3D(TRUE);
        SetDrawBlendMode(DX_BLENDMODE_NOBLEND, 0);
    }
}

void SceneManager::DrawDebugColliders() const
{
    // Debugビルドとエディタプレビューでのみ表示する。Releaseの通常
    // プレイでは設定が有効でも絶対に出さない。WIPEOUT演出中も出さない。
    if (!tuningConfig_.GetValues().gameplay.showDebugColliders ||
        currentScene_ == Scene::Wipeout) {
        return;
    }
    const bool isPreview = isTuningPreview_ || isAnimationPreview_;
#ifdef _DEBUG
    const bool isDebugBuild = true;
#else
    const bool isDebugBuild = false;
#endif
    if (!isDebugBuild && !isPreview) {
        return;
    }

    constexpr int kSegments = 24;
    const auto drawRing = [](const VECTOR& center, float radius,
                             unsigned int color) {
        for (int i = 0; i < kSegments; ++i) {
            const float angle0 = DX_PI_F * 2.0f * i / kSegments;
            const float angle1 = DX_PI_F * 2.0f * (i + 1) / kSegments;
            DrawLine3D(
                VAdd(center, VGet(std::cos(angle0) * radius, 0.0f,
                                  std::sin(angle0) * radius)),
                VAdd(center, VGet(std::cos(angle1) * radius, 0.0f,
                                  std::sin(angle1) * radius)),
                color);
        }
    };
    const auto drawCapsule = [&drawRing](const VECTOR& bottom,
                                         const VECTOR& top, float radius,
                                         unsigned int color) {
        drawRing(bottom, radius, color);
        drawRing(top, radius, color);
        for (int i = 0; i < 8; ++i) {
            const float angle = DX_PI_F * 2.0f * i / 8;
            const VECTOR offset = VGet(std::cos(angle) * radius, 0.0f,
                                       std::sin(angle) * radius);
            DrawLine3D(VAdd(bottom, offset), VAdd(top, offset), color);
        }
        // 上下の半球の輪郭も描き、カプセル全体の形が分かるようにする。
        for (int i = 0; i < kSegments; ++i) {
            const float angle0 = DX_PI_F * i / kSegments;
            const float angle1 = DX_PI_F * (i + 1) / kSegments;
            DrawLine3D(
                VAdd(top, VGet(std::cos(angle0) * radius,
                               std::sin(angle0) * radius, 0.0f)),
                VAdd(top, VGet(std::cos(angle1) * radius,
                               std::sin(angle1) * radius, 0.0f)),
                color);
            DrawLine3D(
                VAdd(bottom, VGet(std::cos(angle0) * radius,
                                  -std::sin(angle0) * radius, 0.0f)),
                VAdd(bottom, VGet(std::cos(angle1) * radius,
                                  -std::sin(angle1) * radius, 0.0f)),
                color);
        }
    };
    const auto drawSphere = [](const VECTOR& center, float radius,
                               unsigned int color) {
        for (int i = 0; i < kSegments; ++i) {
            const float angle0 = DX_PI_F * 2.0f * i / kSegments;
            const float angle1 = DX_PI_F * 2.0f * (i + 1) / kSegments;
            DrawLine3D(
                VAdd(center, VGet(std::cos(angle0) * radius, 0.0f,
                                  std::sin(angle0) * radius)),
                VAdd(center, VGet(std::cos(angle1) * radius, 0.0f,
                                  std::sin(angle1) * radius)),
                color);
            DrawLine3D(
                VAdd(center, VGet(std::cos(angle0) * radius,
                                  std::sin(angle0) * radius, 0.0f)),
                VAdd(center, VGet(std::cos(angle1) * radius,
                                  std::sin(angle1) * radius, 0.0f)),
                color);
            DrawLine3D(
                VAdd(center, VGet(0.0f, std::cos(angle0) * radius,
                                  std::sin(angle0) * radius)),
                VAdd(center, VGet(0.0f, std::cos(angle1) * radius,
                                  std::sin(angle1) * radius)),
                color);
        }
    };

    // プレイヤーカプセル（緑）。
    if (player_ != nullptr) {
        const float radius = player_->GetCapsuleRadius();
        const float height = player_->GetCapsuleHeight();
        const VECTOR position = player_->GetPosition();
        drawCapsule(VAdd(position, VGet(0.0f, radius, 0.0f)),
                    VAdd(position, VGet(0.0f, height - radius, 0.0f)),
                    radius, GetColor(60, 255, 120));
        // 空中コインの判定球（金）。
        VECTOR coinPositions[5];
        const int coinCount =
            player_->GetAirCoinPositions(coinPositions, 5);
        const float coinRadius =
            tuningConfig_.GetValues().coin.radius;
        for (int i = 0; i < coinCount; ++i) {
            drawSphere(coinPositions[i], coinRadius,
                       GetColor(255, 200, 60));
        }
    }

    for (const std::unique_ptr<Enemy>& enemy : enemies_) {
        if (enemy == nullptr || enemy->IsDead()) {
            continue;
        }
        // 敵カプセル（シアン）。Scaleを変えると実寸フィットで追従する。
        drawCapsule(enemy->GetCapsuleBottom(), enemy->GetCapsuleTop(),
                    enemy->GetCapsuleRadius(), GetColor(0, 255, 255));
        // 近接攻撃が届く範囲（地面リング）。予備動作中は赤くする。
        // 射撃型は攻撃範囲が射程のため、リングは出さない。
        if (enemy->GetType() != EnemyType::Shooter) {
            const VECTOR ground = VAdd(enemy->GetPosition(),
                                       VGet(0.0f, 0.05f, 0.0f));
            // 判定の瞬間だけ白く光らせ、予備動作中は赤、それ以外は
            // 橙にする。リング半径は実際に当たる距離と一致させる。
            drawRing(ground, enemy->GetAttackHitRange(),
                     enemy->IsAttackHitMoment()
                         ? GetColor(255, 255, 255)
                         : (enemy->IsAttacking()
                                ? GetColor(255, 60, 60)
                                : GetColor(255, 140, 60)));
            // 正面方向の線。盾の向きや攻撃方向の確認用。
            const float yaw = enemy->GetYaw();
            const VECTOR facing =
                VGet(-std::sin(yaw), 0.0f, -std::cos(yaw));
            DrawLine3D(ground,
                       VAdd(ground, VScale(facing,
                                           enemy->GetAttackHitRange())),
                       GetColor(255, 140, 60));
        }
    }

    // 敵弾の判定球（赤、反射後はシアン）。
    for (const EnemyProjectile& projectile : enemyProjectiles_) {
        drawSphere(projectile.position, kEnemyProjectileRadius,
                   projectile.isReflected ? GetColor(90, 220, 255)
                                          : GetColor(255, 80, 80));
    }
}

void SceneManager::DrawBattleHud() const
{
    const UiTuning& ui = tuningConfig_.GetValues().ui;
    const UiDraw::Layout layout = UiDraw::GetLayout();
    const float scale = layout.scale;
    const int margin = layout.Scale(22.0f);
    const int centerX = layout.screenWidth / 2;
    const int centerY = layout.screenHeight / 2;
    // 明滅や脈動は戦闘時間で刻み、描画側で状態を持たない。
    const float pulse =
        0.5f + 0.5f * std::sin(battleTimeSeconds_ * 6.0f);

    const float hitPointRate = player_->GetMaxHitPoints() > 0.0f
                                   ? std::clamp(player_->GetHitPoints() /
                                                    player_->GetMaxHitPoints(),
                                                0.0f, 1.0f)
                                   : 0.0f;

    // 画面端の効果。常時のビネットに、スローモーションと低HPの色を重ねる。
    UiDraw::DrawVignette(
        layout.screenWidth, layout.screenHeight, GetColor(10, 5, 4),
        std::clamp(static_cast<int>(95.0f * ui.vignetteStrength), 0, 255));
    if (player_->IsCoinSlowMotionActive()) {
        UiDraw::DrawVignette(layout.screenWidth, layout.screenHeight,
                             UiDraw::ColorCyanDim(), 60);
    }
    if (hitPointRate < kLowHitPointRate && !player_->IsDead()) {
        const float dangerRate =
            std::clamp((kLowHitPointRate - hitPointRate) / kLowHitPointRate,
                       0.0f, 1.0f);
        UiDraw::DrawVignette(
            layout.screenWidth, layout.screenHeight, UiDraw::ColorRed(),
            std::clamp(static_cast<int>((45.0f + 75.0f * pulse) *
                                         dangerRate *
                                         ui.lowHitPointEdgeStrength),
                       0, 255));
    }

    // 左上パネル：HPとコイン所持をまとめる。
    {
        const int panelWidth = layout.Scale(332.0f);
        const int panelHeight = layout.Scale(124.0f);
        const int panelX = margin;
        const int panelY = margin;
        const int innerX = panelX + layout.Scale(20.0f);
        const int innerWidth = panelWidth - layout.Scale(38.0f);
        const bool isLowHitPoints = hitPointRate < kLowHitPointRate;

        if (UiDraw::BeginElement(ui.hitPointBar, panelX, panelY)) {
        UiDraw::DrawSlantedPanel(
            panelX, panelY, panelWidth, panelHeight, layout.Scale(14.0f),
            UiDraw::ColorPanel(), 172,
            isLowHitPoints ? UiDraw::ColorRed() : UiDraw::ColorCyanDim(),
            isLowHitPoints ? 170 + static_cast<int>(85.0f * pulse) : 205);
        UiDraw::DrawSlantedQuad(panelX + layout.Scale(4.0f),
                                panelY + layout.Scale(7.0f), layout.Scale(5.0f),
                                panelHeight - layout.Scale(14.0f),
                                layout.Scale(4.0f), UiDraw::ColorCyan(), 230);

        UiDraw::DrawText(innerX, panelY + layout.Scale(8.0f), "HP",
                         UiDraw::ColorCyan(), UiDraw::FontRole::Caption, scale);
        UiDraw::DrawTextFormat(panelX + panelWidth - layout.Scale(18.0f),
                               panelY + layout.Scale(5.0f),
                               isLowHitPoints ? UiDraw::ColorRed()
                                              : UiDraw::ColorText(),
                               UiDraw::FontRole::Body, scale, 255,
                               UiDraw::TextAlign::Right, "%.0f / %.0f",
                               player_->GetHitPoints(),
                               player_->GetMaxHitPoints());
        UiDraw::DrawGauge(innerX, panelY + layout.Scale(30.0f), innerWidth,
                          layout.Scale(15.0f), hitPointRate,
                          isLowHitPoints ? UiDraw::ColorRed()
                                         : UiDraw::ColorCyan(),
                          250, 10);
        }
        UiDraw::EndElement();

        if (UiDraw::BeginElement(ui.coinStock, panelX, panelY)) {
        UiDraw::DrawText(innerX, panelY + layout.Scale(56.0f), "COIN",
                         UiDraw::ColorGold(), UiDraw::FontRole::Caption, scale);
        const int availableCoinCount = player_->GetAvailableCoinCount();
        for (int i = 0; i < player_->GetMaxCoinCount(); ++i) {
            const int coinCenterX =
                innerX + layout.Scale(62.0f) + i * layout.Scale(34.0f);
            const int coinCenterY = panelY + layout.Scale(94.0f);
            const bool isAvailable = i < availableCoinCount;
            const bool isRecharging = i == availableCoinCount;
            // ジャスト判定中は所持コインをわずかに膨らませ、撃つ合図に重ねる。
            const int coinRadius =
                layout.Scale(14.0f) +
                (isAvailable && player_->IsJustWindow()
                     ? static_cast<int>(2.0f * pulse * scale)
                     : 0);
            UiDraw::DrawCoinIcon(coinCenterX, coinCenterY, coinRadius,
                                 isAvailable, isRecharging,
                                 player_->GetCoinRechargeRate(), 255);
        }
        // 残数とリロード案内はコインアイコンの段より上へ置き、
        // 5枚並んでも重ならないようにする。
        UiDraw::DrawTextFormat(
            panelX + layout.Scale(188.0f),
            panelY + layout.Scale(56.0f),
            availableCoinCount >= player_->GetMaxCoinCount()
                ? UiDraw::ColorCyan()
                : UiDraw::ColorGold(),
            UiDraw::FontRole::Caption, scale, 230,
            UiDraw::TextAlign::Right, "%d / %d", availableCoinCount,
            player_->GetMaxCoinCount());
        {
            // コインリロード案内は今使っているデバイスのキーで出す。
            const OptionsTuning& options =
                tuningConfig_.GetValues().options;
            const KeyHint reloadHints[] = {
                {PadChoiceLabel(options.padCoinReload),
                 options.keyCoinReload.c_str(),
                 options.keyCoinReload.c_str(), "RELOAD"}};
            // キー画像の幅はデバイスで変わるため、右端をそろえて
            // 残数側へはみ出さない中心位置を求める。
            const char* reloadKey =
                lastInputDevice_ == 2
                    ? reloadHints[0].controllerKey
                    : reloadHints[0].keyboardKey;
            const int iconWidth = UiDraw::KeyIconDrawWidth(
                &tuningConfig_, lastInputDevice_, reloadKey,
                layout.Scale(30.0f));
            const int hintWidth =
                (iconWidth > 0 ? iconWidth : layout.Scale(31.0f)) +
                layout.Scale(8.0f) + layout.Scale(54.0f);
            DrawKeyHints(panelX + panelWidth - layout.Scale(16.0f) -
                             hintWidth / 2,
                         panelY + layout.Scale(48.0f),
                         lastInputDevice_, reloadHints, 1, layout,
                         &tuningConfig_);
        }
        if (availableCoinCount < player_->GetMaxCoinCount()) {
            // 次の1枚までの自動回復ゲージ。
            UiDraw::DrawGauge(innerX + layout.Scale(62.0f),
                              panelY + layout.Scale(112.0f),
                              layout.Scale(140.0f), layout.Scale(5.0f),
                              player_->GetCoinRechargeRate(),
                              UiDraw::ColorGold(), 220, 3);
        }
        }
        UiDraw::EndElement();
    }

    // コイン連打中の選択枚数：視界を塞がないよう画面下端に細い帯で
    // 小さく出す。構え・スロー中は狙いの邪魔になるため出さない
    // （WIPEOUT中はこのHUD自体が呼ばれない）。
    {
        const int pendingCount = player_->GetPendingCoinThrowCount();
        if (pendingCount > 0 && ui.showCoinThrowCount &&
            !player_->IsAiming() &&
            !player_->IsCoinSlowMotionActive()) {
            const float countScale =
                std::clamp(ui.coinThrowCountScale, 0.5f, 1.5f);
            const auto scaled = [&](float value) {
                return layout.Scale(value * countScale);
            };
            const int panelWidth = scaled(252.0f);
            const int panelHeight = scaled(40.0f);
            const int panelX = centerX - panelWidth / 2;
            // 開始直後の操作説明（下端中央）と重なる間だけ少し上げる。
            const int hintOffset =
                (!IsTutorialMode() &&
                 battleTimeSeconds_ < kControlHintSeconds)
                    ? layout.Scale(64.0f)
                    : 0;
            const int panelY = layout.screenHeight - scaled(58.0f) -
                               hintOffset;
            // 背景は薄く透かし、プレイ画面を隠さない。
            UiDraw::DrawSlantedPanel(
                panelX, panelY, panelWidth, panelHeight, scaled(8.0f),
                UiDraw::ColorPanel(), 82, UiDraw::ColorGold(), 120);
            UiDraw::DrawText(panelX + scaled(14.0f),
                             panelY + scaled(11.0f), "THROW",
                             UiDraw::ColorGold(),
                             UiDraw::FontRole::Caption,
                             scale * countScale);
            UiDraw::DrawTextFormat(
                panelX + panelWidth - scaled(14.0f),
                panelY + scaled(8.0f), UiDraw::ColorGold(),
                UiDraw::FontRole::Body, scale * countScale, 255,
                UiDraw::TextAlign::Right, "x%d", pendingCount);
            // 5枚分の枠を出し、選択済みを金色に点灯する。最後に
            // 増えた1枚は受付直後ほど少し大きくして、増えた瞬間が
            // 目に留まるようにする。
            const float timeRate =
                player_->GetPendingCoinThrowTimeRate();
            for (int i = 0; i < 5; ++i) {
                const int coinCenterX = panelX + scaled(
                    86.0f + static_cast<float>(i) * 26.0f);
                const int coinCenterY = panelY + scaled(18.0f);
                const bool isSelected = i < pendingCount;
                const bool isNewest = i == pendingCount - 1;
                const int coinRadius = scaled(
                    9.0f + (isNewest ? 2.5f * timeRate : 0.0f));
                UiDraw::DrawCoinIcon(coinCenterX, coinCenterY,
                                     coinRadius, isSelected, false,
                                     0.0f, isSelected ? 255 : 110);
            }
            // 受付終了までの残り時間。細いバーで減り切ると投げる合図。
            UiDraw::DrawGauge(panelX + scaled(14.0f),
                              panelY + panelHeight - scaled(7.0f),
                              panelWidth - scaled(28.0f), scaled(3.0f),
                              timeRate, UiDraw::ColorGold(), 200, 2);
        }
    }

    // コイン専用アクティブリロード：自機付近を想定し画面下中央へ出す。
    {
        bool isReloadSuccess = false;
        const bool isResultActive =
            player_->IsCoinReloadResultActive(isReloadSuccess);
        if (player_->IsCoinReloadActive() || isResultActive) {
            const CoinTuning& coinTuning =
                tuningConfig_.GetValues().coin;
            const int barWidth = layout.Scale(380.0f);
            const int barHeight = layout.Scale(18.0f);
            const int barX = centerX - barWidth / 2;
            const int barY = layout.screenHeight - layout.Scale(150.0f);
            UiDraw::DrawText(centerX - layout.Scale(70.0f),
                             barY - layout.Scale(26.0f),
                             isResultActive
                                 ? (isReloadSuccess ? "COIN RELOAD JUST!"
                                                    : "COIN RELOAD +1")
                                 : "COIN RELOAD",
                             isResultActive && isReloadSuccess
                                 ? UiDraw::ColorCyan()
                                 : UiDraw::ColorGold(),
                             UiDraw::FontRole::Caption, scale, 255,
                             UiDraw::TextAlign::Center);
            if (!isResultActive) {
                const OptionsTuning& options =
                    tuningConfig_.GetValues().options;
                const KeyHint reloadHints[] = {
                    {PadChoiceLabel(options.padCoinReload),
                     options.keyCoinReload.c_str(),
                     options.keyCoinReload.c_str(), "光る所で止める"}};
                DrawKeyHints(centerX + layout.Scale(120.0f),
                             barY - layout.Scale(32.0f),
                             lastInputDevice_, reloadHints, 1, layout,
                             &tuningConfig_);
            }
            UiDraw::DrawGauge(barX, barY, barWidth, barHeight, 0.0f,
                              UiDraw::ColorGold(), 240, 5);
            const float justCenter = std::clamp(
                coinTuning.activeReloadJustCenter, 0.0f, 1.0f);
            const float justHalfWidth = std::clamp(
                coinTuning.activeReloadJustHalfWidth, 0.01f, 0.5f);
            const int justX = barX + static_cast<int>(
                barWidth * std::clamp(justCenter - justHalfWidth, 0.0f, 1.0f));
            const int justWidth = std::max(
                layout.Scale(6.0f),
                static_cast<int>(barWidth * justHalfWidth * 2.0f));
            UiDraw::DrawSlantedQuad(justX, barY, justWidth, barHeight,
                                    layout.Scale(4.0f),
                                    UiDraw::ColorCyan(), 220);
            if (player_->IsCoinReloadActive()) {
                const int cursorX = barX + static_cast<int>(
                    barWidth * player_->GetCoinReloadBarPosition());
                UiDraw::DrawSlantedQuad(cursorX - layout.Scale(3.0f),
                                        barY - layout.Scale(4.0f),
                                        layout.Scale(6.0f),
                                        barHeight + layout.Scale(8.0f),
                                        layout.Scale(2.0f),
                                        UiDraw::ColorGold(), 255);
            }
        }
    }

    // 上中央パネル：ウェーブと残り敵数。
    {
        const int panelWidth = layout.Scale(252.0f);
        const int panelHeight = layout.Scale(64.0f);
        const int panelX = centerX - panelWidth / 2;
        const int panelY = margin;
        const bool isFinalWave =
            !IsTutorialMode() && currentWave_ >= WaveCount();

        if (UiDraw::BeginElement(ui.waveDisplay, panelX, panelY)) {
        UiDraw::DrawSlantedPanel(panelX, panelY, panelWidth, panelHeight,
                                 layout.Scale(12.0f), UiDraw::ColorPanel(), 165,
                                 UiDraw::ColorMagentaDim(), 200);
        if (IsTutorialMode()) {
            // 段階表示は出さない。チュートリアル中であることだけ示す。
            UiDraw::DrawText(centerX, panelY + layout.Scale(6.0f),
                             "TUTORIAL", UiDraw::ColorGold(),
                             UiDraw::FontRole::Heading, scale, 255,
                             UiDraw::TextAlign::Center);
        } else if (isFinalWave) {
            UiDraw::DrawText(centerX, panelY + layout.Scale(6.0f), "FINAL WAVE",
                             UiDraw::ColorGold(), UiDraw::FontRole::Heading,
                             scale, 255, UiDraw::TextAlign::Center);
        } else {
            UiDraw::DrawTextFormat(centerX, panelY + layout.Scale(6.0f),
                                   UiDraw::ColorCyan(),
                                   UiDraw::FontRole::Heading, scale, 255,
                                   UiDraw::TextAlign::Center, "WAVE %d / %d",
                                   currentWave_, WaveCount());
        }
        // ウェーブの進み具合はダイヤの点灯で示し、残り敵数を並べる。
        // チュートリアルでは段階表示を出さない。
        const int rowCenterY = panelY + layout.Scale(47.0f);
        const int pipStartX = centerX - layout.Scale(78.0f);
        for (int i = 0; !IsTutorialMode() && i < WaveCount(); ++i) {
            const bool isReached = i < currentWave_;
            UiDraw::DrawDiamond(pipStartX + i * layout.Scale(20.0f), rowCenterY,
                                layout.Scale(6.0f),
                                isReached ? (isFinalWave ? UiDraw::ColorGold()
                                                          : UiDraw::ColorCyan())
                                          : UiDraw::ColorMuted(),
                                isReached, 1.4f, isReached ? 255 : 130);
        }
        }
        UiDraw::EndElement();
        if (UiDraw::BeginElement(ui.enemyCount, panelX, panelY)) {
        UiDraw::DrawTextFormat(centerX + layout.Scale(82.0f),
                               panelY + layout.Scale(39.0f),
                               UiDraw::ColorMagenta(),
                               UiDraw::FontRole::Caption, scale, 255,
                               UiDraw::TextAlign::Right, "ENEMIES %d",
                               static_cast<int>(enemies_.size()));
        }
        UiDraw::EndElement();
    }

    // ラッシュモードの残り時間。残り30秒で赤く脈動させる。
    if (gameMode_ == GameMode::Rush) {
        const float remainingSeconds =
            std::max(0.0f, tuningConfig_.GetValues()
                               .title.rushTimeLimitSeconds -
                           battleTimeSeconds_);
        char remainingBuffer[32];
        FormatBattleTime(remainingBuffer, sizeof(remainingBuffer),
                         remainingSeconds);
        const bool isTimeWarning = remainingSeconds < 30.0f;
        UiDraw::DrawTextFormat(
            centerX, margin + layout.Scale(72.0f),
            isTimeWarning ? UiDraw::ColorRed() : UiDraw::ColorGold(),
            UiDraw::FontRole::Heading, scale,
            isTimeWarning ? 170 + static_cast<int>(85.0f * pulse) : 240,
            UiDraw::TextAlign::Center, "TIME %s", remainingBuffer);
    }

    // 右上パネル：スタイルランクと次ランクまでの進み具合。
    {
        const int panelWidth = layout.Scale(266.0f);
        const int panelHeight = layout.Scale(108.0f);
        const int panelX = layout.screenWidth - margin - panelWidth;
        const int panelY = margin;
        const int innerX = panelX + layout.Scale(18.0f);
        const int innerWidth = panelWidth - layout.Scale(36.0f);
        const float stylePoints = player_->GetStylePoints();
        const unsigned int rankColor = StyleRankColor(stylePoints);
        const char* nextRankLabel = nullptr;
        const float bandRate = StyleBandRate(stylePoints, &nextRankLabel);

        if (UiDraw::BeginElement(ui.styleRank, panelX, panelY)) {
        UiDraw::DrawSlantedPanel(panelX, panelY, panelWidth, panelHeight,
                                 layout.Scale(14.0f), UiDraw::ColorPanel(), 172,
                                 UiDraw::ColorMagentaDim(), 205);
        UiDraw::DrawSlantedQuad(
            panelX + panelWidth - layout.Scale(9.0f),
            panelY + layout.Scale(7.0f), layout.Scale(5.0f),
            panelHeight - layout.Scale(14.0f), layout.Scale(4.0f),
            UiDraw::ColorMagenta(), 230);

        UiDraw::DrawText(innerX, panelY + layout.Scale(8.0f), "STYLE",
                         UiDraw::ColorMagenta(), UiDraw::FontRole::Caption,
                         scale);
        UiDraw::DrawText(panelX + panelWidth - layout.Scale(20.0f),
                         panelY + layout.Scale(2.0f), player_->GetStyleRank(),
                         rankColor, UiDraw::FontRole::Display, scale, 255,
                         UiDraw::TextAlign::Right);
        UiDraw::DrawTextFormat(innerX, panelY + layout.Scale(32.0f),
                               UiDraw::ColorText(), UiDraw::FontRole::Body,
                               scale, 255, UiDraw::TextAlign::Left,
                               "%.0f PTS  SCORE x%.2f", stylePoints,
                               player_->GetStyleScoreMultiplier());
        UiDraw::DrawGauge(innerX, panelY + layout.Scale(62.0f), innerWidth,
                          layout.Scale(12.0f), bandRate, rankColor, 250, 5);
        if (nextRankLabel != nullptr) {
            UiDraw::DrawTextFormat(innerX, panelY + layout.Scale(82.0f),
                                   UiDraw::ColorMuted(),
                                   UiDraw::FontRole::Caption, scale, 230,
                                   UiDraw::TextAlign::Left, "NEXT RANK %s",
                                   nextRankLabel);
        } else {
            UiDraw::DrawText(innerX, panelY + layout.Scale(82.0f), "MAX RANK",
                             UiDraw::ColorGold(), UiDraw::FontRole::Caption,
                             scale, 240);
        }
        }
        UiDraw::EndElement();
    }

    // コンボはスタイルパネルの下へ、攻めが続いている間だけ出す。
    // 連続撃破中は同じパネルへ撃破数を重ね、勢いを見せる。
    // コイン撃破の直後は追加スコアも同じパネルへ出し、返しを見せる。
    int coinKillBonusScore = 0;
    const bool isCoinKillFeedback =
        player_->IsCoinKillFeedbackActive(coinKillBonusScore);
    if (player_->GetComboCount() >= 2 ||
        player_->GetKillChainCount() >= 2 || isCoinKillFeedback) {
        const int panelWidth = layout.Scale(182.0f);
        const int panelHeight = layout.Scale(
            (player_->GetKillChainCount() >= 2 ? 84.0f : 58.0f) +
            (isCoinKillFeedback ? 26.0f : 0.0f));
        const int panelX = layout.screenWidth - margin - panelWidth;
        const int panelY = margin + layout.Scale(120.0f);
        const unsigned int comboColor = player_->GetComboCount() >= 10
                                            ? UiDraw::ColorGold()
                                            : UiDraw::ColorMagenta();
        if (UiDraw::BeginElement(ui.combo, panelX, panelY)) {
        UiDraw::DrawSlantedPanel(panelX, panelY, panelWidth, panelHeight,
                                 layout.Scale(12.0f), UiDraw::ColorPanel(), 165,
                                 comboColor, 210);
        UiDraw::DrawTextFormat(panelX + layout.Scale(16.0f),
                               panelY + layout.Scale(8.0f), comboColor,
                               UiDraw::FontRole::Display, scale, 255,
                               UiDraw::TextAlign::Left, "%d",
                               player_->GetComboCount());
        UiDraw::DrawText(panelX + panelWidth - layout.Scale(14.0f),
                         panelY + layout.Scale(30.0f), "COMBO",
                         UiDraw::ColorMuted(), UiDraw::FontRole::Caption, scale,
                         240, UiDraw::TextAlign::Right);
        if (player_->GetKillChainCount() >= 2) {
            UiDraw::DrawTextFormat(
                panelX + layout.Scale(16.0f),
                panelY + layout.Scale(56.0f), UiDraw::ColorGold(),
                UiDraw::FontRole::Body, scale, 255,
                UiDraw::TextAlign::Left, "%d KILL CHAIN  +%d",
                player_->GetKillChainCount(),
                (player_->GetKillChainCount() - 1) * 250);
        }
        if (isCoinKillFeedback) {
            UiDraw::DrawTextFormat(
                panelX + layout.Scale(16.0f),
                panelY + layout.Scale(
                             player_->GetKillChainCount() >= 2 ? 82.0f
                                                                : 56.0f),
                UiDraw::ColorGold(), UiDraw::FontRole::Body, scale, 255,
                UiDraw::TextAlign::Left, "COIN KILL  +%d",
                coinKillBonusScore);
        }
        }
        UiDraw::EndElement();
    }

    // 空中コインのマーカー。構えていなくても位置が分かるように出す。
    player_->DrawCoinMarkers();

    // レティクル。拡散を画面上の開きへ変換し、対象と弾薬状態で色を変える。
    {
        const bool isJustWindow = player_->IsJustWindow();
        const bool isReloading = player_->IsReloading();
        const bool isEmpty = player_->GetMagazineAmmo() <= 0;
        const unsigned int crosshairColor =
            isJustWindow ? UiDraw::ColorCyan()
            : player_->GetReticleTarget() ==
                      Player::ReticleTarget::Coin
                  ? UiDraw::ColorGold()
            : player_->GetReticleTarget() ==
                      Player::ReticleTarget::Enemy
                  ? UiDraw::ColorRed()
            : isReloading || isEmpty ? UiDraw::ColorMagentaDim()
            : player_->HasReflectCandidate() ? UiDraw::ColorGold()
            : lockOnTarget_ != nullptr ? UiDraw::ColorMagenta()
                                       : UiDraw::ColorText();
        const float spreadRadians =
            player_->GetReticleSpreadDegrees() * DX_PI_F / 180.0f;
        const float fieldOfView = std::max(0.1f, camera_->GetFieldOfView());
        const float spreadPixels =
            std::tan(spreadRadians) *
            static_cast<float>(layout.screenHeight) * 0.5f /
            std::tan(fieldOfView * 0.5f);
        const int gap = std::clamp(
            layout.Scale(7.0f) + static_cast<int>(spreadPixels),
            layout.Scale(7.0f), layout.Scale(92.0f));
        // レティクルは構えたときだけ表示する。ロックオン表示は
        // 敵HUD側で別に出るため、ここでは出さない。
        const float aimBlend = player_->GetAimBlend();
        const int reticleAlpha = static_cast<int>(
            245.0f * std::clamp(aimBlend * 1.6f, 0.0f, 1.0f));
        if (aimBlend > 0.05f &&
            UiDraw::BeginElement(ui.crosshair, centerX, centerY)) {
            UiDraw::DrawCrosshair(centerX, centerY, gap, layout.Scale(15.0f),
                                  crosshairColor,
                                  std::max(1.8f, 2.4f * scale),
                                  reticleAlpha);
            if (isReloading) {
                const int barWidth = layout.Scale(92.0f);
                const int barX = centerX - barWidth / 2;
                const int barY = centerY + gap + layout.Scale(24.0f);
                UiDraw::DrawGauge(barX, barY, barWidth, layout.Scale(5.0f),
                                player_->GetReloadRate(),
                                UiDraw::ColorGold(), 235);
                UiDraw::DrawText(centerX, barY + layout.Scale(9.0f),
                                 "RELOADING", UiDraw::ColorGold(),
                                 UiDraw::FontRole::Caption, scale, 240,
                                 UiDraw::TextAlign::Center);
            } else if (isEmpty) {
                UiDraw::DrawText(centerX,
                                 centerY + gap + layout.Scale(24.0f),
                                 "RELOAD  R", UiDraw::ColorRed(),
                                 UiDraw::FontRole::Caption, scale, 245,
                                 UiDraw::TextAlign::Center);
            }
        }
        UiDraw::EndElement();

        // 残弾。予備弾は無限のため、マガジン内だけを大きく出す。
        const int ammoPanelWidth = layout.Scale(176.0f);
        const int ammoPanelHeight = layout.Scale(62.0f);
        const int ammoPanelX = layout.screenWidth - margin - ammoPanelWidth;
        const int ammoPanelY =
            layout.screenHeight - margin - ammoPanelHeight;
        const unsigned int ammoColor =
            isEmpty ? UiDraw::ColorRed()
            : player_->GetMagazineAmmo() <=
                      std::max(1, player_->GetMagazineCapacity() / 4)
                  ? UiDraw::ColorGold()
                                              : UiDraw::ColorText();
        UiDraw::DrawSlantedPanel(ammoPanelX, ammoPanelY, ammoPanelWidth,
                                 ammoPanelHeight, layout.Scale(10.0f),
                                 UiDraw::ColorPanel(), 165, ammoColor, 210);
        UiDraw::DrawTextFormat(
            ammoPanelX + ammoPanelWidth - layout.Scale(16.0f),
            ammoPanelY + layout.Scale(6.0f), ammoColor,
            UiDraw::FontRole::Display, scale, 255, UiDraw::TextAlign::Right,
            "%d", player_->GetMagazineAmmo());
        UiDraw::DrawTextFormat(
            ammoPanelX + layout.Scale(14.0f),
            ammoPanelY + layout.Scale(12.0f), UiDraw::ColorMuted(),
            UiDraw::FontRole::Caption, scale, 235, UiDraw::TextAlign::Left,
            "AMMO / %d INF", player_->GetMagazineCapacity());
        if (UiDraw::BeginElement(ui.justDisplay, centerX, centerY)) {
        if (isJustWindow) {
            // 頂点付近の合図。照準を囲うダイヤと短い表示で知らせる。
            UiDraw::DrawDiamond(
                centerX, centerY,
                layout.Scale(34.0f) + static_cast<int>(4.0f * pulse * scale),
                UiDraw::ColorCyan(), false, std::max(1.6f, 2.0f * scale),
                200);
            UiDraw::DrawText(centerX, centerY - layout.Scale(66.0f),
                             "JUST WINDOW", UiDraw::ColorCyan(),
                             UiDraw::FontRole::Caption, scale, 255,
                             UiDraw::TextAlign::Center);
        } else if (player_->IsJustFeedbackActive()) {
            // ジャスト成功の表示。短時間だけ大きく出す。
            const int bannerWidth = layout.Scale(224.0f);
            const int bannerHeight = layout.Scale(56.0f);
            const int bannerX = centerX - bannerWidth / 2;
            const int bannerY = centerY - layout.Scale(126.0f);
            UiDraw::DrawSlantedPanel(bannerX, bannerY, bannerWidth,
                                     bannerHeight, layout.Scale(12.0f),
                                     UiDraw::ColorPanel(), 155,
                                     UiDraw::ColorGold(), 235);
            UiDraw::DrawText(centerX, bannerY + layout.Scale(7.0f), "JUST!",
                             UiDraw::ColorGold(), UiDraw::FontRole::Display,
                             scale, 255, UiDraw::TextAlign::Center);
        }
        }
        UiDraw::EndElement();
        if (lockOnTarget_ != nullptr) {
            const int labelY = centerY + layout.Scale(44.0f);
            const int labelHalfWidth =
                UiDraw::TextWidth("LOCK ON", UiDraw::FontRole::Caption, scale) /
                2;
            UiDraw::DrawText(centerX, labelY, "LOCK ON", UiDraw::ColorGold(),
                             UiDraw::FontRole::Caption, scale, 240,
                             UiDraw::TextAlign::Center);
            UiDraw::DrawDiamond(centerX - labelHalfWidth - layout.Scale(14.0f),
                                labelY + layout.Scale(7.0f), layout.Scale(5.0f),
                                UiDraw::ColorGold(), true, 1.4f, 230);
            UiDraw::DrawDiamond(centerX + labelHalfWidth + layout.Scale(14.0f),
                                labelY + layout.Scale(7.0f), layout.Scale(5.0f),
                                UiDraw::ColorGold(), true, 1.4f, 230);
        }
    }

    // ウェーブ開始のバナー。出入りで濃さを変え、戦闘の邪魔をしない。
    if (waveBannerTimer_ > 0.0f) {
        const float elapsedSeconds = kWaveBannerSeconds - waveBannerTimer_;
        const float fadeRate =
            std::clamp(std::min(elapsedSeconds / 0.25f, waveBannerTimer_ / 0.5f),
                       0.0f, 1.0f);
        const int alpha = static_cast<int>(255.0f * fadeRate);
        const int bannerWidth = layout.Scale(560.0f);
        const int bannerHeight = layout.Scale(98.0f);
        // 登場時は少し右から滑り込ませ、出現に勢いを付ける。
        const int bannerX = centerX - bannerWidth / 2 +
                            static_cast<int>((1.0f - fadeRate) *
                                             static_cast<float>(layout.Scale(36.0f)));
        const int bannerY = centerY - layout.Scale(198.0f);
        const bool isFinalWave = currentWave_ >= WaveCount();

        if (UiDraw::BeginElement(ui.waveBanner, bannerX, bannerY)) {
        UiDraw::DrawSlantedPanel(bannerX, bannerY, bannerWidth, bannerHeight,
                                 layout.Scale(18.0f), UiDraw::ColorPanel(),
                                 alpha * 3 / 5,
                                 isFinalWave ? UiDraw::ColorGold()
                                             : UiDraw::ColorCyan(),
                                 alpha);
        UiDraw::DrawSlantedQuad(bannerX + layout.Scale(60.0f), bannerY,
                                bannerWidth - layout.Scale(120.0f),
                                layout.Scale(3.0f), layout.Scale(3.0f),
                                UiDraw::ColorMagenta(), alpha);
        if (isFinalWave) {
            UiDraw::DrawText(centerX, bannerY + layout.Scale(14.0f),
                             "FINAL WAVE", UiDraw::ColorGold(),
                             UiDraw::FontRole::Display, scale, alpha,
                             UiDraw::TextAlign::Center);
        } else {
            UiDraw::DrawTextFormat(centerX, bannerY + layout.Scale(14.0f),
                                   UiDraw::ColorCyan(),
                                   UiDraw::FontRole::Display, scale, alpha,
                                   UiDraw::TextAlign::Center, "WAVE %d",
                                   currentWave_);
        }
        UiDraw::DrawText(centerX, bannerY + layout.Scale(62.0f),
                         currentWave_ == 1 ? "M E L E E   U N I T S   I N C O M I N G"
                         : currentWave_ == 2
                             ? "S H O O T E R S   D E T E C T E D"
                         : gameMode_ == GameMode::Rush && currentWave_ >= 4
                             ? "R U S H   I S   A C C E L E R A T I N G"
                             : "H E A V Y   U N I T   D E T E C T E D",
                         UiDraw::ColorMagenta(), UiDraw::FontRole::Caption,
                         scale, alpha, UiDraw::TextAlign::Center);
        }
        UiDraw::EndElement();
    }

    // 操作説明は開始直後だけ小さく出し、慣れた頃には消す。
    // チュートリアルではステップ案内がその役割を持つ。
    if (!IsTutorialMode() && battleTimeSeconds_ < kControlHintSeconds) {
        const float fadeRate = std::clamp(
            std::min(battleTimeSeconds_ / 0.5f,
                     (kControlHintSeconds - battleTimeSeconds_) / 1.5f),
            0.0f, 1.0f);
        const int alpha = static_cast<int>(225.0f * fadeRate);
        const int panelWidth = layout.Scale(780.0f);
        const int panelHeight = layout.Scale(56.0f);
        const int panelX = centerX - panelWidth / 2;
        const int panelY = layout.screenHeight - margin - panelHeight;
        if (UiDraw::BeginElement(ui.controlHint, panelX, panelY)) {
        UiDraw::DrawSlantedPanel(panelX, panelY, panelWidth, panelHeight,
                                 layout.Scale(12.0f), UiDraw::ColorPanel(),
                                 alpha * 2 / 3, UiDraw::ColorCyanDim(), alpha);
        UiDraw::DrawText(centerX, panelY + layout.Scale(8.0f),
                         "L1連打：空中コイン ＞ L2長押しでスロー ＞ 頂点でR2射撃：ジャスト連鎖",
                         UiDraw::ColorGold(), UiDraw::FontRole::Caption, scale,
                         alpha, UiDraw::TextAlign::Center);
        UiDraw::DrawText(centerX, panelY + layout.Scale(30.0f),
                         "L1長押し：置きコイン（撃つと起爆）　構えてL1：弱点マーク　R1：コインリロード",
                         UiDraw::ColorMuted(), UiDraw::FontRole::Caption, scale,
                         alpha, UiDraw::TextAlign::Center);
        }
        UiDraw::EndElement();
    }

    // 英語ボイスの日本語字幕。画面下中央に小さく、話者で色分けする。
    // DrawBattleHud自体がWIPEOUT中は呼ばれないため、演出中は出ない。
    if (const char* subtitle = audioManager_.GetSubtitleText()) {
        const VoiceTuning& voice = tuningConfig_.GetValues().voice;
        const VoiceSpeaker speaker = audioManager_.GetSubtitleSpeaker();
        const bool isBoss = speaker == VoiceSpeaker::Boss;
        const float subtitleScale =
            scale * std::clamp(voice.subtitleScale, 0.3f, 3.0f) *
            (isBoss ? 1.35f : 1.0f);
        const unsigned int subtitleColor =
            speaker == VoiceSpeaker::Player ? UiDraw::ColorCyan()
                                            : UiDraw::ColorMagenta();
        const int textWidth = UiDraw::TextWidth(
            subtitle, UiDraw::FontRole::Body, subtitleScale);
        const int panelWidth = textWidth + layout.Scale(36.0f);
        const int panelHeight = layout.Scale(isBoss ? 40.0f : 32.0f);
        const int panelX = centerX - panelWidth / 2;
        const int panelY = layout.screenHeight - layout.Scale(64.0f) -
                           panelHeight +
                           layout.Scale(voice.subtitleOffsetY);
        UiDraw::DrawSlantedPanel(panelX, panelY, panelWidth, panelHeight,
                                 layout.Scale(8.0f), UiDraw::ColorPanel(),
                                 165, subtitleColor, 200);
        UiDraw::DrawText(centerX, panelY + layout.Scale(isBoss ? 8.0f : 6.0f),
                         subtitle, subtitleColor, UiDraw::FontRole::Body,
                         subtitleScale, 255, UiDraw::TextAlign::Center);
    }

    if (IsTutorialMode()) {
        DrawTutorialGuide();
    }

#ifdef _DEBUG
    // FPSとデバッグ数値はDebugビルドだけ。Releaseでは設定が有効でも出さない。
    if (tuningConfig_.GetValues().gameplay.showFps) {
        UiDraw::DrawTextFormat(layout.screenWidth - margin, margin,
                               UiDraw::ColorCyan(),
                               UiDraw::FontRole::Caption, scale, 230,
                               UiDraw::TextAlign::Right, "FPS %.0f",
                               smoothedFrameRate_);
    }
    if (tuningConfig_.GetValues().gameplay.showDebugHud) {
        const int panelWidth = layout.Scale(258.0f);
        const int panelHeight = layout.Scale(124.0f);
        const int panelX = margin;
        const int panelY = layout.screenHeight - margin - panelHeight;
        const int textX = panelX + layout.Scale(14.0f);
        const int lineHeight = layout.Scale(17.0f);
        int textY = panelY + layout.Scale(8.0f);

        UiDraw::DrawSlantedPanel(panelX, panelY, panelWidth, panelHeight,
                                 layout.Scale(10.0f), UiDraw::ColorPanel(), 190,
                                 UiDraw::ColorMagenta(), 220);
        UiDraw::DrawText(textX, textY, "DEBUG", UiDraw::ColorMagenta(),
                         UiDraw::FontRole::Caption, scale);
        textY += lineHeight;
        UiDraw::DrawTextFormat(textX, textY, UiDraw::ColorText(),
                               UiDraw::FontRole::Caption, scale, 255,
                               UiDraw::TextAlign::Left, "FPS %.0f   TIME %.1f",
                               smoothedFrameRate_, battleTimeSeconds_);
        textY += lineHeight;
        UiDraw::DrawTextFormat(textX, textY, UiDraw::ColorText(),
                               UiDraw::FontRole::Caption, scale, 255,
                               UiDraw::TextAlign::Left,
                               "WAVE %d/%d   ENEMIES %d", currentWave_,
                               WaveCount(), static_cast<int>(enemies_.size()));
        textY += lineHeight;
        UiDraw::DrawTextFormat(textX, textY, UiDraw::ColorText(),
                               UiDraw::FontRole::Caption, scale, 255,
                               UiDraw::TextAlign::Left,
                               "HP %.0f   COIN %d   COMBO %d",
                               player_->GetHitPoints(),
                               player_->GetAvailableCoinCount(),
                               player_->GetComboCount());
        textY += lineHeight;
        if (lockOnTarget_ != nullptr) {
            UiDraw::DrawTextFormat(textX, textY, UiDraw::ColorGold(),
                                   UiDraw::FontRole::Caption, scale, 255,
                                   UiDraw::TextAlign::Left,
                                   "LOCK HP %.0f   WEAK %.0f",
                                   lockOnTarget_->GetHitPoints(),
                                   lockOnTarget_->GetWeakGauge());
        } else {
            UiDraw::DrawText(textX, textY, "LOCK -", UiDraw::ColorMuted(),
                             UiDraw::FontRole::Caption, scale);
        }
        textY += lineHeight;
        const VECTOR playerPosition = player_->GetPosition();
        UiDraw::DrawTextFormat(textX, textY, UiDraw::ColorMuted(),
                               UiDraw::FontRole::Caption, scale, 255,
                               UiDraw::TextAlign::Left, "POS %.1f %.1f %.1f",
                               playerPosition.x, playerPosition.y,
                               playerPosition.z);
    }
#endif
}

void SceneManager::DrawResult() const
{
    // リザルトUIはポストプロセスの後に描く。
    const_cast<ShaderManager&>(shaderManager_).CompositeWorld();
    const UiDraw::Layout layout = UiDraw::GetLayout();
    const float scale = layout.scale;
    const int centerX = layout.screenWidth / 2;
    const int centerY = layout.screenHeight / 2;
    const unsigned int accentColor =
        isResultClear_ ? UiDraw::ColorCyan() : UiDraw::ColorMagenta();
    // WIPEOUT演出から自然につながるよう、項目を順に出す。
    const float reveal = resultRevealTimer_;
    const auto revealAlpha = [reveal](float startSeconds) {
        return std::clamp(
            static_cast<int>(255.0f *
                             WipeoutSmooth(startSeconds,
                                           startSeconds + 0.25f, reveal)),
            0, 255);
    };
    const auto slideOffset = [layout](int alpha) {
        return static_cast<int>(
            (1.0f - static_cast<float>(alpha) / 255.0f) *
            static_cast<float>(layout.Scale(22.0f)));
    };

    // 背景は暗い青灰色に落とし、結果パネルだけが浮くようにする。
    DrawBox(0, 0, layout.screenWidth, layout.screenHeight, GetColor(12, 6, 5),
            TRUE);
    UiDraw::DrawVignette(layout.screenWidth, layout.screenHeight,
                         UiDraw::ColorShadow(), 120);
    UiDraw::DrawVignette(layout.screenWidth, layout.screenHeight, accentColor,
                         34);

    const int panelWidth = layout.Scale(1160.0f);
    const int panelHeight = layout.Scale(604.0f);
    const int panelX = centerX - panelWidth / 2;
    const int panelY = centerY - panelHeight / 2;

    if (!UiDraw::BeginElement(tuningConfig_.GetValues().ui.result, panelX,
                              panelY)) {
        UiDraw::EndElement();
        return;
    }
    // 背後に大きな薄いパネルをずらして重ね、奥行きを付ける。
    UiDraw::DrawSlantedPanel(panelX - layout.Scale(16.0f),
                             panelY + layout.Scale(16.0f), panelWidth,
                             panelHeight, layout.Scale(26.0f),
                             UiDraw::ColorPanelLight(), 70,
                             UiDraw::ColorCyanDim(), 90);
    UiDraw::DrawSlantedPanel(panelX, panelY, panelWidth, panelHeight,
                             layout.Scale(24.0f), UiDraw::ColorPanel(), 228,
                             accentColor, 235);
    UiDraw::DrawSlantedQuad(panelX + layout.Scale(70.0f), panelY,
                            panelWidth - layout.Scale(140.0f),
                            layout.Scale(4.0f), layout.Scale(4.0f),
                            UiDraw::ColorMagenta(), 230);

    UiDraw::DrawText(centerX, panelY + layout.Scale(24.0f),
                     IsTutorialMode() && isResultClear_
                         ? "TUTORIAL CLEAR"
                         : isResultClear_ ? "MISSION CLEAR" : "GAME OVER",
                     isResultClear_ ? UiDraw::ColorCyan()
                                    : UiDraw::ColorMagenta(),
                     UiDraw::FontRole::Hero, scale, revealAlpha(0.0f),
                     UiDraw::TextAlign::Center);
    UiDraw::DrawText(centerX, panelY + layout.Scale(94.0f),
                     IsTutorialMode()
                         ? "T U T O R I A L   C O M P L E T E"
                         : isResultClear_
                               ? "A L L   W A V E S   C L E A R E D"
                               : isTimeUp_ ? "T I M E   U P"
                                           : "S I G N A L   L O S T",
                     UiDraw::ColorMuted(), UiDraw::FontRole::Caption, scale,
                     revealAlpha(0.08f) * 240 / 255,
                     UiDraw::TextAlign::Center);

    // 左列: プレイヤー画像と戦績の内訳。
    const int leftX = panelX + layout.Scale(36.0f);
    const int leftWidth = layout.Scale(336.0f);
    const int playerAlpha = revealAlpha(0.15f);
    if (playerAlpha > 0) {
        const int cardY = panelY + layout.Scale(132.0f);
        const int cardHeight = layout.Scale(148.0f);
        const int slideX = -slideOffset(playerAlpha);
        UiDraw::DrawSlantedPanel(leftX + slideX, cardY, leftWidth,
                                 cardHeight, layout.Scale(14.0f),
                                 UiDraw::ColorPanelLight(),
                                 playerAlpha * 200 / 255, accentColor,
                                 playerAlpha);
        const int imageX = leftX + slideX + layout.Scale(8.0f);
        const int imageY = cardY + layout.Scale(8.0f);
        const int imageWidth = leftWidth - layout.Scale(16.0f);
        const int imageHeight = cardHeight - layout.Scale(44.0f);
        if (!UiDraw::DrawResultImage(&tuningConfig_, "player", imageX,
                                     imageY, imageWidth, imageHeight,
                                     playerAlpha)) {
            // 未設定時は斜めの帯と文字のプレースホルダにする。
            UiDraw::DrawSlantedQuad(imageX, imageY, imageWidth, imageHeight,
                                    layout.Scale(18.0f),
                                    UiDraw::ColorPanel(),
                                    playerAlpha * 220 / 255);
            UiDraw::DrawText(imageX + imageWidth / 2,
                             imageY + imageHeight / 2 - layout.Scale(14.0f),
                             "PLAYER", UiDraw::ColorMuted(),
                             UiDraw::FontRole::Heading, scale, playerAlpha,
                             UiDraw::TextAlign::Center);
        }
        UiDraw::DrawText(leftX + slideX + layout.Scale(14.0f),
                         cardY + cardHeight - layout.Scale(32.0f),
                         IsTutorialMode() ? "TUTORIAL"
                         : gameMode_ == GameMode::Rush ? "RUSH MODE"
                                                       : "NORMAL MODE",
                         gameMode_ == GameMode::Rush
                             ? GetColor(255, 120, 110)
                             : UiDraw::ColorGold(),
                         UiDraw::FontRole::Caption, scale, playerAlpha);
        char timeBuffer[32];
        FormatBattleTime(timeBuffer, sizeof(timeBuffer),
                         battleTimeSeconds_);
        UiDraw::DrawTextFormat(leftX + slideX + leftWidth -
                                   layout.Scale(14.0f),
                               cardY + cardHeight - layout.Scale(34.0f),
                               UiDraw::ColorText(),
                               UiDraw::FontRole::Heading, scale, playerAlpha,
                               UiDraw::TextAlign::Right, "%s", timeBuffer);
    }

    const int labelX = leftX + layout.Scale(6.0f);
    const int valueX = leftX + leftWidth - layout.Scale(6.0f);
    int rowY = panelY + layout.Scale(298.0f);
    int statRowIndex = 0;
    const auto drawStatRow = [&](const char* label, const char* value) {
        const int alpha =
            revealAlpha(0.35f + static_cast<float>(statRowIndex) * 0.14f);
        ++statRowIndex;
        if (alpha > 0) {
            const int slideX = -slideOffset(alpha);
            UiDraw::DrawText(labelX + slideX, rowY + layout.Scale(5.0f),
                             label, UiDraw::ColorMuted(),
                             UiDraw::FontRole::Caption, scale, alpha);
            UiDraw::DrawText(valueX + slideX, rowY, value,
                             UiDraw::ColorText(),
                             UiDraw::FontRole::Heading, scale, alpha,
                             UiDraw::TextAlign::Right);
            UiDraw::DrawSlantedQuad(labelX + slideX,
                                    rowY + layout.Scale(32.0f),
                                    valueX - labelX, layout.Scale(2.0f),
                                    layout.Scale(2.0f),
                                    UiDraw::ColorCyanDim(),
                                    alpha * 110 / 255);
        }
        rowY += layout.Scale(40.0f);
    };
    char valueBuffer[64];
    std::snprintf(valueBuffer, sizeof(valueBuffer), "%d",
                  player_->GetJustCount());
    drawStatRow("JUST / ジャスト", valueBuffer);
    std::snprintf(valueBuffer, sizeof(valueBuffer), "%d",
                  player_->GetMaxComboCount());
    drawStatRow("MAX CHAIN / 最大連鎖", valueBuffer);
    std::snprintf(valueBuffer, sizeof(valueBuffer), "%d / %d",
                  defeatedCount_, TotalEnemyCount());
    drawStatRow("DEFEATED / 撃破数", valueBuffer);
    std::snprintf(valueBuffer, sizeof(valueBuffer), "%d / %d", currentWave_,
                  WaveCount());
    drawStatRow("WAVE / ウェーブ", valueBuffer);

    // 左列の下段は合計スコアとハイスコアの箱にする。
    const int scoreAlpha = revealAlpha(0.95f);
    if (scoreAlpha > 0) {
        const int boxY = panelY + layout.Scale(466.0f);
        const int boxWidth = (leftWidth - layout.Scale(12.0f)) / 2;
        const int boxHeight = layout.Scale(76.0f);
        const auto drawScoreBox = [&](int boxX, const char* label,
                                      const char* value,
                                      unsigned int color) {
            UiDraw::DrawSlantedPanel(boxX, boxY, boxWidth, boxHeight,
                                     layout.Scale(10.0f),
                                     UiDraw::ColorPanelLight(),
                                     scoreAlpha * 210 / 255, color,
                                     scoreAlpha);
            UiDraw::DrawText(boxX + boxWidth / 2,
                             boxY + layout.Scale(10.0f), label, color,
                             UiDraw::FontRole::Caption, scale, scoreAlpha,
                             UiDraw::TextAlign::Center);
            UiDraw::DrawText(boxX + boxWidth / 2,
                             boxY + layout.Scale(34.0f), value,
                             UiDraw::ColorText(),
                             UiDraw::FontRole::Heading, scale, scoreAlpha,
                             UiDraw::TextAlign::Center);
        };
        std::snprintf(valueBuffer, sizeof(valueBuffer), "%d",
                      CurrentScore());
        drawScoreBox(leftX, "SCORE / 合計", valueBuffer,
                     UiDraw::ColorGold());
        const int highScore =
            gameMode_ == GameMode::Rush ? rushHighScore_ : normalHighScore_;
        if (IsTutorialMode()) {
            // チュートリアルのスコアは保存しないため、記録欄は空にする。
            std::snprintf(valueBuffer, sizeof(valueBuffer), "----");
        } else {
            std::snprintf(valueBuffer, sizeof(valueBuffer), "%d%s",
                          highScore, isNewHighScore_ ? " NEW!" : "");
        }
        drawScoreBox(leftX + boxWidth + layout.Scale(12.0f),
                     "HIGH SCORE", valueBuffer, UiDraw::ColorCyan());
    }

    // 中央は到達スタイルランクを立体文字で大きく見せる。
    // 色はWIPEOUT文字色を主役にし、ランク色を少し混ぜる。
    const float maxStylePoints = player_->GetMaxStylePoints();
    const char* rankLabel = StyleRankLabel(maxStylePoints);
    const TuningColor& wipeoutColor =
        tuningConfig_.GetValues().shader.wipeoutTextColor;
    const TuningColor& wipeoutOutline =
        tuningConfig_.GetValues().shader.wipeoutOutlineColor;
    struct RankRgb {
        int red;
        int green;
        int blue;
    };
    const RankRgb rankRgb = maxStylePoints >= 1200.0f
                                ? RankRgb{255, 205, 70}
                                : maxStylePoints >= 700.0f
                                      ? RankRgb{255, 120, 90}
                                      : maxStylePoints >= 150.0f
                                            ? RankRgb{0, 215, 190}
                                            : RankRgb{190, 170, 155};
    const auto mixColor = [](int a, int b, float rate) {
        return static_cast<int>(a + (b - a) * rate + 0.5f);
    };
    const unsigned int rankFrontColor = GetColor(
        mixColor(wipeoutColor.red, rankRgb.red, 0.35f),
        mixColor(wipeoutColor.green, rankRgb.green, 0.35f),
        mixColor(wipeoutColor.blue, rankRgb.blue, 0.35f));
    const unsigned int rankSideColor = GetColor(
        mixColor(wipeoutOutline.red, rankRgb.red, 0.25f),
        mixColor(wipeoutOutline.green, rankRgb.green, 0.25f),
        mixColor(wipeoutOutline.blue, rankRgb.blue, 0.25f));
    const int rankCenterX = centerX;
    const int rankCenterY = panelY + layout.Scale(322.0f);
    const int rankAlpha = revealAlpha(1.15f);
    if (rankAlpha > 0) {
        // 登場は短く: 斜めから正面へ戻り、わずかにつぶれて収まる。
        // 待機中はゆっくりした横揺れと浮遊だけに留める。
        const float enterRate =
            WipeoutSmooth(1.15f, 1.75f, reveal);
        const float elapsedSeconds =
            static_cast<float>(GetNowCount()) * 0.001f;
        const float idleRate = WipeoutSmooth(1.75f, 2.05f, reveal);
        const float rotationY =
            (1.0f - enterRate) * -0.85f +
            std::sin(elapsedSeconds * 0.9f) * 0.07f * idleRate;
        const float squashY =
            0.88f + 0.16f * enterRate -
            0.04f * WipeoutSmooth(1.55f, 1.85f, reveal);
        const int floatOffsetY = static_cast<int>(
            std::sin(elapsedSeconds * 1.3f) *
            static_cast<float>(layout.Scale(4.0f)) * idleRate);
        UiDraw::DrawDiamond(rankCenterX, rankCenterY + floatOffsetY,
                            layout.Scale(196.0f), rankFrontColor, false,
                            std::max(2.0f, 3.0f * scale),
                            rankAlpha * 150 / 255);
        UiDraw::DrawDiamond(rankCenterX, rankCenterY + floatOffsetY,
                            layout.Scale(176.0f), UiDraw::ColorCyanDim(),
                            false, std::max(1.2f, 1.6f * scale),
                            rankAlpha * 110 / 255);
        UiDraw::DrawRankGlyph3D(rankLabel[0], rankCenterX,
                                rankCenterY + floatOffsetY,
                                layout.Scale(300.0f), rankFrontColor,
                                rankSideColor, rankAlpha, rotationY,
                                squashY);
        UiDraw::DrawText(rankCenterX, panelY + layout.Scale(512.0f),
                         "STYLE RANK", UiDraw::ColorMuted(),
                         UiDraw::FontRole::Caption, scale,
                         rankAlpha * 240 / 255, UiDraw::TextAlign::Center);
        UiDraw::DrawTextFormat(rankCenterX, panelY + layout.Scale(536.0f),
                               UiDraw::ColorText(),
                               UiDraw::FontRole::Body, scale, rankAlpha,
                               UiDraw::TextAlign::Center, "%.0f PTS",
                               maxStylePoints);
    }

    // 右列: 倒した敵の種類と数。画像は種類ごとに設定できる。
    const int rightWidth = layout.Scale(336.0f);
    const int rightX = panelX + panelWidth - layout.Scale(36.0f) - rightWidth;
    const int enemyAlpha = revealAlpha(0.30f);
    if (enemyAlpha > 0) {
        UiDraw::DrawText(rightX + rightWidth / 2,
                         panelY + layout.Scale(132.0f), "撃破した敵",
                         UiDraw::ColorText(), UiDraw::FontRole::Heading,
                         scale, enemyAlpha, UiDraw::TextAlign::Center);
    }
    struct EnemyResultRow {
        const char* imageId;
        const char* label;
    };
    const EnemyResultRow enemyRows[] = {
        {"melee", "近接型"},   {"shooter", "射撃型"},
        {"heavy", "大型"},     {"shield", "盾持ち"},
        {"boss", "ボス"},
    };
    int enemyRowY = panelY + layout.Scale(170.0f);
    for (size_t i = 0; i < sizeof(enemyRows) / sizeof(enemyRows[0]); ++i) {
        const int alpha =
            revealAlpha(0.40f + static_cast<float>(i) * 0.13f);
        const int rowHeight = layout.Scale(72.0f);
        if (alpha > 0) {
            const int count = defeatedByType_[i];
            const int slideX = slideOffset(alpha);
            const int rowAlpha = count > 0 ? alpha : alpha * 110 / 255;
            UiDraw::DrawSlantedPanel(
                rightX + slideX, enemyRowY, rightWidth, rowHeight,
                layout.Scale(10.0f), UiDraw::ColorPanelLight(),
                rowAlpha * 200 / 255,
                count > 0 ? accentColor : UiDraw::ColorCyanDim(), rowAlpha);
            const int thumbX = rightX + slideX + layout.Scale(8.0f);
            const int thumbY = enemyRowY + layout.Scale(8.0f);
            const int thumbWidth = layout.Scale(118.0f);
            const int thumbHeight = rowHeight - layout.Scale(16.0f);
            if (!UiDraw::DrawResultImage(&tuningConfig_,
                                         enemyRows[i].imageId, thumbX,
                                         thumbY, thumbWidth, thumbHeight,
                                         rowAlpha)) {
                UiDraw::DrawSlantedQuad(thumbX, thumbY, thumbWidth,
                                        thumbHeight, layout.Scale(12.0f),
                                        UiDraw::ColorPanel(),
                                        rowAlpha * 220 / 255);
                UiDraw::DrawText(thumbX + thumbWidth / 2,
                                 thumbY + thumbHeight / 2 -
                                     layout.Scale(12.0f),
                                 count > 0 ? enemyRows[i].label : "EMPTY",
                                 UiDraw::ColorMuted(),
                                 UiDraw::FontRole::Caption, scale, rowAlpha,
                                 UiDraw::TextAlign::Center);
            }
            UiDraw::DrawText(rightX + slideX + layout.Scale(140.0f),
                             enemyRowY + layout.Scale(12.0f),
                             enemyRows[i].label, UiDraw::ColorText(),
                             UiDraw::FontRole::Body, scale, rowAlpha);
            UiDraw::DrawTextFormat(
                rightX + slideX + rightWidth - layout.Scale(16.0f),
                enemyRowY + layout.Scale(30.0f),
                count > 0 ? UiDraw::ColorGold() : UiDraw::ColorMuted(),
                UiDraw::FontRole::Heading, scale, rowAlpha,
                UiDraw::TextAlign::Right, "× %d", count);
        }
        enemyRowY += layout.Scale(80.0f);
    }

    // 戻り方の案内はデバイス別のキー表示で出す。
    if (revealAlpha(1.60f) > 0) {
        const KeyHint hints[] = {{"×", "Enter", "クリック", "タイトルへ戻る"}};
        DrawKeyHints(centerX, panelY + panelHeight - layout.Scale(34.0f),
                     lastInputDevice_, hints, 1, layout, &tuningConfig_);
    }
    UiDraw::EndElement();
}
int SceneManager::CurrentScore() const
{
    const GameplayTuning& gameplay = tuningConfig_.GetValues().gameplay;
    const float scoreMultiplier =
        gameMode_ == GameMode::Rush
            ? tuningConfig_.GetValues().title.rushScoreScale
            : 1.0f;
    return static_cast<int>(
        (defeatedCount_ * gameplay.scorePerDefeat +
         player_->GetJustCount() * gameplay.scorePerJust +
         player_->GetMaxComboCount() * gameplay.scorePerCombo +
         player_->GetKillChainBonusScore() +
         player_->GetCoinKillBonusScore()) *
        scoreMultiplier * player_->GetStyleScoreMultiplier());
}

namespace {

/// @brief セーブファイルの候補パス。設定ファイルと同じフォルダを優先する。
std::vector<std::filesystem::path> SaveFileCandidates(
    const TuningConfig& tuningConfig)
{
    std::vector<std::filesystem::path> candidates;
    const std::string configPath = tuningConfig.GetConfigPathString();
    if (!configPath.empty()) {
        candidates.push_back(
            std::filesystem::path(configPath).parent_path() / "save.json");
    }
    candidates.push_back(std::filesystem::path("config") / "save.json");
    return candidates;
}

/// @brief JSON文字列から整数値を1件取り出す。無ければ0。
int ReadJsonInt(const std::string& text, const char* key)
{
    const size_t keyPosition = text.find(key);
    if (keyPosition == std::string::npos) {
        return 0;
    }
    const size_t colonPosition = text.find(':', keyPosition);
    if (colonPosition == std::string::npos) {
        return 0;
    }
    size_t position = colonPosition + 1;
    while (position < text.size() &&
           (text[position] == ' ' || text[position] == '\t')) {
        ++position;
    }
    long long value = 0;
    bool hasDigit = false;
    while (position < text.size() && text[position] >= '0' &&
           text[position] <= '9') {
        value = value * 10 + (text[position] - '0');
        hasDigit = true;
        ++position;
        if (value > 1000000000LL) {
            break;
        }
    }
    return hasDigit ? static_cast<int>(value) : 0;
}

} // namespace

void SceneManager::LoadHighScores()
{
    // 読み込み失敗は初回起動として扱い、0のまま続行する。
    try {
        for (const std::filesystem::path& candidate :
             SaveFileCandidates(tuningConfig_)) {
            std::ifstream stream(candidate);
            if (!stream) {
                continue;
            }
            std::ostringstream buffer;
            buffer << stream.rdbuf();
            const std::string text = buffer.str();
            normalHighScore_ =
                std::max(0, ReadJsonInt(text, "normalHighScore"));
            rushHighScore_ = std::max(0, ReadJsonInt(text, "rushHighScore"));
            coinUnlockLevel_ = std::clamp(
                ReadJsonInt(text, "coinUnlockLevel"), 0, 2);
            return;
        }
    } catch (const std::exception&) {
        normalHighScore_ = 0;
        rushHighScore_ = 0;
    }
}

void SceneManager::SaveHighScores() const
{
    // 保存失敗でゲームを止めない。書ける候補へ順に試す。
    try {
        for (const std::filesystem::path& candidate :
             SaveFileCandidates(tuningConfig_)) {
            std::error_code error;
            const std::filesystem::path directory = candidate.parent_path();
            if (!directory.empty()) {
                std::filesystem::create_directories(directory, error);
            }
            std::ofstream stream(candidate, std::ios::trunc);
            if (!stream) {
                continue;
            }
            stream << "{\n  \"normalHighScore\": " << normalHighScore_
                   << ",\n  \"rushHighScore\": " << rushHighScore_
                   << ",\n  \"coinUnlockLevel\": " << coinUnlockLevel_
                   << "\n}\n";
            if (stream.good()) {
                return;
            }
        }
    } catch (const std::exception&) {
        // 保存できなくてもリザルト表示は続ける。
    }
}

void SceneManager::ResetPreview()
{
    Arena::SetStageLayout(Arena::StageLayout::MainArena);
    // モデル・アニメーション・銃モデルの差し替えを反映するため作り直す。
    player_ = std::make_unique<Player>(assetManager_, tuningConfig_);
    player_->SetCamera(camera_.get());
    player_->SetAudioManager(&audioManager_);
    player_->SetEffectManager(&effectManager_);
    player_->ResetForBattle();
    player_->SetPreviewPose(VGet(0.0f, 0.0f, -16.0f), 0.0f);

    enemies_.clear();
    enemyProjectiles_.clear();
    lockOnTarget_ = nullptr;
    const struct {
        EnemyType type;
        VECTOR position;
    } previewEnemies[] = {
        {EnemyType::Melee, VGet(5.5f, 1.2f, -4.0f)},
        {EnemyType::Shooter, VGet(-5.5f, 1.2f, 9.0f)},
        {EnemyType::Heavy, VGet(0.0f, 0.0f, 20.0f)},
        {EnemyType::Shield, VGet(11.0f, 1.2f, 9.0f)},
        {EnemyType::Boss, VGet(-11.0f, 0.0f, 20.0f)},
    };
    for (const auto& previewEnemy : previewEnemies) {
        auto enemy = std::make_unique<Enemy>(assetManager_,
                                             previewEnemy.position,
                                             previewEnemy.type,
                                             tuningConfig_);
        enemy->SetNavMesh(&navMesh_);
        enemies_.push_back(std::move(enemy));
    }
    previewEnemyAnimation_ = 0;
    battleTimeSeconds_ = 0.0f;
    previousTimeMicroseconds_ = GetNowHiPerformanceCount();
}

void SceneManager::UpdatePreview(const InputState& input, float rawDeltaTime)
{
    (void)input;
    battleTimeSeconds_ += rawDeltaTime;

    const auto isKeyPressed = [this](int keyCode) {
        const bool isDown = CheckHitKey(keyCode) != 0;
        const bool wasDown = previewPreviousKeys_[static_cast<size_t>(keyCode)];
        previewPreviousKeys_[static_cast<size_t>(keyCode)] = isDown;
        return isDown && !wasDown;
    };
    // 押下判定を使わないキーも状態を更新し、次フレームの誤判定を避ける。
    const auto refreshKey = [this](int keyCode) {
        previewPreviousKeys_[static_cast<size_t>(keyCode)] =
            CheckHitKey(keyCode) != 0;
    };

    if (isKeyPressed(KEY_INPUT_F5)) {
        // 設定・モデル・アニメーション・音声・エフェクト・シェーダーを読み直す。
        tuningConfig_.Load();
        Arena::SetTuningConfig(&tuningConfig_);
        UiDraw::SetTuningConfig(&tuningConfig_);
        audioManager_.Reload(tuningConfig_);
        effectManager_.Reload(tuningConfig_);
        shaderManager_.Reload(tuningConfig_);
        ResetPreview();
    }
    if (isKeyPressed(KEY_INPUT_Y)) {
        shaderManager_.SetPreviewOverride(
            !shaderManager_.IsPreviewOverrideEnabled());
    }

    // カメラは左ドラッグで回転、ホイールでズーム、矢印キーでも回せる。
    int mouseX = 0;
    int mouseY = 0;
    GetMousePoint(&mouseX, &mouseY);
    const bool isDragging = (GetMouseInput() & MOUSE_INPUT_LEFT) != 0;
    if (isDragging && previewWasMouseDragging_) {
        previewCameraYaw_ -= (mouseX - previewPreviousMouseX_) * 0.005f;
        previewCameraPitch_ = std::clamp(
            previewCameraPitch_ + (mouseY - previewPreviousMouseY_) * 0.005f,
            -0.2f, 1.2f);
    }
    previewWasMouseDragging_ = isDragging;
    previewPreviousMouseX_ = mouseX;
    previewPreviousMouseY_ = mouseY;
    previewCameraDistance_ = std::clamp(
        previewCameraDistance_ - GetMouseWheelRotVol() * 1.5f, 4.0f, 60.0f);
    if (CheckHitKey(KEY_INPUT_LEFT) != 0) {
        previewCameraYaw_ += rawDeltaTime * 1.5f;
    }
    if (CheckHitKey(KEY_INPUT_RIGHT) != 0) {
        previewCameraYaw_ -= rawDeltaTime * 1.5f;
    }
    if (CheckHitKey(KEY_INPUT_UP) != 0) {
        previewCameraPitch_ =
            std::clamp(previewCameraPitch_ + rawDeltaTime, -0.2f, 1.2f);
    }
    if (CheckHitKey(KEY_INPUT_DOWN) != 0) {
        previewCameraPitch_ =
            std::clamp(previewCameraPitch_ - rawDeltaTime, -0.2f, 1.2f);
    }

    // アニメーション切替。1〜5がプレイヤー、6〜0と-が敵の6スロット。
    const int playerAnimationKeys[] = {KEY_INPUT_1, KEY_INPUT_2, KEY_INPUT_3,
                                       KEY_INPUT_4, KEY_INPUT_5};
    for (int i = 0; i < 5; ++i) {
        if (isKeyPressed(playerAnimationKeys[i])) {
            player_->PreviewPlayAnimation(i);
        }
    }
    const int enemyAnimationKeys[] = {KEY_INPUT_6, KEY_INPUT_7, KEY_INPUT_8,
                                      KEY_INPUT_9, KEY_INPUT_0,
                                      KEY_INPUT_MINUS};
    for (int i = 0; i < 6; ++i) {
        if (isKeyPressed(enemyAnimationKeys[i])) {
            previewEnemyAnimation_ = i;
            for (const std::unique_ptr<Enemy>& enemy : enemies_) {
                enemy->UpdatePreviewAnimation(i, 0.0f);
            }
        }
    }

    // 戦闘の見た目と音を単体で確認するキー。
    InputState previewInput{};
    previewInput.isAimHeld = input.isAimHeld;
    previewInput.isShootHeld = input.isShootHeld ||
                              CheckHitKey(KEY_INPUT_Z) != 0;
    previewInput.isShootPressed =
        input.isShootPressed || isKeyPressed(KEY_INPUT_Z);
    previewInput.isCoinThrowPressed = input.isCoinThrowPressed;
    previewInput.isReloadPressed = input.isReloadPressed;
    previewInput.isCoinReloadPressed = input.isCoinReloadPressed;
    player_->UpdatePreviewAnimation(rawDeltaTime);
    player_->UpdateCombat(rawDeltaTime, previewInput, enemies_, nullptr);
    for (const std::unique_ptr<Enemy>& enemy : enemies_) {
        enemy->UpdatePreviewAnimation(-1, rawDeltaTime);
    }

    const VECTOR playerPosition = player_->GetPosition();
    const VECTOR chestPosition = VAdd(playerPosition, VGet(0.0f, 1.2f, 0.0f));
    const VECTOR enemyPosition = enemies_.empty()
                                     ? VGet(0.0f, 0.0f, 6.0f)
                                     : enemies_.front()->GetChestPosition();
    const struct {
        int keyCode;
        EffectEvent effectEvent;
        SoundEffect soundEffect;
        VECTOR position;
    } previewEvents[] = {
        {KEY_INPUT_C, EffectEvent::CoinHit, SoundEffect::CoinHit,
         VAdd(playerPosition, VGet(0.55f, 2.2f, 1.2f))},
        {KEY_INPUT_V, EffectEvent::Reflect, SoundEffect::Reflect,
         VAdd(playerPosition, VGet(0.55f, 2.2f, 1.2f))},
        {KEY_INPUT_B, EffectEvent::JustReflect, SoundEffect::JustReflect,
         VAdd(playerPosition, VGet(0.55f, 2.2f, 1.2f))},
        {KEY_INPUT_N, EffectEvent::EnemyHit, SoundEffect::EnemyHit,
         enemyPosition},
        {KEY_INPUT_M, EffectEvent::EnemyKill, SoundEffect::EnemyKill,
         enemyPosition},
        {KEY_INPUT_H, EffectEvent::PlayerHurt, SoundEffect::PlayerHurt,
         chestPosition},
        {KEY_INPUT_J, EffectEvent::Dodge, SoundEffect::Dodge, playerPosition},
        {KEY_INPUT_K, EffectEvent::Jump, SoundEffect::Jump, playerPosition},
        {KEY_INPUT_L, EffectEvent::Land, SoundEffect::Land, playerPosition},
        {KEY_INPUT_Q, EffectEvent::LockOn, SoundEffect::LockOn, enemyPosition},
        {KEY_INPUT_W, EffectEvent::WaveStart, SoundEffect::WaveStart,
         playerPosition},
        {KEY_INPUT_E, EffectEvent::MissionClear, SoundEffect::MissionClear,
         playerPosition},
        {KEY_INPUT_G, EffectEvent::GameOver, SoundEffect::GameOver,
         playerPosition},
        {KEY_INPUT_T, EffectEvent::EnemyShoot, SoundEffect::EnemyShoot,
         enemyPosition},
    };
    for (const auto& previewEvent : previewEvents) {
        if (isKeyPressed(previewEvent.keyCode)) {
            effectManager_.Play(previewEvent.effectEvent,
                                previewEvent.position, 0.0f);
            audioManager_.Play(previewEvent.soundEffect);
        }
    }
    refreshKey(KEY_INPUT_Z);

    // プレビュー用カメラ。設定のFOVを使う。
    const TuningValues& tuning = tuningConfig_.GetValues();
    const VECTOR target = VGet(0.0f, 2.2f, -8.0f);
    const float horizontalDistance =
        previewCameraDistance_ * std::cos(previewCameraPitch_);
    const VECTOR cameraPosition = VGet(
        target.x + horizontalDistance * std::sin(previewCameraYaw_),
        target.y + previewCameraDistance_ * std::sin(previewCameraPitch_),
        target.z - horizontalDistance * std::cos(previewCameraYaw_));
    SetCameraNearFar(0.1f, 300.0f);
    SetupCamera_Perspective(
        tuning.camera.normalFieldOfViewDegrees * DX_PI_F / 180.0f);
    SetCameraPositionAndTarget_UpVecY(cameraPosition, target);

    // プレビューでは反射・ボリュメトリックのパスを描かないため、
    // 前の画面の反射と深度を消し、従来の距離霧へ戻す。
    SceneLighting::InvalidateReflection();
    SceneLighting::InvalidateVolumetric();
    Arena::Draw(battleTimeSeconds_);
    for (const std::unique_ptr<Enemy>& enemy : enemies_) {
        enemy->Draw();
    }
    player_->Draw();
    player_->DrawCoins();
    player_->DrawCombatEffects();
    DrawDebugColliders();
    effectManager_.Update();
    effectManager_.Draw();
    shaderManager_.CompositeWorld();

    const UiDraw::Layout layout = UiDraw::GetLayout();
    const float scale = layout.scale;
    const int panelX = layout.Scale(16.0f);
    const int panelY = layout.Scale(16.0f);
    UiDraw::DrawSlantedPanel(panelX, panelY, layout.Scale(560.0f),
                             layout.Scale(150.0f), layout.Scale(10.0f),
                             UiDraw::ColorPanel(), 170,
                             UiDraw::ColorCyanDim(), 200);
    const std::string configPath = tuningConfig_.GetConfigPathString();
    UiDraw::DrawText(panelX + layout.Scale(16.0f),
                     panelY + layout.Scale(8.0f), "TUNING PREVIEW",
                     UiDraw::ColorGold(), UiDraw::FontRole::Heading, scale);
    UiDraw::DrawText(panelX + layout.Scale(16.0f),
                     panelY + layout.Scale(38.0f),
                     configPath.empty() ? "config: (defaults)"
                                        : configPath.c_str(),
                     UiDraw::ColorMuted(), UiDraw::FontRole::Caption, scale);
    UiDraw::DrawText(
        panelX + layout.Scale(16.0f), panelY + layout.Scale(62.0f),
        "Drag/Wheel/Arrows: camera   1-5: player anim   6-8: enemy anim",
        UiDraw::ColorText(), UiDraw::FontRole::Caption, scale);
    UiDraw::DrawText(
        panelX + layout.Scale(16.0f), panelY + layout.Scale(84.0f),
        "RMB: aim  LMB/Z: shoot  F: coin  R: reload  C/V/B: coin events",
        UiDraw::ColorText(), UiDraw::FontRole::Caption, scale);
    UiDraw::DrawTextFormat(
        panelX + layout.Scale(16.0f), panelY + layout.Scale(106.0f),
        UiDraw::ColorText(), UiDraw::FontRole::Caption, scale, 255,
        UiDraw::TextAlign::Left,
        "H/J/K/L: hurt/dodge/jump/land  Q/W/E/G/T: lock/wave/clear/over/shot"
        "  Y: shader %s  F5: reload config",
        shaderManager_.IsActive() ? "ON" : "OFF");
    UiDraw::DrawTextFormat(panelX + layout.Scale(16.0f),
                           panelY + layout.Scale(128.0f),
                           UiDraw::ColorMuted(), UiDraw::FontRole::Caption,
                           scale, 255, UiDraw::TextAlign::Left,
                           "FPS %.0f   F12: screenshot",
                           rawDeltaTime > 0.0001f ? 1.0f / rawDeltaTime
                                                  : 0.0f);
}

void SceneManager::ResetAnimationPreview()
{
    Arena::SetStageLayout(Arena::StageLayout::MainArena);
    // モデル・アニメーションの差し替えを反映するため作り直す。
    player_ = std::make_unique<Player>(assetManager_, tuningConfig_);
    player_->SetCamera(camera_.get());
    player_->SetAudioManager(&audioManager_);
    player_->SetEffectManager(&effectManager_);
    player_->ResetForBattle();
    player_->SetPreviewPose(VGet(0.0f, 0.0f, -16.0f), 0.0f);

    enemies_.clear();
    enemyProjectiles_.clear();
    lockOnTarget_ = nullptr;
    // 敵は5種類を並べ、Tabで操作対象を切り替えて種類別モデルと
    // アニメーションを確認できるようにする。
    const EnemyType previewTypes[] = {
        EnemyType::Melee, EnemyType::Shooter, EnemyType::Heavy,
        EnemyType::Shield, EnemyType::Boss,
    };
    for (int i = 0; i < 5; ++i) {
        auto enemy = std::make_unique<Enemy>(
            assetManager_,
            VGet(-8.0f + 4.0f * static_cast<float>(i), 0.0f, -12.0f),
            previewTypes[i], tuningConfig_);
        enemy->SetNavMesh(&navMesh_);
        enemies_.push_back(std::move(enemy));
    }

    previewCameraYaw_ = 0.6f;
    previewCameraPitch_ = 0.35f;
    previewCameraDistance_ = 8.0f;
    isAnimationPreviewPaused_ = false;
    animationPreviewSpeedScale_ = 1.0f;
    battleTimeSeconds_ = 0.0f;
    previousTimeMicroseconds_ = GetNowHiPerformanceCount();
}

void SceneManager::UpdateAnimationPreview(const InputState& input,
                                          float rawDeltaTime)
{
    const auto isKeyPressed = [this](int keyCode) {
        const bool isDown = CheckHitKey(keyCode) != 0;
        const bool wasDown = previewPreviousKeys_[static_cast<size_t>(keyCode)];
        previewPreviousKeys_[static_cast<size_t>(keyCode)] = isDown;
        return isDown && !wasDown;
    };

    if (isKeyPressed(KEY_INPUT_F5)) {
        // 設定・モデル・アニメーションを読み直す。アニメーターの数値だけなら
        // 保存した時点で実行中へ反映されるため、F5は差し替え確認用。
        tuningConfig_.Load();
        Arena::SetTuningConfig(&tuningConfig_);
        UiDraw::SetTuningConfig(&tuningConfig_);
        ResetAnimationPreview();
    }
    if (isKeyPressed(KEY_INPUT_TAB)) {
        // プレイヤー → 近接 → 射撃 → 大型 → 盾 → ボス → プレイヤー。
        animationPreviewTargetIndex_ =
            animationPreviewTargetIndex_ >= 4
                ? -1
                : animationPreviewTargetIndex_ + 1;
    }
    if (isKeyPressed(KEY_INPUT_T)) {
        // ルートモーションでアリーナ端まで行ったときの戻し用。
        player_->SetPreviewPose(VGet(0.0f, 0.0f, -16.0f), 0.0f);
        for (size_t i = 0; i < enemies_.size(); ++i) {
            enemies_[i]->SetPreviewPose(
                VGet(-8.0f + 4.0f * static_cast<float>(i), 0.0f, -12.0f),
                0.0f);
        }
    }
    if (isKeyPressed(KEY_INPUT_P)) {
        isAnimationPreviewPaused_ = !isAnimationPreviewPaused_;
    }
    const struct {
        int keyCode;
        float speedScale;
    } speedKeys[] = {
        {KEY_INPUT_1, 0.25f}, {KEY_INPUT_2, 0.5f},
        {KEY_INPUT_3, 1.0f}, {KEY_INPUT_4, 2.0f},
    };
    for (const auto& speedKey : speedKeys) {
        if (isKeyPressed(speedKey.keyCode)) {
            animationPreviewSpeedScale_ = speedKey.speedScale;
        }
    }
    // 一時停止中はNキーで1フレーム分だけ進める（コマ送り）。
    float deltaTime = rawDeltaTime * animationPreviewSpeedScale_;
    if (isAnimationPreviewPaused_) {
        deltaTime = isKeyPressed(KEY_INPUT_N) ? (1.0f / 60.0f) : 0.0f;
    }
    battleTimeSeconds_ += deltaTime;

    // カメラは中ドラッグで回転、ホイールでズーム、Q/Eでも回せる。
    // 左クリックは射撃、右クリックは構えに使うため回転には使わない。
    int mouseX = 0;
    int mouseY = 0;
    GetMousePoint(&mouseX, &mouseY);
    const bool isDragging = (GetMouseInput() & MOUSE_INPUT_MIDDLE) != 0;
    if (isDragging && previewWasMouseDragging_) {
        previewCameraYaw_ -= (mouseX - previewPreviousMouseX_) * 0.005f;
        previewCameraPitch_ = std::clamp(
            previewCameraPitch_ + (mouseY - previewPreviousMouseY_) * 0.005f,
            -0.2f, 1.2f);
    }
    previewWasMouseDragging_ = isDragging;
    previewPreviousMouseX_ = mouseX;
    previewPreviousMouseY_ = mouseY;
    previewCameraDistance_ = std::clamp(
        previewCameraDistance_ - GetMouseWheelRotVol() * 1.0f, 3.0f, 40.0f);
    if (CheckHitKey(KEY_INPUT_Q) != 0) {
        previewCameraYaw_ += rawDeltaTime * 1.5f;
    }
    if (CheckHitKey(KEY_INPUT_E) != 0) {
        previewCameraYaw_ -= rawDeltaTime * 1.5f;
    }

    const bool isEnemyTargetSelected =
        animationPreviewTargetIndex_ >= 0 &&
        animationPreviewTargetIndex_ <
            static_cast<int>(enemies_.size());
    Enemy* previewEnemy =
        isEnemyTargetSelected
            ? enemies_[static_cast<size_t>(animationPreviewTargetIndex_)]
                  .get()
            : (enemies_.empty() ? nullptr : enemies_.front().get());
    const VECTOR targetPosition =
        isEnemyTargetSelected && previewEnemy != nullptr
            ? previewEnemy->GetPosition()
            : player_->GetPosition();
    const VECTOR cameraTarget = VAdd(targetPosition, VGet(0.0f, 1.5f, 0.0f));
    const float horizontalDistance =
        previewCameraDistance_ * std::cos(previewCameraPitch_);
    const VECTOR cameraPosition = VGet(
        cameraTarget.x + horizontalDistance * std::sin(previewCameraYaw_),
        cameraTarget.y + previewCameraDistance_ * std::sin(previewCameraPitch_),
        cameraTarget.z - horizontalDistance * std::cos(previewCameraYaw_));
    // 移動方向の基準をプレビューカメラに合わせる。
    camera_->SetOrbitView(cameraPosition, cameraTarget);

    // エディタのブレンド確認が有効な間は、選んだ2ステートを指定率で
    // 混ぜて表示する。スライダーとブレンド時間の変更は自動保存と
    // 実行中反映でここへ届くため、モデルを見ながら調整できる。
    const BlendPreviewTuning& blendPreview =
        tuningConfig_.GetValues().animator.blendPreview;
    if (blendPreview.isEnabled) {
        const auto parseState = [](const std::string& name) {
            if (name == "move") return AnimatorState::Move;
            if (name == "jump") return AnimatorState::Jump;
            if (name == "dodge") return AnimatorState::Dodge;
            if (name == "aim") return AnimatorState::Aim;
            if (name == "attack") return AnimatorState::Attack;
            if (name == "shoot") return AnimatorState::Shoot;
            if (name == "coinThrow") return AnimatorState::CoinThrow;
            if (name == "reload") return AnimatorState::Reload;
            if (name == "dash") return AnimatorState::Dash;
            if (name == "hit") return AnimatorState::Hit;
            if (name == "down") return AnimatorState::Down;
            if (name == "death") return AnimatorState::Death;
            return AnimatorState::Idle;
        };
        const AnimatorState fromState = parseState(blendPreview.fromState);
        const AnimatorState toState = parseState(blendPreview.toState);
        // 対象は "enemy"（近接）か "enemy:shooter" のような種類別指定。
        Enemy* blendEnemy = nullptr;
        const CharacterAnimatorTuning* blendEnemyTuning = nullptr;
        const AnimatorTuning& animatorTuning =
            tuningConfig_.GetValues().animator;
        const struct {
            const char* target;
            EnemyType type;
            const CharacterAnimatorTuning* tuning;
        } enemyTargets[] = {
            {"enemy", EnemyType::Melee, &animatorTuning.enemyMelee},
            {"enemy:melee", EnemyType::Melee, &animatorTuning.enemyMelee},
            {"enemy:shooter", EnemyType::Shooter,
             &animatorTuning.enemyShooter},
            {"enemy:heavy", EnemyType::Heavy, &animatorTuning.enemyHeavy},
            {"enemy:shield", EnemyType::Shield,
             &animatorTuning.enemyShield},
            {"enemy:boss", EnemyType::Boss, &animatorTuning.enemyBoss},
        };
        for (const auto& enemyTarget : enemyTargets) {
            if (blendPreview.target != enemyTarget.target) {
                continue;
            }
            for (const std::unique_ptr<Enemy>& enemy : enemies_) {
                if (enemy->GetType() == enemyTarget.type) {
                    blendEnemy = enemy.get();
                    blendEnemyTuning = enemyTarget.tuning;
                    break;
                }
            }
        }
        const bool isEnemyTarget = blendEnemy != nullptr;
        if (isEnemyTarget) {
            previewEnemy = blendEnemy;
        }
        const CharacterAnimatorTuning& characterTuning =
            isEnemyTarget ? *blendEnemyTuning : animatorTuning.player;
        const AnimatorStateTuning* stateTunings[] = {
            &characterTuning.idle, &characterTuning.move,
            &characterTuning.jump, &characterTuning.dodge,
            &characterTuning.aim, &characterTuning.attack,
            &characterTuning.shoot, &characterTuning.coinThrow,
            &characterTuning.reload, &characterTuning.dash,
            &characterTuning.hit, &characterTuning.down,
            &characterTuning.death,
        };
        float blendRate = blendPreview.blendRate;
        if (blendPreview.isPlayTransition) {
            // 遷移先のブレンド時間で0から1まで進め、少し止めて繰り返す。
            const float duration = std::max(
                0.05f, stateTunings[static_cast<size_t>(toState)]
                           ->blendSeconds);
            blendPreviewTimeSeconds_ += deltaTime;
            const float cycle = duration + 0.6f;
            const float phase =
                std::fmod(blendPreviewTimeSeconds_, cycle);
            blendRate = std::clamp(phase / duration, 0.0f, 1.0f);
        } else {
            blendPreviewTimeSeconds_ = 0.0f;
        }
        if (isEnemyTarget) {
            previewEnemy->SetAnimationBlendPreview(fromState, toState,
                                                   blendRate);
            player_->ClearAnimationBlendPreview();
        } else {
            player_->SetAnimationBlendPreview(fromState, toState,
                                              blendRate);
            if (previewEnemy != nullptr) {
                previewEnemy->ClearAnimationBlendPreview();
            }
        }
        if (deltaTime > 0.0f) {
            player_->UpdatePreviewAnimation(deltaTime);
            if (previewEnemy != nullptr) {
                previewEnemy->UpdatePreviewAnimation(-1, deltaTime);
            }
        }
    } else if (deltaTime > 0.0f) {
        if (wasBlendPreviewEnabled_) {
            player_->ClearAnimationBlendPreview();
            if (previewEnemy != nullptr) {
                previewEnemy->ClearAnimationBlendPreview();
            }
        }
        if (isEnemyTargetSelected && previewEnemy != nullptr) {
            // 敵は移動入力と攻撃トリガーだけをアニメーターへ渡す。
            const VECTOR cameraForward = camera_->GetForwardXZ();
            const VECTOR cameraRight =
                VGet(cameraForward.z, 0.0f, -cameraForward.x);
            VECTOR desiredMove =
                VAdd(VScale(cameraRight, input.moveX),
                     VScale(cameraForward, -input.moveY));
            const float moveLength = std::sqrt(desiredMove.x * desiredMove.x +
                                               desiredMove.z * desiredMove.z);
            if (moveLength > 1.0f) {
                desiredMove = VScale(desiredMove, 1.0f / moveLength);
            }
            previewEnemy->SetTargetPosition(
                VAdd(previewEnemy->GetPosition(), desiredMove));
            AnimatorParameters parameters;
            parameters.moveInput = std::min(1.0f, moveLength);
            parameters.speed = parameters.moveInput * 4.7f;
            parameters.isGrounded = true;
            parameters.attackTrigger =
                input.isMouseLeftPressed || isKeyPressed(KEY_INPUT_Z);
            // H=被弾、J=ダウン、K=死亡の確認用トリガー。
            parameters.hitTrigger = isKeyPressed(KEY_INPUT_H);
            parameters.isHitReacting = parameters.hitTrigger;
            parameters.isDown = CheckHitKey(KEY_INPUT_J) != 0;
            parameters.isDead = CheckHitKey(KEY_INPUT_K) != 0;
            previewEnemy->UpdateAnimatorPreview(parameters, deltaTime);
            player_->UpdatePreviewAnimation(deltaTime);
        } else {
            // プレイヤーは本編と同じ移動・戦闘を通すため、操作に対する
            // アニメーション遷移をそのまま確認できる。射撃対象は置かない。
            player_->UpdateLogic(deltaTime, input);
            const std::vector<std::unique_ptr<Enemy>> noEnemies;
            player_->UpdateCombat(deltaTime, input, noEnemies, nullptr);
            if (previewEnemy != nullptr) {
                previewEnemy->UpdatePreviewAnimation(-1, deltaTime);
            }
        }
    }
    wasBlendPreviewEnabled_ = blendPreview.isEnabled;

    const TuningValues& tuning = tuningConfig_.GetValues();
    SetCameraNearFar(0.1f, 300.0f);
    SetupCamera_Perspective(
        tuning.camera.normalFieldOfViewDegrees * DX_PI_F / 180.0f);
    SetCameraPositionAndTarget_UpVecY(cameraPosition, cameraTarget);

    // プレビューでは反射・ボリュメトリックのパスを描かないため、
    // 前の画面の反射と深度を消し、従来の距離霧へ戻す。
    SceneLighting::InvalidateReflection();
    SceneLighting::InvalidateVolumetric();
    Arena::Draw(battleTimeSeconds_);
    for (const std::unique_ptr<Enemy>& enemy : enemies_) {
        enemy->Draw();
    }
    player_->Draw();
    player_->DrawCoins();
    player_->DrawCombatEffects();
    DrawDebugColliders();
    effectManager_.Update();
    effectManager_.Draw();
    shaderManager_.CompositeWorld();

    // 現在のステートとパラメータを表示する。
    const UiDraw::Layout layout = UiDraw::GetLayout();
    const float scale = layout.scale;
    const int panelX = layout.Scale(16.0f);
    const int panelY = layout.Scale(16.0f);
    UiDraw::DrawSlantedPanel(panelX, panelY, layout.Scale(660.0f),
                             layout.Scale(292.0f), layout.Scale(10.0f),
                             UiDraw::ColorPanel(), 180,
                             UiDraw::ColorCyanDim(), 200);
    const int textX = panelX + layout.Scale(16.0f);
    UiDraw::DrawTextFormat(
        textX, panelY + layout.Scale(8.0f), UiDraw::ColorGold(),
        UiDraw::FontRole::Heading, scale, 255, UiDraw::TextAlign::Left,
        "ANIMATION PREVIEW  target: %s%s",
        isEnemyTargetSelected ? "ENEMY (Tabで種類切替)" : "PLAYER",
        isAnimationPreviewPaused_ ? "  [PAUSED]" : "");
    if (isEnemyTargetSelected && previewEnemy != nullptr) {
        const Enemy::AnimationPreviewInfo info =
            previewEnemy->GetAnimationPreviewInfo();
        UiDraw::DrawTextFormat(
            textX, panelY + layout.Scale(42.0f), UiDraw::ColorText(),
            UiDraw::FontRole::Caption, scale, 255, UiDraw::TextAlign::Left,
            "state: %s -> %s  blend %.0f%%  state %.2fs",
            info.previousStateName, info.stateName, info.blendRate * 100.0f,
            info.stateTimeSeconds);
        UiDraw::DrawTextFormat(
            textX, panelY + layout.Scale(66.0f), UiDraw::ColorText(),
            UiDraw::FontRole::Caption, scale, 255, UiDraw::TextAlign::Left,
            "clip: %.2f / %.2fs  loop %s  attached %s  bones %d/%d",
            info.clipTimeSeconds, info.clipDurationSeconds,
            info.isLooping ? "ON" : "OFF",
            info.hasAnimation ? "YES" : "NO (static pose)",
            info.matchedBoneCount, info.totalBoneCount);
        if (!info.isBoneMatchUsable) {
            UiDraw::DrawText(
                textX, panelY + layout.Scale(138.0f),
                "Bone names do not match. Use Mixamo import in the editor.",
                UiDraw::ColorGold(), UiDraw::FontRole::Caption, scale);
        }
        UiDraw::DrawTextFormat(
            textX, panelY + layout.Scale(90.0f), UiDraw::ColorText(),
            UiDraw::FontRole::Caption, scale, 255, UiDraw::TextAlign::Left,
            "speed %.2f m/s  moveInput %.2f  grounded %s  attacking %s",
            info.speed, info.moveInput, info.isGrounded ? "YES" : "NO",
            info.isAttacking ? "YES" : "NO");
        UiDraw::DrawTextFormat(
            textX, panelY + layout.Scale(114.0f), UiDraw::ColorText(),
            UiDraw::FontRole::Caption, scale, 255, UiDraw::TextAlign::Left,
            "root motion %s%s x%.2f  delta (%.2f, %.2f, %.2f)  "
            "total (%.2f, %.2f, %.2f)",
            info.isRootMotionEnabled ? "ON" : "OFF",
            info.isRootMotionVertical ? " +vertical" : "",
            info.rootMotionScale, info.rootMotionDelta.x,
            info.rootMotionDelta.y, info.rootMotionDelta.z,
            info.rootMotionTotal.x, info.rootMotionTotal.y,
            info.rootMotionTotal.z);
    } else {
        const Player::AnimationPreviewInfo info =
            player_->GetAnimationPreviewInfo();
        UiDraw::DrawTextFormat(
            textX, panelY + layout.Scale(42.0f), UiDraw::ColorText(),
            UiDraw::FontRole::Caption, scale, 255, UiDraw::TextAlign::Left,
            "state: %s -> %s  blend %.0f%%  state %.2fs",
            info.previousStateName, info.stateName, info.blendRate * 100.0f,
            info.stateTimeSeconds);
        UiDraw::DrawTextFormat(
            textX, panelY + layout.Scale(66.0f), UiDraw::ColorText(),
            UiDraw::FontRole::Caption, scale, 255, UiDraw::TextAlign::Left,
            "clip: %.2f / %.2fs  loop %s  attached %s  bones %d/%d",
            info.clipTimeSeconds, info.clipDurationSeconds,
            info.isLooping ? "ON" : "OFF",
            info.hasAnimation ? "YES" : "NO (static pose)",
            info.matchedBoneCount, info.totalBoneCount);
        if (!info.isBoneMatchUsable) {
            UiDraw::DrawText(
                textX, panelY + layout.Scale(138.0f),
                "Bone names do not match. Use Mixamo import in the editor.",
                UiDraw::ColorGold(), UiDraw::FontRole::Caption, scale);
        }
        UiDraw::DrawTextFormat(
            textX, panelY + layout.Scale(90.0f), UiDraw::ColorText(),
            UiDraw::FontRole::Caption, scale, 255, UiDraw::TextAlign::Left,
            "speed %.2f m/s  moveInput %.2f  grounded %s  aiming %s  "
            "upper %s  ammo %d/%d%s",
            info.speed, info.moveInput, info.isGrounded ? "YES" : "NO",
            info.isAiming ? "YES" : "NO", info.upperStateName,
            info.magazineAmmo, info.magazineCapacity,
            info.isReloading ? " reloading" : "");
        UiDraw::DrawTextFormat(
            textX, panelY + layout.Scale(114.0f), UiDraw::ColorText(),
            UiDraw::FontRole::Caption, scale, 255, UiDraw::TextAlign::Left,
            "root motion %s%s x%.2f  delta (%.2f, %.2f, %.2f)  "
            "total (%.2f, %.2f, %.2f)",
            info.isRootMotionEnabled ? "ON" : "OFF",
            info.isRootMotionVertical ? " +vertical" : "",
            info.rootMotionScale, info.rootMotionDelta.x,
            info.rootMotionDelta.y, info.rootMotionDelta.z,
            info.rootMotionTotal.x, info.rootMotionTotal.y,
            info.rootMotionTotal.z);
    }
    UiDraw::DrawTextFormat(
        textX, panelY + layout.Scale(166.0f), UiDraw::ColorMuted(),
        UiDraw::FontRole::Caption, scale, 255, UiDraw::TextAlign::Left,
        "playback x%.2f   config: %s", animationPreviewSpeedScale_,
        tuningConfig_.GetConfigPathString().empty()
            ? "(defaults)"
            : tuningConfig_.GetConfigPathString().c_str());
    UiDraw::DrawText(
        textX, panelY + layout.Scale(194.0f),
        "WASD: move  Space: jump  Shift/X: dash  RMB: aim  LMB: shoot",
        UiDraw::ColorText(), UiDraw::FontRole::Caption, scale);
    UiDraw::DrawText(
        textX, panelY + layout.Scale(218.0f),
        "F/middle: coin  R: reload  Tab: player/enemy  Enemy: click/Z",
        UiDraw::ColorText(), UiDraw::FontRole::Caption, scale);
    UiDraw::DrawText(
        textX, panelY + layout.Scale(242.0f),
        "Middle drag/Q/E: camera  Wheel: zoom  P: pause  N: step",
        UiDraw::ColorText(), UiDraw::FontRole::Caption, scale);
    UiDraw::DrawText(
        textX, panelY + layout.Scale(266.0f),
        "1-4: speed  T: reset pose  F5: reload config  Esc: exit",
        UiDraw::ColorText(), UiDraw::FontRole::Caption, scale);
}
