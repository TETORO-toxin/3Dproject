/// @file Enemy.cpp
/// @brief 敵の追跡・攻撃・被弾・描画の実装。

#include "Enemy.h"

#include <algorithm>
#include <cmath>

#include "../Sys/AssetManager.h"
#include "../Sys/TuningConfig.h"
#include "Arena.h"
#include "NavMesh.h"

namespace {

constexpr float kTurnSpeed = 8.0f;
constexpr float kSeparationRadius = 1.5f;
constexpr float kSeparationStrength = 2.8f;
constexpr float kPathRecalculationInterval = 0.2f;
constexpr float kGravity = 9.8f;

/// @brief 敵タイプごとの数値。役割の違いはここへ集約する。
struct EnemyStats {
    float hitPoints;
    float moveSpeed;
    float modelScale;
    float stopDistance;
    float attackRange;
    float attackWindupSeconds;
    float attackCooldownSeconds;
    float attackDamage;
    float launchVelocity;
    float weakGainScale;
    float hitRadius;
    float height;
};

const EnemyTypeTuning& TypeTuningFor(const TuningConfig& tuningConfig,
                                     EnemyType type);

EnemyStats GetStats(EnemyType type, const TuningConfig& tuningConfig)
{
    const EnemyTypeTuning& tuning = TypeTuningFor(tuningConfig, type);
    switch (type) {
    case EnemyType::Shooter:
        // 距離を保って撃つ。HPは中程度で、近づかれると下がる。
        return {tuning.hitPoints, tuning.moveSpeed, tuning.scale, 13.0f, 26.0f, 0.65f, tuning.attackCooldownSeconds,
                tuning.attackDamage, 11.0f, 1.0f, 0.95f, 2.0f};
    case EnemyType::Heavy:
        // 遅いが硬く、近接が重い。WEAKは溜まりにくく打ち上がりも低い。
        return {tuning.hitPoints, tuning.moveSpeed, tuning.scale, 2.8f, 3.2f, 0.70f,
                tuning.attackCooldownSeconds, tuning.attackDamage, 6.5f, 0.5f, 1.45f, 3.1f};
    case EnemyType::Melee:
    default:
        // 速く寄ってくるがHPは低い。反射1回と追撃で倒せる。
        return {tuning.hitPoints, tuning.moveSpeed, tuning.scale, 2.2f, 2.45f, 0.42f,
                tuning.attackCooldownSeconds, tuning.attackDamage, 12.0f, 1.0f, 0.95f, 2.0f};
    }
}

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

/// @brief 敵タイプごとの見た目設定を選ぶ。
const EnemyTypeTuning& TypeTuningFor(const TuningConfig& tuningConfig,
                                     EnemyType type)
{
    const EnemyTuning& tuning = tuningConfig.GetValues().enemy;
    switch (type) {
    case EnemyType::Shooter:
        return tuning.shooter;
    case EnemyType::Heavy:
        return tuning.heavy;
    case EnemyType::Melee:
    default:
        return tuning.melee;
    }
}

} // namespace

Enemy::Enemy(AssetManager& assetManager, const VECTOR& position, EnemyType type,
             const TuningConfig& tuningConfig)
    : tuningConfig_(&tuningConfig), type_(type), position_(position),
      targetPosition_(position)
{
    const EnemyStats stats = GetStats(type_, *tuningConfig_);
    hitPoints_ = stats.hitPoints *
                 tuningConfig_->GetValues().gameplay.enemyHitPointScale;
    maxHitPoints_ = hitPoints_;
    // 出現直後に即攻撃しないよう、最初の攻撃まで猶予を持たせる。
    attackCooldownTimer_ = 1.8f;
    strafeDirection_ = position.x >= 0.0f ? 1.0f : -1.0f;
    // 設定モデルが読めない場合は、従来モデルへ戻して戦闘を続けられるようにする。
    const int baseModel = assetManager.LoadFirstAvailableModel(
        std::vector<std::string>{
                                 tuningConfig_->ResolveAssetPath(
                                     tuningConfig_->GetValues()
                                         .enemy.modelPath),
                                 "assets/models/NX.mv1",
                                 "assets/models/mirai.mv1"});
    modelHandle_ = assetManager.CreateModelInstance(baseModel);
    if (modelHandle_ != -1) {
        const float modelScale = TypeTuningFor(*tuningConfig_, type_).scale;
        MV1SetScale(modelHandle_, VGet(modelScale, modelScale, modelScale));
    }
    LoadAnimations(assetManager);
    if (modelHandle_ != -1) {
        PlayAnimation(EnemyAnimation::Idle, true);
    }
}

Enemy::~Enemy()
{
    // アニメーションモデルはAssetManager所有のため、ここでは解放しない。
    // 複製モデルを消す前にアタッチを外し、共有元への参照を残さない。
    if (modelHandle_ != -1) {
        if (attachedAnimationIndex_ != -1) {
            MV1DetachAnim(modelHandle_, attachedAnimationIndex_);
            attachedAnimationIndex_ = -1;
        }
        if (previousAttachedAnimationIndex_ != -1) {
            MV1DetachAnim(modelHandle_, previousAttachedAnimationIndex_);
            previousAttachedAnimationIndex_ = -1;
        }
        MV1DeleteModel(modelHandle_);
        modelHandle_ = -1;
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

    if (attachedAnimationIndex_ == -1 && modelHandle_ != -1 &&
        !hasAttemptedCurrentAnimation_) {
        // アタッチ失敗時に毎フレーム付け直すと震えるため、1回だけ試す。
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

    const EnemyStats stats = GetStats(type_, *tuningConfig_);
    // 攻撃は予備動作（警告表示）を挟み、終了時に判定を1回だけ発生させる。
    if (attackWindupTimer_ > 0.0f) {
        attackWindupTimer_ -= deltaTime;
        facePlayer();
        if (attackWindupTimer_ <= 0.0f) {
            attackWindupTimer_ = 0.0f;
            if (type_ == EnemyType::Shooter) {
                isShotPending_ = true;
            } else {
                isAttackHitPending_ = true;
            }
            attackCooldownTimer_ = stats.attackCooldownSeconds;
        }
        AnimatorParameters parameters;
        parameters.isGrounded = !isAirborne_;
        parameters.isAttacking = attackWindupTimer_ > 0.0f;
        UpdateAnimator(deltaTime, parameters);
        UpdateAnimation(deltaTime);
        return;
    }
    const bool isInAttackRange = type_ == EnemyType::Shooter
        ? (playerDistance >= 6.0f && playerDistance <= stats.attackRange &&
           HasLineOfSight(GetChestPosition(),
                          VAdd(playerPosition, VGet(0.0f, 1.2f, 0.0f))))
        : playerDistance <= stats.attackRange;
    if (!isAirborne_ && isInAttackRange && attackCooldownTimer_ <= 0.0f) {
        attackWindupTimer_ = stats.attackWindupSeconds;
        facePlayer();
        AnimatorParameters parameters;
        parameters.isGrounded = !isAirborne_;
        parameters.attackTrigger = true;
        parameters.isAttacking = true;
        UpdateAnimator(deltaTime, parameters);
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
    if (!isAirborne_) {
        if (type_ == EnemyType::Shooter) {
            // 射撃型は間合いを保ち、横へ回り込みながら撃つ機会を狙う。
            const VECTOR toPlayerXZ = VGet(toPlayer.x, 0.0f, toPlayer.z);
            const float length = std::max(playerDistance, 0.001f);
            const VECTOR forward = VScale(toPlayerXZ, 1.0f / length);
            const VECTOR side = VGet(forward.z * strafeDirection_, 0.0f,
                                     -forward.x * strafeDirection_);
            if (playerDistance < 11.0f) {
                desiredMove = VAdd(VScale(forward, -1.0f), VScale(side, 0.45f));
            } else if (playerDistance > 19.0f) {
                desiredMove = VAdd(forward, VScale(side, 0.25f));
            } else {
                desiredMove = side;
            }
            // 壁際で横移動が詰まったら回り込む向きを反転する。
            if (std::abs(position_.x) > Arena::kHalfSize - 3.0f ||
                std::abs(position_.z) > Arena::kHalfSize - 3.0f) {
                strafeDirection_ = -strafeDirection_;
            }
        } else if (playerDistance > stats.stopDistance) {
            const VECTOR toTarget = VSub(moveTarget, position_);
            const float length = std::sqrt(toTarget.x * toTarget.x + toTarget.z * toTarget.z);
            if (length > 0.001f) {
                desiredMove = VGet(toTarget.x / length, 0.0f, toTarget.z / length);
            }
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
    const bool isMoving = moveLength > 0.0001f && !isAirborne_;
    if (isMoving) {
        if (!isRootMotionEnabled_) {
            // ルートモーション有効時はアニメーションの移動量が位置を
            // 動かすため、AIの速度では動かさず二重移動を防ぐ。
            position_.x += desiredMove.x / moveLength * stats.moveSpeed * deltaTime;
            position_.z += desiredMove.z / moveLength * stats.moveSpeed * deltaTime;
            Arena::ResolveCollision(position_, type_ == EnemyType::Heavy ? 0.85f : 0.55f);
        }
        facePlayer();
    }
    AnimatorParameters parameters;
    parameters.speed = isMoving ? stats.moveSpeed : 0.0f;
    parameters.moveInput = isMoving ? 1.0f : 0.0f;
    parameters.isGrounded = !isAirborne_;
    UpdateAnimator(deltaTime, parameters);

    UpdateAnimation(deltaTime);
}

void Enemy::Draw() const
{
    const EnemyStats stats = GetStats(type_, *tuningConfig_);
    // 足元の色リングで役割を判別できるようにする。
    const unsigned int typeColor = type_ == EnemyType::Shooter
                                       ? GetColor(60, 220, 255)
                                       : (type_ == EnemyType::Heavy
                                              ? GetColor(255, 150, 50)
                                              : GetColor(255, 70, 190));
    constexpr int kRingSegments = 28;
    const float ringRadius = type_ == EnemyType::Heavy ? 1.25f : 0.8f;
    for (int i = 0; i < kRingSegments; ++i) {
        const float angle0 = DX_PI_F * 2.0f * i / kRingSegments;
        const float angle1 = DX_PI_F * 2.0f * (i + 1) / kRingSegments;
        DrawLine3D(VAdd(position_, VGet(std::cos(angle0) * ringRadius, 0.06f,
                                       std::sin(angle0) * ringRadius)),
                   VAdd(position_, VGet(std::cos(angle1) * ringRadius, 0.06f,
                                       std::sin(angle1) * ringRadius)),
                   typeColor);
    }
    if (hitFlashTimer_ > 0.0f) {
        // 被弾した瞬間だけ白く光らせ、命中を目で追えるようにする。
        const VECTOR center = GetChestPosition();
        SetDrawBlendMode(DX_BLENDMODE_ADD, 160);
        DrawSphere3D(center, stats.hitRadius + 0.1f, 12, GetColor(255, 255, 255),
                     GetColor(255, 240, 200), TRUE);
        SetDrawBlendMode(DX_BLENDMODE_NOBLEND, 0);
    }
    const EnemyTypeTuning& typeTuning = TypeTuningFor(*tuningConfig_, type_);
    const VECTOR forward = VGet(std::sin(yaw_), 0.0f, std::cos(yaw_));
    const VECTOR right = VGet(forward.z, 0.0f, -forward.x);
    VECTOR drawPosition = position_;
    drawPosition = VAdd(drawPosition, VScale(right, typeTuning.offset.x));
    drawPosition.y += typeTuning.offset.y;
    drawPosition = VAdd(drawPosition, VScale(forward, typeTuning.offset.z));
    drawPosition = VAdd(drawPosition, rootMotionCorrection_);
    const float modelScale = typeTuning.scale;
    const float modelYaw = yaw_ + tuningConfig_->GetValues().enemy
                                      .yawOffsetDegrees *
                                  DX_PI_F / 180.0f;
    if (directAnimationModelHandle_ != -1) {
        MV1SetScale(directAnimationModelHandle_,
                    VGet(modelScale, modelScale, modelScale));
        MV1SetPosition(directAnimationModelHandle_, drawPosition);
        MV1SetRotationXYZ(directAnimationModelHandle_,
                          VGet(0.0f, modelYaw, 0.0f));
        // 薄い板ポリゴンの両面表示のため裏面カリングを切る。
        SetUseBackCulling(FALSE);
        MV1DrawModel(directAnimationModelHandle_);
        SetUseBackCulling(TRUE);
        return;
    }
    if (modelHandle_ != -1) {
        // アニメーションが無いモデル（VRM取込直後など）は、
        // 静止ポーズのまま滑らないよう上下動と前傾を付ける。
        float pitch = 0.0f;
        if (attachedAnimationIndex_ == -1) {
            const bool isMoving = currentAnimation_ == EnemyAnimation::Move;
            const float bobSpeed = isMoving ? 9.0f : 2.0f;
            const float bobAmount = isMoving ? 0.07f : 0.02f;
            drawPosition.y += std::abs(std::sin(animationTime_ *
                                                bobSpeed)) * bobAmount;
            pitch = isMoving ? 0.10f : 0.02f *
                std::sin(animationTime_ * 2.0f);
        }
        MV1SetScale(modelHandle_, VGet(modelScale, modelScale, modelScale));
        MV1SetPosition(modelHandle_, drawPosition);
        MV1SetRotationXYZ(modelHandle_, VGet(pitch, modelYaw, 0.0f));
        // 薄い板ポリゴンの両面表示のため裏面カリングを切る。
        SetUseBackCulling(FALSE);
        MV1DrawModel(modelHandle_);
        SetUseBackCulling(TRUE);
        return;
    }

    // モデルが無い環境でも敵の位置が分かるよう、箱のワイヤーフレームで代替する。
    const float kHalfWidth = type_ == EnemyType::Heavy ? 0.85f : 0.5f;
    const float kHeight = stats.height;
    const unsigned int color = isWeak_ ? GetColor(200, 200, 255) : typeColor;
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

bool Enemy::ConsumeShotRequest()
{
    const bool wasPending = isShotPending_;
    isShotPending_ = false;
    return wasPending && !isDead_;
}

float Enemy::GetAttackDamage() const
{
    return GetStats(type_, *tuningConfig_).attackDamage *
           tuningConfig_->GetValues().gameplay.enemyDamageScale;
}

float Enemy::GetHitRadius() const
{
    return GetStats(type_, *tuningConfig_).hitRadius;
}

float Enemy::GetHeight() const
{
    return GetStats(type_, *tuningConfig_).height;
}

VECTOR Enemy::GetChestPosition() const
{
    return VAdd(position_, VGet(0.0f, GetHeight() * 0.52f, 0.0f));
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
        isShotPending_ = false;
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
    weakGauge_ = std::min(100.0f, weakGauge_ + weakGain * GetStats(type_, *tuningConfig_).weakGainScale);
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
    verticalVelocity_ = GetStats(type_, *tuningConfig_).launchVelocity;
    attackWindupTimer_ = 0.0f;
    isAttackHitPending_ = false;
    isShotPending_ = false;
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
