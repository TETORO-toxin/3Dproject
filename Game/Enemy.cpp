/// @file Enemy.cpp
/// @brief 敵の追跡・攻撃・被弾・描画の実装。

#include "Enemy.h"

#include <algorithm>
#include <cmath>

#include "../Sys/AssetManager.h"
#include "NavMesh.h"

namespace {

constexpr float kModelScale = 0.04f;
constexpr float kMoveSpeed = 3.5f;
constexpr float kTurnSpeed = 8.0f;
constexpr float kPlayerStopDistance = 2.2f;
constexpr float kSeparationRadius = 1.5f;
constexpr float kSeparationStrength = 2.8f;
constexpr float kAttackRange = 2.45f;
constexpr float kAttackWindupSeconds = 0.45f;
constexpr float kAttackCooldownSeconds = 1.6f;
constexpr float kPathRecalculationInterval = 0.2f;
constexpr float kLaunchVelocity = 12.0f;
constexpr float kGravity = 9.8f;
constexpr float kArenaHalfSize = 48.0f;

/// @brief 角度を -π〜π へ正規化する。
float NormalizeAngle(float angle)
{
    while (angle > DX_PI_F) {
        angle -= DX_PI_F * 2.0f;
    }
    while (angle < -DX_PI_F) {
        angle += DX_PI_F * 2.0f;
    }
    return angle;
}

/// @brief 現在角度から目標角度へ、最大変化量の範囲で近づける。
float ApproachAngle(float current, float target, float maxDelta)
{
    const float difference = std::clamp(NormalizeAngle(target - current), -maxDelta, maxDelta);
    return NormalizeAngle(current + difference);
}

} // namespace

Enemy::Enemy(AssetManager& assetManager, const VECTOR& position)
    : position_(position), targetPosition_(position)
{
    const int baseModel = assetManager.LoadFirstAvailableModel(
        {"assets/models/NX.mv1", "assets/models/mirai.mv1"});
    modelHandle_ = assetManager.CreateModelInstance(baseModel);
    if (modelHandle_ != -1) {
        MV1SetScale(modelHandle_, VGet(kModelScale, kModelScale, kModelScale));
    }
    LoadAnimations(assetManager);
    if (modelHandle_ != -1) {
        PlayAnimation(EnemyAnimation::Idle, true);
    }
}

Enemy::~Enemy()
{
    // アニメーションモデルはAssetManager所有のため、ここでは解放しない。
    if (modelHandle_ != -1) {
        MV1DeleteModel(modelHandle_);
    }
}

void Enemy::RequestPathTo(const VECTOR& goal)
{
    if (navMesh_ == nullptr) {
        return;
    }

    // 目標セルが通行不可でも追跡を止めないよう、近くの通行可能セルへ寄せる。
    VECTOR adjustedGoal = goal;
    int goalCellX = 0;
    int goalCellZ = 0;
    if (navMesh_->WorldToCell(goal, goalCellX, goalCellZ) &&
        !navMesh_->IsWalkable(goalCellX, goalCellZ)) {
        constexpr int kMaxSearchRadius = 10;
        bool found = false;
        for (int radius = 1; radius <= kMaxSearchRadius && !found; ++radius) {
            for (int offsetX = -radius; offsetX <= radius && !found; ++offsetX) {
                for (int offsetZ = -radius; offsetZ <= radius && !found; ++offsetZ) {
                    if (std::max(std::abs(offsetX), std::abs(offsetZ)) != radius) {
                        continue;
                    }
                    const int cellX = goalCellX + offsetX;
                    const int cellZ = goalCellZ + offsetZ;
                    if (navMesh_->IsWalkable(cellX, cellZ)) {
                        adjustedGoal = navMesh_->CellToWorld(cellX, cellZ);
                        found = true;
                    }
                }
            }
        }
    }

    path_ = navMesh_->FindPath(position_, adjustedGoal);
    currentPathIndex_ = 0;
}

bool Enemy::HasLineOfSight(const VECTOR& from, const VECTOR& to) const
{
    if (navMesh_ == nullptr) {
        return true;
    }
    // 線分上を等間隔にサンプリングし、通行不可セルを横切っていないか見る。
    constexpr int kSampleCount = 8;
    for (int i = 1; i < kSampleCount; ++i) {
        const float ratio = static_cast<float>(i) / static_cast<float>(kSampleCount);
        const VECTOR sample = VGet(from.x + (to.x - from.x) * ratio,
                                   from.y + (to.y - from.y) * ratio,
                                   from.z + (to.z - from.z) * ratio);
        int cellX = 0;
        int cellZ = 0;
        if (!navMesh_->WorldToCell(sample, cellX, cellZ) ||
            !navMesh_->IsWalkable(cellX, cellZ)) {
            return false;
        }
    }
    return true;
}

void Enemy::Update(float deltaTime,
                   const std::vector<std::unique_ptr<Enemy>>& neighbors,
                   const VECTOR& playerPosition)
{
    if (isDead_) {
        return;
    }
    attackCooldownTimer_ = std::max(0.0f, attackCooldownTimer_ - deltaTime);
    hitFlashTimer_ = std::max(0.0f, hitFlashTimer_ - deltaTime);

    // 打ち上げ中は重力で落下し、着地したらWEAK状態を解除する。
    if (isAirborne_) {
        verticalVelocity_ -= kGravity * deltaTime;
        position_.y += verticalVelocity_ * deltaTime;
        if (position_.y <= 0.0f) {
            position_.y = 0.0f;
            isAirborne_ = false;
            verticalVelocity_ = 0.0f;
            isWeak_ = false;
            weakGauge_ = 0.0f;
        }
    }

    if (attachedAnimationIndex_ == -1 && modelHandle_ != -1) {
        PlayAnimation(currentAnimation_, isAnimationLooping_);
    }

    const VECTOR toPlayer = VSub(playerPosition, position_);
    const float playerDistance = std::sqrt(toPlayer.x * toPlayer.x + toPlayer.z * toPlayer.z);
    const auto facePlayer = [this, &toPlayer, playerDistance, deltaTime]() {
        if (playerDistance <= 0.001f) {
            return;
        }
        // モデルの正面が進行方向と180度ずれているためπを足す。
        const float targetYaw = std::atan2(toPlayer.x, toPlayer.z) + DX_PI_F;
        yaw_ = ApproachAngle(yaw_, targetYaw, kTurnSpeed * deltaTime);
    };

    // 攻撃は予備動作（警告表示）を挟み、終了時に命中判定を1回だけ発生させる。
    if (attackWindupTimer_ > 0.0f) {
        attackWindupTimer_ -= deltaTime;
        facePlayer();
        if (attackWindupTimer_ <= 0.0f) {
            attackWindupTimer_ = 0.0f;
            isAttackHitPending_ = true;
            attackCooldownTimer_ = kAttackCooldownSeconds;
            if (currentAnimation_ != EnemyAnimation::Idle) {
                PlayAnimation(EnemyAnimation::Idle, true);
            }
        }
        UpdateAnimation(deltaTime);
        return;
    }
    if (!isAirborne_ && playerDistance <= kAttackRange && attackCooldownTimer_ <= 0.0f) {
        attackWindupTimer_ = kAttackWindupSeconds;
        facePlayer();
        PlayAnimation(EnemyAnimation::Attack, false);
        UpdateAnimation(deltaTime);
        return;
    }

    pathRecalculationTimer_ -= deltaTime;
    if (navMesh_ != nullptr && pathRecalculationTimer_ <= 0.0f && !isAirborne_) {
        pathRecalculationTimer_ = kPathRecalculationInterval;
        RequestPathTo(targetPosition_);
    }

    // 経路を辿りつつ、見通せる範囲では先のウェイポイントへ近道する。
    VECTOR moveTarget = targetPosition_;
    if (!path_.empty() && currentPathIndex_ < path_.size()) {
        while (currentPathIndex_ < path_.size()) {
            const VECTOR waypoint = path_[currentPathIndex_];
            const float offsetX = waypoint.x - position_.x;
            const float offsetZ = waypoint.z - position_.z;
            if (offsetX * offsetX + offsetZ * offsetZ > 0.36f) {
                break;
            }
            ++currentPathIndex_;
        }
        if (currentPathIndex_ < path_.size()) {
            size_t bestIndex = currentPathIndex_;
            const size_t lastCheckedIndex =
                std::min(path_.size() - 1, currentPathIndex_ + 4);
            for (size_t i = currentPathIndex_; i <= lastCheckedIndex; ++i) {
                if (HasLineOfSight(position_, path_[i])) {
                    bestIndex = i;
                }
            }
            currentPathIndex_ = bestIndex;
            moveTarget = path_[bestIndex];
        }
    } else if (navMesh_ != nullptr && !HasLineOfSight(position_, targetPosition_)) {
        moveTarget = position_; // 経路も見通しも無ければ壁を抜けて歩かない。
    }
    if (HasLineOfSight(position_, playerPosition)) {
        moveTarget = playerPosition;
    }

    VECTOR desiredMove = VGet(0.0f, 0.0f, 0.0f);
    if (!isAirborne_ && playerDistance > kPlayerStopDistance) {
        const VECTOR toTarget = VSub(moveTarget, position_);
        const float length = std::sqrt(toTarget.x * toTarget.x + toTarget.z * toTarget.z);
        if (length > 0.001f) {
            desiredMove = VGet(toTarget.x / length, 0.0f, toTarget.z / length);
        }
    }

    // 敵同士が重ならないよう、近い相手から離れる力を加える。
    for (const std::unique_ptr<Enemy>& other : neighbors) {
        if (!other || other.get() == this || other->IsDead()) {
            continue;
        }
        const VECTOR difference = VSub(position_, other->GetPosition());
        const float distanceSquared = difference.x * difference.x + difference.z * difference.z;
        if (distanceSquared <= 0.0001f ||
            distanceSquared >= kSeparationRadius * kSeparationRadius) {
            continue;
        }
        const float distance = std::sqrt(distanceSquared);
        const float push = (kSeparationRadius - distance) * kSeparationStrength / distance;
        desiredMove.x += difference.x * push;
        desiredMove.z += difference.z * push;
    }

    const float moveLength =
        std::sqrt(desiredMove.x * desiredMove.x + desiredMove.z * desiredMove.z);
    if (moveLength > 0.0001f && !isAirborne_) {
        position_.x += desiredMove.x / moveLength * kMoveSpeed * deltaTime;
        position_.z += desiredMove.z / moveLength * kMoveSpeed * deltaTime;
        position_.x = std::clamp(position_.x, -kArenaHalfSize, kArenaHalfSize);
        position_.z = std::clamp(position_.z, -kArenaHalfSize, kArenaHalfSize);
        facePlayer();
        if (currentAnimation_ != EnemyAnimation::Move) {
            PlayAnimation(EnemyAnimation::Move, true);
        }
    } else if (!isAirborne_ && currentAnimation_ != EnemyAnimation::Idle) {
        PlayAnimation(EnemyAnimation::Idle, true);
    }

    UpdateAnimation(deltaTime);
}

void Enemy::Draw() const
{
    if (hitFlashTimer_ > 0.0f) {
        // 被弾した瞬間だけ白く光らせ、命中を目で追えるようにする。
        const VECTOR center = VAdd(position_, VGet(0.0f, 1.0f, 0.0f));
        SetDrawBlendMode(DX_BLENDMODE_ADD, 160);
        DrawSphere3D(center, 1.05f, 12, GetColor(255, 255, 255),
                     GetColor(255, 240, 200), TRUE);
        SetDrawBlendMode(DX_BLENDMODE_NOBLEND, 0);
    }
    if (directAnimationModelHandle_ != -1) {
        MV1SetScale(directAnimationModelHandle_,
                    VGet(kModelScale, kModelScale, kModelScale));
        MV1SetPosition(directAnimationModelHandle_, position_);
        MV1SetRotationXYZ(directAnimationModelHandle_, VGet(0.0f, yaw_, 0.0f));
        MV1DrawModel(directAnimationModelHandle_);
        return;
    }
    if (modelHandle_ != -1) {
        MV1SetPosition(modelHandle_, position_);
        MV1SetRotationXYZ(modelHandle_, VGet(0.0f, yaw_, 0.0f));
        MV1DrawModel(modelHandle_);
        return;
    }

    // モデルが無い環境でも敵の位置が分かるよう、箱のワイヤーフレームで代替する。
    constexpr float kHalfWidth = 0.5f;
    constexpr float kHeight = 2.0f;
    const unsigned int color = isWeak_ ? GetColor(200, 200, 255) : GetColor(255, 100, 100);
    VECTOR corners[8];
    corners[0] = VAdd(position_, VGet(-kHalfWidth, 0.0f, -kHalfWidth));
    corners[1] = VAdd(position_, VGet(kHalfWidth, 0.0f, -kHalfWidth));
    corners[2] = VAdd(position_, VGet(kHalfWidth, 0.0f, kHalfWidth));
    corners[3] = VAdd(position_, VGet(-kHalfWidth, 0.0f, kHalfWidth));
    corners[4] = VAdd(position_, VGet(-kHalfWidth, kHeight, -kHalfWidth));
    corners[5] = VAdd(position_, VGet(kHalfWidth, kHeight, -kHalfWidth));
    corners[6] = VAdd(position_, VGet(kHalfWidth, kHeight, kHalfWidth));
    corners[7] = VAdd(position_, VGet(-kHalfWidth, kHeight, kHalfWidth));
    constexpr int kEdges[12][2] = {{0, 1}, {1, 2}, {2, 3}, {3, 0},
                                   {4, 5}, {5, 6}, {6, 7}, {7, 4},
                                   {0, 4}, {1, 5}, {2, 6}, {3, 7}};
    for (const auto& edge : kEdges) {
        DrawLine3D(corners[edge[0]], corners[edge[1]], color);
    }
}

bool Enemy::ConsumeAttackHit()
{
    const bool wasPending = isAttackHitPending_;
    isAttackHitPending_ = false;
    return wasPending && !isDead_;
}

bool Enemy::ApplyHit(float damage, float weakGain)
{
    if (isDead_ || damage <= 0.0f) {
        return isDead_;
    }
    hitPoints_ = std::max(0.0f, hitPoints_ - damage);
    hitFlashTimer_ = 0.14f;
    if (hitPoints_ <= 0.0f) {
        isDead_ = true;
        isAirborne_ = false;
        isWeak_ = false;
        attackWindupTimer_ = 0.0f;
        isAttackHitPending_ = false;
        position_.y = 0.0f;
        verticalVelocity_ = 0.0f;
        return true;
    }
    AddWeakGauge(weakGain);
    if (isWeak_) {
        Launch();
    }
    return false;
}

void Enemy::AddWeakGauge(float weakGain)
{
    if (isDead_ || isWeak_) {
        return;
    }
    weakGauge_ = std::min(100.0f, weakGauge_ + weakGain);
    if (weakGauge_ >= 100.0f) {
        isWeak_ = true;
    }
}

void Enemy::Launch()
{
    if (isDead_ || !isWeak_ || isAirborne_) {
        return;
    }
    isAirborne_ = true;
    verticalVelocity_ = kLaunchVelocity;
    attackWindupTimer_ = 0.0f;
    isAttackHitPending_ = false;
}

void Enemy::FinishAirborneAssault()
{
    if (!isAirborne_) {
        return;
    }
    isAirborne_ = false;
    isWeak_ = false;
    weakGauge_ = 0.0f;
    position_.y = 0.0f;
    verticalVelocity_ = 0.0f;
    // 着地直後に即攻撃されないよう、短い猶予を置く。
    attackCooldownTimer_ = std::max(attackCooldownTimer_, 0.8f);
}
