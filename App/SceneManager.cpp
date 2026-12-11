/// @file SceneManager.cpp
/// @brief シーン遷移、戦闘進行、HUD・リザルト描画の実装。

#include "SceneManager.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <filesystem>

#include "../Game/Arena.h"
#include "../Game/CameraRig.h"
#include "../Game/Enemy.h"
#include "../Game/EnemyHud.h"
#include "../Game/GameParameters.h"
#include "../Game/Player.h"
#include "../Sys/UiDraw.h"
#include "TitleScene.h"

namespace {

constexpr float kLockOnRange = 34.0f;
constexpr float kLockOnReleaseDistance = 38.0f;
/// @brief ロックオン候補にできるカメラ前方との内積の下限（約35度）。
constexpr float kLockOnMinimumForwardDot = 0.819f;
constexpr float kWaveBannerSeconds = 2.2f;
/// @brief 射撃型の弾速。見てから回避できる速さにする。
constexpr float kEnemyProjectileSpeed = 16.0f;
constexpr float kEnemyProjectileDamage = 10.0f;
constexpr float kEnemyProjectileRadius = 0.34f;
/// @brief 操作説明を表示する戦闘開始直後の秒数。慣れた頃には消す。
constexpr float kControlHintSeconds = 6.0f;
/// @brief HP表示を警告色へ切り替える残り割合。
constexpr float kLowHitPointRate = 0.3f;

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

} // namespace

SceneManager::SceneManager() = default;
SceneManager::~SceneManager() = default;

int SceneManager::WaveCount() const
{
    return static_cast<int>(tuningConfig_.GetValues().waves.size());
}

int SceneManager::TotalEnemyCount() const
{
    int total = 0;
    for (const WaveTuning& wave : tuningConfig_.GetValues().waves) {
        total += wave.meleeCount + wave.shooterCount + wave.heavyCount;
    }
    return total;
}

void SceneManager::Initialize(bool isTuningPreview)
{
    if (isInitialized_) {
        return;
    }
    isInitialized_ = true;
    isTuningPreview_ = isTuningPreview;

    SetUseLighting(FALSE);

    tuningConfig_.Load();
    Arena::SetTuningConfig(&tuningConfig_);
    UiDraw::SetTuningConfig(&tuningConfig_);
    audioManager_.Initialize(tuningConfig_);
    effectManager_.Initialize(tuningConfig_);
    shaderManager_.Initialize(tuningConfig_);
    camera_ = std::make_unique<CameraRig>();
    camera_->SetTuningConfig(&tuningConfig_);
    player_ = std::make_unique<Player>(assetManager_, tuningConfig_);
    player_->SetCamera(camera_.get());
    player_->SetAudioManager(&audioManager_);
    player_->SetEffectManager(&effectManager_);

    navMesh_.Initialize(100, 100, 1.0f, VGet(-50.0f, 0.0f, -50.0f));
    // 柱と遮蔽物のセルを通行不可にし、敵が造形を抜けて追跡しないようにする。
    for (int cellZ = 0; cellZ < 100; ++cellZ) {
        for (int cellX = 0; cellX < 100; ++cellX) {
            const VECTOR cellCenter = navMesh_.CellToWorld(cellX, cellZ);
            if (std::abs(cellCenter.x) > Arena::kHalfSize ||
                std::abs(cellCenter.z) > Arena::kHalfSize ||
                Arena::IsPositionBlocked(cellCenter.x, cellCenter.z, 0.55f)) {
                navMesh_.SetBlocked(cellX, cellZ, true);
            }
        }
    }

    titleScene_ = std::make_unique<TitleScene>();
    titleScene_->SetTuningConfig(&tuningConfig_);
    titleScene_->Initialize();

    previousTimeMilliseconds_ = GetNowCount();
    if (isTuningPreview_) {
        ResetPreview();
    } else {
        ResetBattle();
    }
}

void SceneManager::SpawnWave(int wave, bool playStartSound)
{
    lockOnTarget_ = nullptr;
    enemies_.clear();
    enemyProjectiles_.clear();
    currentWave_ = wave;
    waveBannerTimer_ = kWaveBannerSeconds;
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
    if (wave >= 1 && wave <= static_cast<int>(tuning.waves.size())) {
        const WaveTuning& waveTuning =
            tuning.waves[static_cast<size_t>(wave - 1)];
        composition.insert(composition.end(),
                           static_cast<size_t>(waveTuning.heavyCount),
                           EnemyType::Heavy);
        composition.insert(composition.end(),
                           static_cast<size_t>(waveTuning.meleeCount),
                           EnemyType::Melee);
        composition.insert(composition.end(),
                           static_cast<size_t>(waveTuning.shooterCount),
                           EnemyType::Shooter);
    }

    // 出現地点はプレイヤーから遠い順に使い、出現直後の即攻撃を避ける。
    std::vector<VECTOR> spawnPoints;
    for (const TuningVector3& point : tuning.spawnPoints) {
        spawnPoints.push_back(VGet(point.x, point.y, point.z));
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

    enemies_.reserve(composition.size());
    for (size_t i = 0; i < composition.size(); ++i) {
        auto enemy = std::make_unique<Enemy>(
            assetManager_, spawnPoints[order[i % order.size()]], composition[i],
            tuningConfig_);
        enemy->SetNavMesh(&navMesh_);
        enemies_.push_back(std::move(enemy));
    }
}

void SceneManager::ResetBattle()
{
    player_->ResetForBattle();
    timescaleManager_.SetTimescaleImmediately(1.0f);
    camera_->ResetForBattle();
    defeatedCount_ = 0;
    battleTimeSeconds_ = 0.0f;
    isResultClear_ = false;
    SpawnWave(1);
    isBattleReady_ = true;
    previousTimeMilliseconds_ = GetNowCount();
}

void SceneManager::Update()
{
    // 入力はここで1回だけ読み、押下エッジを全消費者で共有する。
    const InputState input = inputPoller_.Poll();
    if (input.isMutePressed) {
        audioManager_.ToggleMute();
    }

    const unsigned int nowMilliseconds = GetNowCount();
    float rawDeltaTime =
        static_cast<float>(nowMilliseconds - previousTimeMilliseconds_) / 1000.0f;
    previousTimeMilliseconds_ = nowMilliseconds;
    rawDeltaTime = std::clamp(rawDeltaTime, 0.0f, 0.05f);
    // カメラ・銃・コイン等の数値は、外部ツールの保存を実行中へ反映する。
    tuningConfig_.UpdateHotReload(rawDeltaTime);

    const bool isCoinSlowMotion =
        currentScene_ == Scene::Battle && player_->IsCoinSlowMotionActive();
    timescaleManager_.SetTargetTimescale(
        isCoinSlowMotion ? GameParameters::kSlowMotionTimescale : 1.0f);
    timescaleManager_.Update(rawDeltaTime);

    const MusicMode musicMode = isTuningPreview_                 ? MusicMode::Battle
                                : currentScene_ == Scene::Title    ? MusicMode::Title
                                : currentScene_ == Scene::Battle ? MusicMode::Battle
                                                                  : MusicMode::Result;
    audioManager_.Update(rawDeltaTime, musicMode,
                         isCoinSlowMotion ? 1.0f : 0.0f);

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
        UpdateBattle(input, rawDeltaTime);
        break;
    case Scene::Result:
        UpdateResult(input);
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
    const bool isStartRequested = titleScene_->Update(deltaTime, input);
    titleScene_->Draw();
    if (isStartRequested && input.isConfirmPressed) {
        audioManager_.Play(SoundEffect::UiConfirm);
        if (!isBattleReady_) {
            ResetBattle();
        }
        audioManager_.Play(SoundEffect::WaveStart);
        isBattleReady_ = false;
        previousTimeMilliseconds_ = GetNowCount();
        currentScene_ = Scene::Battle;
    }
}

void SceneManager::UpdateResult(const InputState& input)
{
    DrawResult();
    if (input.isConfirmPressed) {
        audioManager_.Play(SoundEffect::UiConfirm);
        ResetBattle();
        titleScene_->Reset();
        currentScene_ = Scene::Title;
    }
}

void SceneManager::EnterResult(bool isClear)
{
    if (currentScene_ == Scene::Result) {
        return;
    }
    isResultClear_ = isClear;
    currentScene_ = Scene::Result;
    audioManager_.Play(isClear ? SoundEffect::MissionClear
                               : SoundEffect::GameOver);
    effectManager_.Play(isClear ? EffectEvent::MissionClear
                                : EffectEvent::GameOver,
                        player_->GetPosition(), 0.0f);
}

void SceneManager::PruneDefeatedEnemies()
{
    for (auto iterator = enemies_.begin(); iterator != enemies_.end();) {
        if ((*iterator)->IsDead()) {
            if (lockOnTarget_ == iterator->get()) {
                lockOnTarget_ = nullptr;
            }
            iterator = enemies_.erase(iterator);
            ++defeatedCount_;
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
        VECTOR toEnemy = VSub(enemy->GetPosition(), playerPosition);
        toEnemy.y = 0.0f;
        const float distance = VSize(toEnemy);
        if (distance < 0.001f || distance > kLockOnRange) {
            continue;
        }
        const float forwardDot =
            (cameraForward.x * toEnemy.x + cameraForward.z * toEnemy.z) / distance;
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
    battleTimeSeconds_ += rawDeltaTime;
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
    // コインは内部で専用倍率を一度だけ適用するため、実時間を渡す。
    player_->UpdateCombat(rawDeltaTime, input, enemies_, lockOnTarget_);
    // 命中直後は敵側だけほぼ止め、ヒットストップの手応えを作る。
    const float enemyDeltaTime =
        player_->IsHitStopActive() ? worldDeltaTime * 0.05f : worldDeltaTime;

    waveBannerTimer_ = std::max(0.0f, waveBannerTimer_ - rawDeltaTime);
    PruneDefeatedEnemies();
    if (enemies_.empty()) {
        if (currentWave_ < WaveCount()) {
            SpawnWave(currentWave_ + 1, true);
        } else {
            EnterResult(true);
            DrawResult();
            return;
        }
    }

    Arena::Draw(battleTimeSeconds_);

    if (input.isLockOnPressed) {
        lockOnTarget_ = lockOnTarget_ != nullptr ? nullptr : FindLockOnCandidate();
        if (lockOnTarget_ != nullptr) {
            audioManager_.Play(SoundEffect::LockOn);
            effectManager_.Play(EffectEvent::LockOn,
                                lockOnTarget_->GetChestPosition(), 0.0f);
        }
    }

    const VECTOR playerPosition = player_->GetPosition();
    // コインを撃つにはマウスで狙える必要があるため、通常は自由視点のまま。
    // ロックオン中だけ対象を捉える追跡カメラへ切り替える。
    if (lockOnTarget_ != nullptr) {
        camera_->Update(playerPosition,
                        VAdd(lockOnTarget_->GetPosition(), VGet(0.0f, 1.2f, 0.0f)),
                        true, input, rawDeltaTime);
    } else {
        camera_->Update(playerPosition, VGet(0.0f, 0.0f, 0.0f),
                        false, input, rawDeltaTime);
    }

    for (const std::unique_ptr<Enemy>& enemy : enemies_) {
        enemy->SetTargetPosition(playerPosition);
        enemy->Update(enemyDeltaTime, enemies_, playerPosition);
        if (enemy->ConsumeShotRequest()) {
            // 予備動作の後に、プレイヤーの胸元へ向けて見える弾を撃つ。
            const VECTOR origin = enemy->GetChestPosition();
            const VECTOR target = VAdd(playerPosition, VGet(0.0f, 1.2f, 0.0f));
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
            const VECTOR difference = VSub(playerPosition, enemy->GetPosition());
            const float horizontalDistance =
                std::sqrt(difference.x * difference.x + difference.z * difference.z);
            const float hitRange =
                enemy->GetType() == EnemyType::Heavy ? 3.7f : 2.7f;
            if (horizontalDistance <= hitRange &&
                std::abs(difference.y) < 2.2f) {
                player_->TakeDamage(enemy->GetAttackDamage());
            }
        }
    }
    UpdateEnemyProjectiles(enemyDeltaTime);
    PruneDefeatedEnemies();
    if (enemies_.empty() && currentWave_ < WaveCount() && !player_->IsDead()) {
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

        const VECTOR headPosition = VAdd(enemy->GetPosition(), VGet(0.0f, enemy->GetHeight(), 0.0f));
        if (VDot(cameraForward, VSub(headPosition, cameraPosition)) > 0.001f) {
            const VECTOR screenPosition = ConvWorldPosToScreenPos(headPosition);
            info.isHudVisible = screenPosition.z > 0.01f &&
                                std::abs(screenPosition.x) < 10000.0f &&
                                std::abs(screenPosition.y) < 10000.0f;
        }
    }

    const float playerDepth =
        VDot(cameraForward, VSub(playerPosition, cameraPosition));
    std::sort(enemyDrawInfos.begin(), enemyDrawInfos.begin() + enemyDrawCount,
              [](const EnemyDrawInfo& left, const EnemyDrawInfo& right) {
                  return left.depth > right.depth;
              });
    for (size_t i = 0; i < enemyDrawCount; ++i) {
        if (enemyDrawInfos[i].depth > playerDepth) {
            enemyDrawInfos[i].enemy->Draw();
        }
    }
    player_->Draw();
    player_->DrawCoins();
    player_->DrawCombatEffects();
    for (size_t i = 0; i < enemyDrawCount; ++i) {
        if (enemyDrawInfos[i].depth <= playerDepth) {
            enemyDrawInfos[i].enemy->Draw();
        }
    }
    DrawEnemyProjectiles();
    effectManager_.Update();
    effectManager_.Draw();
    // 敵HUDはモデル描画の後に出し、頭上表示が体に隠れないようにする。
    for (size_t i = 0; i < enemyDrawCount; ++i) {
        const EnemyDrawInfo& info = enemyDrawInfos[i];
        if (info.isHudVisible) {
            EnemyHud::Draw(*info.enemy, info.enemy == lockOnTarget_);
        }
    }
    DrawBattleHud();

    if (enemies_.empty() && currentWave_ >= WaveCount()) {
        EnterResult(true);
    } else if (player_->IsDead()) {
        EnterResult(false);
    }
}

void SceneManager::UpdateEnemyProjectiles(float deltaTime)
{
    const VECTOR playerCenter = VAdd(player_->GetPosition(), VGet(0.0f, 1.1f, 0.0f));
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
            VDot(toPlayer, toPlayer) <=
            (kEnemyProjectileRadius + 0.75f) * (kEnemyProjectileRadius + 0.75f);
        if (hitsPlayer && !player_->IsDead()) {
            player_->TakeDamage(projectile.damage);
        }
        if (projectile.timer <= 0.0f || hitsObstacle || hitsPlayer ||
            projectile.position.y < 0.0f) {
            iterator = enemyProjectiles_.erase(iterator);
        } else {
            ++iterator;
        }
    }
}

void SceneManager::DrawEnemyProjectiles() const
{
    for (const EnemyProjectile& projectile : enemyProjectiles_) {
        const VECTOR tail = VSub(projectile.position,
                                 VScale(projectile.velocity, 0.055f));
        DrawLine3D(tail, projectile.position, GetColor(255, 90, 220));
        SetDrawBlendMode(DX_BLENDMODE_ADD, 190);
        DrawSphere3D(projectile.position, kEnemyProjectileRadius, 12,
                     GetColor(255, 120, 235), GetColor(255, 220, 250), TRUE);
        SetDrawBlendMode(DX_BLENDMODE_NOBLEND, 0);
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
        layout.screenWidth, layout.screenHeight, GetColor(3, 8, 16),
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
        const int panelHeight = layout.Scale(108.0f);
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
        UiDraw::DrawText(innerX, panelY + layout.Scale(60.0f), "COIN",
                         UiDraw::ColorGold(), UiDraw::FontRole::Caption, scale);
        const int availableCoinCount = player_->GetAvailableCoinCount();
        for (int i = 0; i < GameParameters::kMaxCoinCount; ++i) {
            const int coinCenterX =
                innerX + layout.Scale(72.0f) + i * layout.Scale(48.0f);
            const int coinCenterY = panelY + layout.Scale(76.0f);
            const bool isAvailable = i < availableCoinCount;
            const bool isRecharging = i == availableCoinCount;
            // ジャスト判定中は所持コインをわずかに膨らませ、撃つ合図に重ねる。
            const int coinRadius =
                layout.Scale(16.0f) +
                (isAvailable && player_->IsJustWindow()
                     ? static_cast<int>(2.0f * pulse * scale)
                     : 0);
            UiDraw::DrawCoinIcon(coinCenterX, coinCenterY, coinRadius,
                                 isAvailable, isRecharging,
                                 player_->GetCoinRechargeRate(), 255);
        }
        if (availableCoinCount >= GameParameters::kMaxCoinCount) {
            UiDraw::DrawText(panelX + panelWidth - layout.Scale(18.0f),
                             panelY + layout.Scale(66.0f), "READY",
                             UiDraw::ColorCyan(), UiDraw::FontRole::Caption,
                             scale, 230, UiDraw::TextAlign::Right);
        } else {
            UiDraw::DrawTextFormat(
                panelX + panelWidth - layout.Scale(18.0f),
                panelY + layout.Scale(66.0f), UiDraw::ColorGold(),
                UiDraw::FontRole::Caption, scale, 230,
                UiDraw::TextAlign::Right, "CHARGING %d%%",
                static_cast<int>(player_->GetCoinRechargeRate() * 100.0f));
        }
        }
        UiDraw::EndElement();
    }

    // 上中央パネル：ウェーブと残り敵数。
    {
        const int panelWidth = layout.Scale(252.0f);
        const int panelHeight = layout.Scale(64.0f);
        const int panelX = centerX - panelWidth / 2;
        const int panelY = margin;
        const bool isFinalWave = currentWave_ >= WaveCount();

        if (UiDraw::BeginElement(ui.waveDisplay, panelX, panelY)) {
        UiDraw::DrawSlantedPanel(panelX, panelY, panelWidth, panelHeight,
                                 layout.Scale(12.0f), UiDraw::ColorPanel(), 165,
                                 UiDraw::ColorMagentaDim(), 200);
        if (isFinalWave) {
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
        const int rowCenterY = panelY + layout.Scale(47.0f);
        const int pipStartX = centerX - layout.Scale(78.0f);
        for (int i = 0; i < WaveCount(); ++i) {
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

    // 右上パネル：スタイルランクと次ランクまでの進み具合。
    {
        const int panelWidth = layout.Scale(238.0f);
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
                               scale, 255, UiDraw::TextAlign::Left, "%.0f PTS",
                               stylePoints);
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
    if (player_->GetComboCount() >= 2) {
        const int panelWidth = layout.Scale(182.0f);
        const int panelHeight = layout.Scale(58.0f);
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
        }
        UiDraw::EndElement();
    }

    // 照準。ジャスト中はシアン、反射候補ありは金、ロック中はマゼンタ寄りにする。
    {
        const bool isJustWindow = player_->IsJustWindow();
        const unsigned int crosshairColor =
            isJustWindow ? UiDraw::ColorCyan()
            : player_->HasReflectCandidate() ? UiDraw::ColorGold()
            : lockOnTarget_ != nullptr ? UiDraw::ColorMagenta()
                                       : UiDraw::ColorText();
        const int gap = layout.Scale(10.0f) +
                        (isJustWindow
                             ? static_cast<int>(3.0f * pulse * scale)
                             : 0);
        if (UiDraw::BeginElement(ui.crosshair, centerX, centerY)) {
            UiDraw::DrawCrosshair(centerX, centerY, gap, layout.Scale(15.0f),
                                  crosshairColor,
                                  std::max(1.8f, 2.4f * scale), 245);
        }
        UiDraw::EndElement();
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
                             : "H E A V Y   U N I T   D E T E C T E D",
                         UiDraw::ColorMagenta(), UiDraw::FontRole::Caption,
                         scale, alpha, UiDraw::TextAlign::Center);
        }
        UiDraw::EndElement();
    }

    // 操作説明は開始直後だけ小さく出し、慣れた頃には消す。
    if (battleTimeSeconds_ < kControlHintSeconds) {
        const float fadeRate = std::clamp(
            std::min(battleTimeSeconds_ / 0.5f,
                     (kControlHintSeconds - battleTimeSeconds_) / 1.5f),
            0.0f, 1.0f);
        const int alpha = static_cast<int>(225.0f * fadeRate);
        const int panelWidth = layout.Scale(540.0f);
        const int panelHeight = layout.Scale(56.0f);
        const int panelX = centerX - panelWidth / 2;
        const int panelY = layout.screenHeight - margin - panelHeight;
        if (UiDraw::BeginElement(ui.controlHint, panelX, panelY)) {
        UiDraw::DrawSlantedPanel(panelX, panelY, panelWidth, panelHeight,
                                 layout.Scale(12.0f), UiDraw::ColorPanel(),
                                 alpha * 2 / 3, UiDraw::ColorCyanDim(), alpha);
        UiDraw::DrawText(centerX, panelY + layout.Scale(8.0f),
                         "WASD  MOVE    MOUSE  CAMERA    LMB  SHOOT    RMB  COIN",
                         UiDraw::ColorText(), UiDraw::FontRole::Caption, scale,
                         alpha, UiDraw::TextAlign::Center);
        UiDraw::DrawText(centerX, panelY + layout.Scale(30.0f),
                         "Q  LOCK-ON    X  DODGE    SPACE  JUMP    M  MUTE",
                         UiDraw::ColorMuted(), UiDraw::FontRole::Caption, scale,
                         alpha, UiDraw::TextAlign::Center);
        }
        UiDraw::EndElement();
    }

    if (tuningConfig_.GetValues().gameplay.showFps) {
        UiDraw::DrawTextFormat(layout.screenWidth - margin, margin,
                               UiDraw::ColorCyan(),
                               UiDraw::FontRole::Caption, scale, 230,
                               UiDraw::TextAlign::Right, "FPS %.0f",
                               smoothedFrameRate_);
    }
    // デバッグ数値は設定で切り替えられる。既定ではDebugビルド相当の表示。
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
}

void SceneManager::DrawResult() const
{
    const UiDraw::Layout layout = UiDraw::GetLayout();
    const float scale = layout.scale;
    const int centerX = layout.screenWidth / 2;
    const int centerY = layout.screenHeight / 2;
    const unsigned int accentColor =
        isResultClear_ ? UiDraw::ColorCyan() : UiDraw::ColorMagenta();

    // 背景は暗い青灰色に落とし、結果パネルだけが浮くようにする。
    DrawBox(0, 0, layout.screenWidth, layout.screenHeight, GetColor(5, 9, 16),
            TRUE);
    UiDraw::DrawVignette(layout.screenWidth, layout.screenHeight,
                         UiDraw::ColorShadow(), 120);
    UiDraw::DrawVignette(layout.screenWidth, layout.screenHeight, accentColor,
                         34);

    const int panelWidth = layout.Scale(688.0f);
    const int panelHeight = layout.Scale(448.0f);
    const int panelX = centerX - panelWidth / 2;
    const int panelY = centerY - panelHeight / 2;

    if (!UiDraw::BeginElement(tuningConfig_.GetValues().ui.result, panelX,
                              panelY)) {
        UiDraw::EndElement();
        return;
    }
    // 背後に大きな薄いパネルをずらして重ね、奥行きを付ける。
    UiDraw::DrawSlantedPanel(panelX - layout.Scale(18.0f),
                             panelY + layout.Scale(18.0f), panelWidth,
                             panelHeight, layout.Scale(26.0f),
                             UiDraw::ColorPanelLight(), 70,
                             UiDraw::ColorCyanDim(), 90);
    UiDraw::DrawSlantedPanel(panelX, panelY, panelWidth, panelHeight,
                             layout.Scale(24.0f), UiDraw::ColorPanel(), 225,
                             accentColor, 235);
    UiDraw::DrawSlantedQuad(panelX + layout.Scale(70.0f), panelY,
                            panelWidth - layout.Scale(140.0f),
                            layout.Scale(4.0f), layout.Scale(4.0f),
                            UiDraw::ColorMagenta(), 230);

    UiDraw::DrawText(centerX, panelY + layout.Scale(30.0f),
                     isResultClear_ ? "MISSION CLEAR" : "GAME OVER",
                     isResultClear_ ? UiDraw::ColorCyan()
                                    : UiDraw::ColorMagenta(),
                     UiDraw::FontRole::Hero, scale, 255,
                     UiDraw::TextAlign::Center);
    UiDraw::DrawText(centerX, panelY + layout.Scale(102.0f),
                     isResultClear_ ? "A L L   W A V E S   C L E A R E D"
                                    : "S I G N A L   L O S T",
                     UiDraw::ColorMuted(), UiDraw::FontRole::Caption, scale,
                     240, UiDraw::TextAlign::Center);
    UiDraw::DrawSlantedQuad(centerX - layout.Scale(170.0f),
                            panelY + layout.Scale(132.0f), layout.Scale(340.0f),
                            layout.Scale(3.0f), layout.Scale(3.0f), accentColor,
                            220);

    // 左側に戦績を並べ、ラベルと数値の列を揃える。
    const int labelX = panelX + layout.Scale(58.0f);
    const int valueX = panelX + layout.Scale(408.0f);
    const int rowHeight = layout.Scale(42.0f);
    int rowY = panelY + layout.Scale(156.0f);
    char timeBuffer[32];
    FormatBattleTime(timeBuffer, sizeof(timeBuffer), battleTimeSeconds_);

    const auto drawStatRow = [&](const char* label, const char* value) {
        UiDraw::DrawText(labelX, rowY + layout.Scale(6.0f), label,
                         UiDraw::ColorMuted(), UiDraw::FontRole::Caption, scale);
        UiDraw::DrawText(valueX, rowY, value, UiDraw::ColorText(),
                         UiDraw::FontRole::Heading, scale, 255,
                         UiDraw::TextAlign::Right);
        UiDraw::DrawSlantedQuad(labelX, rowY + layout.Scale(34.0f),
                                valueX - labelX, layout.Scale(2.0f),
                                layout.Scale(2.0f), UiDraw::ColorCyanDim(), 110);
        rowY += rowHeight;
    };
    char valueBuffer[48];
    std::snprintf(valueBuffer, sizeof(valueBuffer), "%d / %d", defeatedCount_,
                  TotalEnemyCount());
    drawStatRow("DEFEATED", valueBuffer);
    std::snprintf(valueBuffer, sizeof(valueBuffer), "%d",
                  player_->GetMaxComboCount());
    drawStatRow("MAX COMBO", valueBuffer);
    std::snprintf(valueBuffer, sizeof(valueBuffer), "%d",
                  player_->GetJustCount());
    drawStatRow("JUST", valueBuffer);
    drawStatRow("TIME", timeBuffer);
    std::snprintf(valueBuffer, sizeof(valueBuffer), "%d / %d", currentWave_,
                  WaveCount());
    drawStatRow("WAVE", valueBuffer);
    const GameplayTuning& gameplay = tuningConfig_.GetValues().gameplay;
    const int score = defeatedCount_ * gameplay.scorePerDefeat +
                      player_->GetJustCount() * gameplay.scorePerJust +
                      player_->GetMaxComboCount() * gameplay.scorePerCombo;
    std::snprintf(valueBuffer, sizeof(valueBuffer), "%d", score);
    drawStatRow("SCORE", valueBuffer);

    // 右側は到達スタイルランクを大きく見せる。
    const float maxStylePoints = player_->GetMaxStylePoints();
    const unsigned int rankColor = StyleRankColor(maxStylePoints);
    const int rankCenterX = panelX + layout.Scale(548.0f);
    const int rankCenterY = panelY + layout.Scale(238.0f);
    UiDraw::DrawDiamond(rankCenterX, rankCenterY, layout.Scale(82.0f),
                        rankColor, false, std::max(2.0f, 3.0f * scale), 240);
    UiDraw::DrawDiamond(rankCenterX, rankCenterY, layout.Scale(68.0f),
                        UiDraw::ColorCyanDim(), false,
                        std::max(1.2f, 1.6f * scale), 160);
    UiDraw::DrawText(rankCenterX, rankCenterY - layout.Scale(34.0f),
                     StyleRankLabel(maxStylePoints), rankColor,
                     UiDraw::FontRole::Hero, scale, 255,
                     UiDraw::TextAlign::Center);
    UiDraw::DrawText(rankCenterX, rankCenterY + layout.Scale(96.0f),
                     "STYLE RANK", UiDraw::ColorMuted(),
                     UiDraw::FontRole::Caption, scale, 240,
                     UiDraw::TextAlign::Center);
    UiDraw::DrawTextFormat(rankCenterX, rankCenterY + layout.Scale(118.0f),
                           UiDraw::ColorText(), UiDraw::FontRole::Body, scale,
                           255, UiDraw::TextAlign::Center, "%.0f PTS",
                           maxStylePoints);

    // 戻り方の案内は点滅させ、入力待ちであることを伝える。
    const float blink =
        0.5f + 0.5f * std::sin(static_cast<float>(GetNowCount()) * 0.005f);
    UiDraw::DrawText(centerX, panelY + panelHeight - layout.Scale(46.0f),
                     "PRESS ENTER TO RETURN TO TITLE", UiDraw::ColorText(),
                     UiDraw::FontRole::Body, scale,
                     140 + static_cast<int>(115.0f * blink),
                     UiDraw::TextAlign::Center);
    UiDraw::EndElement();
}

void SceneManager::ResetPreview()
{
    // モデル・アニメーション・銃モデルの差し替えを反映するため作り直す。
    player_ = std::make_unique<Player>(assetManager_, tuningConfig_);
    player_->SetCamera(camera_.get());
    player_->SetAudioManager(&audioManager_);
    player_->SetEffectManager(&effectManager_);
    player_->ResetForBattle();
    player_->SetPreviewPose(VGet(0.0f, 0.0f, 0.0f), 0.0f);

    enemies_.clear();
    enemyProjectiles_.clear();
    lockOnTarget_ = nullptr;
    const struct {
        EnemyType type;
        VECTOR position;
    } previewEnemies[] = {
        {EnemyType::Melee, VGet(6.0f, 0.0f, 6.0f)},
        {EnemyType::Shooter, VGet(-6.0f, 0.0f, 8.0f)},
        {EnemyType::Heavy, VGet(0.0f, 0.0f, 14.0f)},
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
    previousTimeMilliseconds_ = GetNowCount();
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

    if (isKeyPressed(KEY_INPUT_R)) {
        // 設定・モデル・アニメーション・音声・エフェクト・シェーダーを読み直す。
        tuningConfig_.Load();
        Arena::SetTuningConfig(&tuningConfig_);
        UiDraw::SetTuningConfig(&tuningConfig_);
        audioManager_.Reload(tuningConfig_);
        effectManager_.Reload(tuningConfig_);
        shaderManager_.Reload(tuningConfig_);
        ResetPreview();
    }
    if (isKeyPressed(KEY_INPUT_F)) {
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

    // アニメーション切替。1〜5がプレイヤー、6〜8が敵。
    const int playerAnimationKeys[] = {KEY_INPUT_1, KEY_INPUT_2, KEY_INPUT_3,
                                       KEY_INPUT_4, KEY_INPUT_5};
    for (int i = 0; i < 5; ++i) {
        if (isKeyPressed(playerAnimationKeys[i])) {
            player_->PreviewPlayAnimation(i);
        }
    }
    const int enemyAnimationKeys[] = {KEY_INPUT_6, KEY_INPUT_7, KEY_INPUT_8};
    for (int i = 0; i < 3; ++i) {
        if (isKeyPressed(enemyAnimationKeys[i])) {
            previewEnemyAnimation_ = i;
            for (const std::unique_ptr<Enemy>& enemy : enemies_) {
                enemy->UpdatePreviewAnimation(i, 0.0f);
            }
        }
    }

    // 戦闘の見た目と音を単体で確認するキー。
    InputState previewInput{};
    previewInput.isShootHeld = CheckHitKey(KEY_INPUT_Z) != 0;
    previewInput.isCoinThrowPressed = isKeyPressed(KEY_INPUT_X);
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
    const VECTOR target = VGet(0.0f, 1.5f, 4.0f);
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

    Arena::Draw(battleTimeSeconds_);
    for (const std::unique_ptr<Enemy>& enemy : enemies_) {
        enemy->Draw();
    }
    player_->Draw();
    player_->DrawCoins();
    player_->DrawCombatEffects();
    effectManager_.Update();
    effectManager_.Draw();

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
        "Z: shoot  X: coin  C/V/B: coin hit/reflect/just  N/M: hit/kill",
        UiDraw::ColorText(), UiDraw::FontRole::Caption, scale);
    UiDraw::DrawTextFormat(
        panelX + layout.Scale(16.0f), panelY + layout.Scale(106.0f),
        UiDraw::ColorText(), UiDraw::FontRole::Caption, scale, 255,
        UiDraw::TextAlign::Left,
        "H/J/K/L: hurt/dodge/jump/land  Q/W/E/G/T: lock/wave/clear/over/shot"
        "  F: shader %s  R: reload",
        shaderManager_.IsActive() ? "ON" : "OFF");
    UiDraw::DrawTextFormat(panelX + layout.Scale(16.0f),
                           panelY + layout.Scale(128.0f),
                           UiDraw::ColorMuted(), UiDraw::FontRole::Caption,
                           scale, 255, UiDraw::TextAlign::Left,
                           "FPS %.0f   F12: screenshot",
                           rawDeltaTime > 0.0001f ? 1.0f / rawDeltaTime
                                                  : 0.0f);
}
