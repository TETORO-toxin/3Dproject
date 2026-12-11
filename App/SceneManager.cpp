/// @file SceneManager.cpp
/// @brief シーン遷移、戦闘進行、HUD・リザルト描画の実装。

#include "SceneManager.h"

#include <algorithm>
#include <array>
#include <cmath>

#include "../Game/CameraRig.h"
#include "../Game/Enemy.h"
#include "../Game/EnemyHud.h"
#include "../Game/GameParameters.h"
#include "../Game/Player.h"
#include "TitleScene.h"

namespace {

constexpr int kEnemyCount = 3;
constexpr float kLockOnRange = 30.0f;
constexpr float kLockOnReleaseDistance = 32.0f;
/// @brief ロックオン候補にできるカメラ前方との内積の下限（約35度）。
constexpr float kLockOnMinimumForwardDot = 0.819f;
constexpr float kEnemyAttackDamage = 12.0f;
constexpr float kEnemyAttackHitRange = 2.7f;

} // namespace

SceneManager::SceneManager() = default;
SceneManager::~SceneManager() = default;

void SceneManager::Initialize()
{
    if (isInitialized_) {
        return;
    }
    isInitialized_ = true;

    SetUseLighting(FALSE);

    camera_ = std::make_unique<CameraRig>();
    player_ = std::make_unique<Player>(assetManager_);
    player_->SetCamera(camera_.get());

    navMesh_.Initialize(100, 100, 1.0f, VGet(-50.0f, 0.0f, -50.0f));
    for (int cellZ = 20; cellZ < 30; ++cellZ) {
        for (int cellX = 40; cellX < 50; ++cellX) {
            navMesh_.SetBlocked(cellX, cellZ, true);
        }
    }

    titleScene_ = std::make_unique<TitleScene>();
    titleScene_->Initialize();

    previousTimeMilliseconds_ = GetNowCount();
    ResetBattle();
}

void SceneManager::ResetBattle()
{
    // 借用ポインタを先に解除してから敵を破棄する。
    lockOnTarget_ = nullptr;
    enemies_.clear();

    player_->ResetForBattle();
    const VECTOR spawnPositions[kEnemyCount] = {
        VGet(6.0f, 0.0f, 10.0f),
        VGet(-8.0f, 0.0f, 18.0f),
        VGet(2.0f, 0.0f, 26.0f),
    };
    enemies_.reserve(kEnemyCount);
    for (const VECTOR& spawnPosition : spawnPositions) {
        auto enemy = std::make_unique<Enemy>(assetManager_, spawnPosition);
        enemy->SetNavMesh(&navMesh_);
        enemies_.push_back(std::move(enemy));
    }

    timescaleManager_.SetTimescaleImmediately(1.0f);
    camera_->ResetForBattle();
    defeatedCount_ = 0;
    battleTimeSeconds_ = 0.0f;
    isResultClear_ = false;
    isBattleReady_ = true;
    previousTimeMilliseconds_ = GetNowCount();
}

void SceneManager::Update()
{
    // 入力はここで1回だけ読み、押下エッジを全消費者で共有する。
    const InputState input = inputPoller_.Poll();

    const unsigned int nowMilliseconds = GetNowCount();
    float rawDeltaTime =
        static_cast<float>(nowMilliseconds - previousTimeMilliseconds_) / 1000.0f;
    previousTimeMilliseconds_ = nowMilliseconds;
    rawDeltaTime = std::clamp(rawDeltaTime, 0.0f, 0.05f);

    const bool isCoinSlowMotion =
        currentScene_ == Scene::Battle && player_->IsCoinSlowMotionActive();
    timescaleManager_.SetTargetTimescale(
        isCoinSlowMotion ? GameParameters::kSlowMotionTimescale : 1.0f);
    timescaleManager_.Update(rawDeltaTime);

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
}

void SceneManager::UpdateTitle(const InputState& input, float deltaTime)
{
    const bool isStartRequested = titleScene_->Update(deltaTime, input);
    titleScene_->Draw();
    if (isStartRequested && input.isConfirmPressed) {
        if (!isBattleReady_) {
            ResetBattle();
        }
        isBattleReady_ = false;
        previousTimeMilliseconds_ = GetNowCount();
        currentScene_ = Scene::Battle;
    }
}

void SceneManager::UpdateResult(const InputState& input)
{
    DrawResult();
    if (input.isConfirmPressed) {
        ResetBattle();
        titleScene_->Reset();
        currentScene_ = Scene::Title;
    }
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

    PruneDefeatedEnemies();
    if (enemies_.empty()) {
        isResultClear_ = true;
        currentScene_ = Scene::Result;
        DrawResult();
        return;
    }

    DrawGroundGrid();

    if (input.isLockOnPressed) {
        lockOnTarget_ = lockOnTarget_ != nullptr ? nullptr : FindLockOnCandidate();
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
        if (enemy->ConsumeAttackHit()) {
            const VECTOR difference = VSub(playerPosition, enemy->GetPosition());
            const float horizontalDistance =
                std::sqrt(difference.x * difference.x + difference.z * difference.z);
            if (horizontalDistance <= kEnemyAttackHitRange &&
                std::abs(difference.y) < 2.0f) {
                player_->TakeDamage(kEnemyAttackDamage);
            }
        }
    }
    PruneDefeatedEnemies();

    // 敵の描画順とHUD表示可否を、カメラからの深度で決める。
    struct EnemyDrawInfo {
        Enemy* enemy = nullptr;
        float depth = 0.0f;
        bool isHudVisible = false;
        float screenX = 0.0f;
        float screenY = 0.0f;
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

        const VECTOR headPosition = VAdd(enemy->GetPosition(), VGet(0.0f, 2.0f, 0.0f));
        if (VDot(cameraForward, VSub(headPosition, cameraPosition)) > 0.001f) {
            const VECTOR screenPosition = ConvWorldPosToScreenPos(headPosition);
            info.screenX = screenPosition.x;
            info.screenY = screenPosition.y;
            info.isHudVisible = screenPosition.z > 0.01f &&
                                std::abs(screenPosition.x) < 10000.0f &&
                                std::abs(screenPosition.y) < 10000.0f;
        }
    }

    for (size_t i = 0; i < enemyDrawCount; ++i) {
        const EnemyDrawInfo& info = enemyDrawInfos[i];
        if (!info.isHudVisible) {
            continue;
        }
        DrawCircle(static_cast<int>(info.screenX), static_cast<int>(info.screenY), 18,
                   GetColor(0, 255, 255), FALSE, 2);
        EnemyHud::Draw(*info.enemy, info.enemy == lockOnTarget_);
        if (info.enemy->IsAttacking()) {
            DrawFormatString(static_cast<int>(info.screenX) - 10,
                             static_cast<int>(info.screenY) - 78,
                             GetColor(255, 80, 80), "!");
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
    DrawBattleHud();

    if (enemies_.empty()) {
        isResultClear_ = true;
        currentScene_ = Scene::Result;
    } else if (player_->IsDead()) {
        isResultClear_ = false;
        currentScene_ = Scene::Result;
    }
}

void SceneManager::DrawGroundGrid() const
{
    constexpr float kGridHalfSize = 60.0f;
    constexpr float kGridStep = 1.0f;
    const unsigned int gridColor = GetColor(60, 60, 60);
    const unsigned int centerColor = GetColor(120, 120, 160);

    for (float offset = -kGridHalfSize; offset <= kGridHalfSize; offset += kGridStep) {
        const unsigned int color = std::abs(offset) < 0.000001f ? centerColor : gridColor;
        DrawLine3D(VGet(offset, 0.0f, -kGridHalfSize),
                   VGet(offset, 0.0f, kGridHalfSize), color);
        DrawLine3D(VGet(-kGridHalfSize, 0.0f, offset),
                   VGet(kGridHalfSize, 0.0f, offset), color);
    }
}

void SceneManager::DrawBattleHud() const
{
    const float hitPointRate = player_->GetMaxHitPoints() > 0.0f
                                   ? std::clamp(player_->GetHitPoints() /
                                                    player_->GetMaxHitPoints(),
                                                0.0f, 1.0f)
                                   : 0.0f;
    DrawBox(10, 10, 270, 28, GetColor(35, 35, 35), TRUE);
    DrawBox(10, 10, 10 + static_cast<int>(260.0f * hitPointRate), 28,
            GetColor(80, 220, 120), TRUE);
    DrawFormatString(10, 34, GetColor(255, 255, 255),
                     "HP %.0f / %.0f    Enemies %d    Time %.1f",
                     player_->GetHitPoints(), player_->GetMaxHitPoints(),
                     static_cast<int>(enemies_.size()), battleTimeSeconds_);
    if (player_->GetComboCount() > 1) {
        DrawFormatString(10, 56, GetColor(255, 220, 90), "%d COMBO",
                         player_->GetComboCount());
    }
    // コインの所持数と、次が回復するまでの進み具合を表示する。
    for (int i = 0; i < GameParameters::kMaxCoinCount; ++i) {
        const int coinX = 24 + i * 34;
        const bool isAvailable = i < player_->GetAvailableCoinCount();
        const unsigned int coinColor =
            isAvailable ? GetColor(255, 210, 80) : GetColor(90, 95, 105);
        DrawCircle(coinX, 96, 12, coinColor, isAvailable ? TRUE : FALSE, 2);
        if (!isAvailable && i == player_->GetAvailableCoinCount()) {
            const int rechargeHeight =
                static_cast<int>(24.0f * player_->GetCoinRechargeRate());
            DrawBox(coinX - 12, 108 - rechargeHeight, coinX + 12, 108,
                    GetColor(255, 210, 80), TRUE);
        }
    }

    int screenWidth = 1280;
    int screenHeight = 720;
    GetDrawScreenSize(&screenWidth, &screenHeight);
    const int centerX = screenWidth / 2;
    const int centerY = screenHeight / 2;

    // スタイルランクは右上に大きく出し、攻め続ける理由にする。
    const float stylePoints = player_->GetStylePoints();
    const unsigned int styleColor = stylePoints >= 700.0f
                                        ? GetColor(255, 120, 200)
                                        : GetColor(255, 220, 90);
    DrawFormatString(screenWidth - 150, 18, styleColor, "STYLE %s",
                     player_->GetStyleRank());
    DrawBox(screenWidth - 150, 42, screenWidth - 20, 52, GetColor(35, 35, 35), TRUE);
    DrawBox(screenWidth - 150, 42,
            screenWidth - 150 +
                static_cast<int>(130.0f *
                                 std::clamp(stylePoints / 1200.0f, 0.0f, 1.0f)),
            52, styleColor, TRUE);
    DrawFormatString(screenWidth - 150, 56, GetColor(230, 235, 240), "%.0f pts",
                     stylePoints);

    // 照準はジャスト中が水色、反射候補がある間は黄色で知らせる。
    const unsigned int crosshairColor =
        player_->IsJustWindow() ? GetColor(0, 255, 255)
        : player_->HasReflectCandidate() ? GetColor(255, 220, 90)
                                         : GetColor(200, 210, 220);
    DrawLine(centerX - 14, centerY, centerX - 4, centerY, crosshairColor);
    DrawLine(centerX + 4, centerY, centerX + 14, centerY, crosshairColor);
    DrawLine(centerX, centerY - 14, centerX, centerY - 4, crosshairColor);
    DrawLine(centerX, centerY + 4, centerX, centerY + 14, crosshairColor);
    DrawCircle(centerX, centerY, 3, crosshairColor, FALSE);

    if (lockOnTarget_ != nullptr) {
        DrawFormatString(centerX - 34, centerY + 64, GetColor(255, 160, 90), "LOCK ON");
    }
    if (player_->IsJustWindow()) {
        DrawFormatString(centerX - 110, centerY - 64, GetColor(0, 255, 255),
                         "JUST WINDOW - SHOOT THE COIN!");
    } else if (player_->IsJustFeedbackActive()) {
        DrawFormatString(centerX - 26, centerY - 64, GetColor(0, 255, 255), "JUST!");
    }
    DrawFormatString(
        10, screenHeight - 28, GetColor(190, 200, 210),
        "WASD:Move  Mouse:Camera  LMB/RT:Shoot  RMB/C/PadX:Coin  Q/PadY:Lock  X:Dodge  Space:Jump");
}

void SceneManager::DrawResult() const
{
    int screenWidth = 1280;
    int screenHeight = 720;
    GetDrawScreenSize(&screenWidth, &screenHeight);
    DrawBox(0, 0, screenWidth, screenHeight, GetColor(5, 8, 14), TRUE);

    const int textX = screenWidth / 2 - 220;
    const int textY = screenHeight / 2 - 120;
    DrawFormatString(textX, textY,
                     isResultClear_ ? GetColor(120, 255, 180) : GetColor(255, 110, 110),
                     isResultClear_ ? "MISSION CLEAR" : "GAME OVER");
    DrawFormatString(textX, textY + 50, GetColor(255, 255, 255),
                     "Defeated %d / %d    Just %d    Max Combo %d    Time %.1f",
                     defeatedCount_, kEnemyCount, player_->GetJustCount(),
                     player_->GetMaxComboCount(), battleTimeSeconds_);
    DrawFormatString(textX, textY + 78, GetColor(255, 220, 90),
                     "Max Style %.0f pts", player_->GetMaxStylePoints());
    DrawFormatString(textX, textY + 100, GetColor(220, 230, 240),
                     "Press Enter to return to Title");
}
