/// @file Enemy.cpp
/// @brief 敵の追跡・攻撃・被弾・描画の実装。

#include "Enemy.h"

#include <algorithm>
#include <cmath>
#include <initializer_list>
#include <unordered_map>

#include "../Sys/AssetManager.h"
#include "../Sys/DebugLog.h"
#include "../Sys/TuningConfig.h"
#include "Arena.h"
#include "NavMesh.h"
#include "SceneLighting.h"

namespace {

constexpr float kTurnSpeed = 8.0f;
/// @brief 盾持ちの自動旋回速度。背後を取る駆け引きが成立するよう遅い。
constexpr float kShieldTurnSpeed = 2.6f;
constexpr float kSeparationStrength = 2.8f;
constexpr float kPathRecalculationInterval = 0.2f;
constexpr float kGravity = 9.8f;

using EnemyStats = EnemyDetail::Stats;

const EnemyTypeTuning& TypeTuningFor(const TuningConfig& tuningConfig,
                                     EnemyType type);

EnemyStats GetStats(EnemyType type, const TuningConfig& tuningConfig)
{
    const EnemyTypeTuning& tuning = TypeTuningFor(tuningConfig, type);
    // 停止距離と攻撃範囲はカプセル半径の増減に追従させる。
    const float radiusOffset = tuning.capsuleRadius -
                               ((type == EnemyType::Heavy ||
                                 type == EnemyType::Boss)
                                    ? 0.75f
                                    : 0.45f);
    switch (type) {
    case EnemyType::Shield:
        // 近接型の数値を土台に少し硬くする。正面の通常射撃は盾で
        // 跳ね返し、コイン跳弾か背後からの射撃で倒す。
        return {tuning.hitPoints * 1.5f, tuning.moveSpeed * 0.92f,
                tuning.scale, 1.55f + radiusOffset, 1.85f + radiusOffset,
                0.48f, tuning.attackCooldownSeconds, tuning.attackDamage,
                12.0f, 1.0f, tuning.capsuleRadius, tuning.capsuleHeight};
    case EnemyType::Boss:
        // 大型の発展形。攻撃準備を長く取り、ジャストを叩き込む
        // 機会を作る。WEAKでは打ち上がらず大ダウンする。
        return {tuning.hitPoints * 3.2f, tuning.moveSpeed * 0.9f,
                tuning.scale * 1.28f, 2.5f + radiusOffset,
                3.0f + radiusOffset, 1.15f, tuning.attackCooldownSeconds,
                tuning.attackDamage * 1.35f, 0.0f, 0.35f,
                tuning.capsuleRadius + 0.2f, tuning.capsuleHeight + 0.4f};
    case EnemyType::Shooter:
        // 距離を保って撃つ。HPは中程度で、近づかれると下がる。
        return {tuning.hitPoints, tuning.moveSpeed, tuning.scale, 13.0f, 26.0f, 0.65f, tuning.attackCooldownSeconds,
                tuning.attackDamage, 11.0f, 1.0f, tuning.capsuleRadius,
                tuning.capsuleHeight};
    case EnemyType::Heavy:
        // 遅いが硬く、近接が重い。WEAKは溜まりにくく打ち上がりも低い。
        return {tuning.hitPoints, tuning.moveSpeed, tuning.scale,
                2.1f + radiusOffset, 2.5f + radiusOffset, 0.70f,
                tuning.attackCooldownSeconds, tuning.attackDamage, 6.5f, 0.5f,
                tuning.capsuleRadius, tuning.capsuleHeight};
    case EnemyType::Melee:
    default:
        // 速く寄ってくるがHPは低い。反射1回と追撃で倒せる。
        return {tuning.hitPoints, tuning.moveSpeed, tuning.scale,
                1.55f + radiusOffset, 1.85f + radiusOffset, 0.42f,
                tuning.attackCooldownSeconds, tuning.attackDamage, 12.0f, 1.0f,
                tuning.capsuleRadius, tuning.capsuleHeight};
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
    case EnemyType::Shield:
        return tuning.shield;
    case EnemyType::Boss:
        return tuning.boss;
    case EnemyType::Melee:
    default:
        return tuning.melee;
    }
}

} // namespace

const EnemyTypeTuning& Enemy::TypeTuning() const
{
    return TypeTuningFor(*tuningConfig_, type_);
}

const CharacterAnimatorTuning& Enemy::AnimatorTuning() const
{
    const auto& animator = tuningConfig_->GetValues().animator;
    switch (type_) {
    case EnemyType::Shooter:
        return animator.enemyShooter;
    case EnemyType::Heavy:
        return animator.enemyHeavy;
    case EnemyType::Shield:
        return animator.enemyShield;
    case EnemyType::Boss:
        return animator.enemyBoss;
    case EnemyType::Melee:
    default:
        return animator.enemyMelee;
    }
}

float Enemy::ModelYawOffsetDegrees() const
{
    const EnemyTypeTuning& typeTuning = TypeTuning();
    return typeTuning.modelPath.empty()
               ? tuningConfig_->GetValues().enemy.yawOffsetDegrees
               : typeTuning.yawOffsetDegrees;
}

float Enemy::ModelPitchOffsetDegrees() const
{
    const EnemyTypeTuning& typeTuning = TypeTuning();
    return typeTuning.modelPath.empty()
               ? tuningConfig_->GetValues().enemy.pitchOffsetDegrees
               : typeTuning.pitchOffsetDegrees;
}

float Enemy::ModelRollOffsetDegrees() const
{
    const EnemyTypeTuning& typeTuning = TypeTuning();
    return typeTuning.modelPath.empty()
               ? tuningConfig_->GetValues().enemy.rollOffsetDegrees
               : typeTuning.rollOffsetDegrees;
}

Enemy::Enemy(AssetManager& assetManager, const VECTOR& position, EnemyType type,
             const TuningConfig& tuningConfig)
    : tuningConfig_(&tuningConfig), type_(type), position_(position),
      targetPosition_(position)
{
    const EnemyStats stats = CurrentStats();
    hitPoints_ = stats.hitPoints *
                 tuningConfig_->GetValues().gameplay.enemyHitPointScale;
    maxHitPoints_ = hitPoints_;
    // 出現直後に即攻撃しないよう、最初の攻撃まで猶予を持たせる。
    attackCooldownTimer_ = 1.8f;
    strafeDirection_ = position.x >= 0.0f ? 1.0f : -1.0f;
    lastPosition_ = position;
    // 種類別モデルがあればそれを、無ければ敵共通モデルを使う。
    // どちらも読めない場合は従来モデルへ戻して戦闘を続けられるようにする。
    // 本体はAssetManagerのキャッシュを複製するため、同種の敵で
    // 元モデルとアニメーションを共有しつつ、姿勢は個体ごとに持てる。
    const EnemyTypeTuning& typeTuning = TypeTuning();
    std::vector<std::string> modelCandidates;
    if (!typeTuning.modelPath.empty()) {
        modelCandidates.push_back(
            tuningConfig_->ResolveAssetPath(typeTuning.modelPath));
    }
    modelCandidates.push_back(tuningConfig_->ResolveAssetPath(
        tuningConfig_->GetValues().enemy.modelPath));
    modelCandidates.push_back("assets/models/NX.mv1");
    modelCandidates.push_back("assets/models/mirai.mv1");
    const int baseModel =
        assetManager.LoadFirstAvailableModel(modelCandidates);
    baseModelHandle_ = baseModel;
    modelHandle_ = assetManager.CreateModelInstance(baseModel);
    if (modelHandle_ != -1) {
        const float modelScale = stats.modelScale;
        MV1SetScale(modelHandle_, VGet(modelScale, modelScale, modelScale));
        // 後入れテクスチャ（種類別モデルのときだけ）。複製ハンドルへ
        // 差し替えるため、共有元のキャッシュには影響しない。
        if (!typeTuning.modelPath.empty()) {
            const int textureCount = MV1GetTextureNum(modelHandle_);
            for (size_t i = 0; i < typeTuning.texturePaths.size(); ++i) {
                const std::string resolved =
                    tuningConfig_->ResolveAssetPath(
                        typeTuning.texturePaths[i]);
                // 出現のたびに読み直さず、パスでキャッシュした画像を使う。
                const int graphHandle =
                    assetManager.LoadGraphCached(resolved);
                if (graphHandle == -1) {
                    // 失敗の記録はAssetManager側で初回だけ残る。
                    continue;
                }
                if (static_cast<int>(i) < textureCount) {
                    MV1SetTextureGraphHandle(
                        modelHandle_, static_cast<int>(i),
                        graphHandle, TRUE);
                } else {
                    static bool loggedMissingTextureSlot = false;
                    if (!loggedMissingTextureSlot) {
                        loggedMissingTextureSlot = true;
                        DebugLog::Write(
                            "Enemy: モデルにテクスチャ枠がありません "
                            "slot=%d textures=%d path=%s\n",
                            static_cast<int>(i), textureCount,
                            resolved.c_str());
                    }
                }
            }
        }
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
    // 開始・目標セルが塞がれている場合の寄せはNavMesh側で行う。
    // 高さを考慮して寄せるため、崖の向こうのセルへは寄せない。
    VECTOR adjustedGoal = goal;
    if (Arena::GroundHeight(goal.x, goal.z) > goal.y + 0.9f) {
        // 通路の下にいる目標は、単層NavMeshでは通路上面のセルになる。
        // 近くの出口を経路目標にし、そこから歩ける直線で下へ入らせる。
        float bestDistanceSquared = 64.0f;
        for (float radius = 0.5f; radius <= 8.0f; radius += 0.5f) {
            for (int i = 0; i < 16; ++i) {
                const float angle = DX_PI_F * 2.0f * i / 16.0f;
                const VECTOR candidate = VGet(
                    goal.x + std::cos(angle) * radius, goal.y,
                    goal.z + std::sin(angle) * radius);
                if (std::abs(Arena::GroundHeight(candidate.x,
                                                 candidate.z) -
                             goal.y) > 0.36f ||
                    Arena::IsPositionBlockedAtHeight(
                        candidate.x, candidate.z, 0.32f, goal.y)) {
                    continue;
                }
                const float distanceSquared = radius * radius;
                if (distanceSquared < bestDistanceSquared) {
                    bestDistanceSquared = distanceSquared;
                    adjustedGoal = candidate;
                }
            }
            if (bestDistanceSquared <= radius * radius) {
                break;
            }
        }
    }
    path_ = navMesh_->FindPath(position_, adjustedGoal);
    currentPathIndex_ = 0;
    lastPathGoal_ = goal;
    hasLastPathGoal_ = true;
    // 新しい経路では経路点の停滞判定も仕切り直す。前の経路の
    // 番号と混ざると、取り直した直後に詰まり扱いになる。
    waypointTimer_ = 0.0f;
    lastWaypointIndex_ = static_cast<size_t>(-1);
}

bool Enemy::HasLineOfSight(const VECTOR& from, const VECTOR& to) const
{
    const VECTOR difference = VSub(to, from);
    const float distance = VSize(difference);
    if (distance < 0.001f) {
        return true;
    }
    // 胸の高さで構造物への射線を見る。台やスロープの箱に当たれば見通せない。
    const VECTOR origin = VAdd(from, VGet(0.0f, 0.9f, 0.0f));
    const VECTOR direction = VScale(difference, 1.0f / distance);
    const float hitDistance =
        Arena::RaycastDistance(origin, direction, distance);
    if (hitDistance >= 0.0f && hitDistance < distance - 0.35f) {
        return false;
    }
    return true;
}

bool Enemy::HasWalkableLine(const VECTOR& from, const VECTOR& to) const
{
    const float offsetX = to.x - from.x;
    const float offsetZ = to.z - from.z;
    const float distance =
        std::sqrt(offsetX * offsetX + offsetZ * offsetZ);
    if (distance < 0.001f) {
        return std::abs(to.y - from.y) <= 0.55f;
    }
    // 射線が見えても、崖やスロープ側面を直進できるとは限らない。
    // 足場高さが少しずつ変わる経路だけを近道として認める。
    const int sampleCount =
        std::clamp(static_cast<int>(distance / 0.25f) + 1, 2, 160);
    // 近道の可否は被弾カプセルではなく移動半径で見る。固定値だと
    // 大型が通れない隙間を近道と誤認し、側面に押し戻され続ける。
    const float clearance = CurrentStats().moveRadius + 0.05f;
    float previousSupport =
        Arena::SupportHeight(from.x, from.z, from.y);
    for (int i = 1; i <= sampleCount; ++i) {
        const float ratio =
            static_cast<float>(i) / static_cast<float>(sampleCount);
        const float sampleX = from.x + offsetX * ratio;
        const float sampleZ = from.z + offsetZ * ratio;
        const float sampleY = from.y + (to.y - from.y) * ratio;
        const float support =
            Arena::SupportHeight(sampleX, sampleZ, sampleY);
        // スロープを登る勾配はサンプル間隔（約0.25m）で最大0.09m程度。
        // それを超える高さの跳びは側面を切っているため近道にしない。
        // 緩い判定だと入口の端を斜めに切って側面衝突に押し戻され、
        // 入口の角で止まり続ける。
        if (std::abs(support - previousSupport) > 0.16f ||
            support > sampleY + 0.35f) {
            return false;
        }
        if (i < sampleCount &&
            Arena::IsPositionBlockedAtHeight(sampleX, sampleZ, clearance,
                                             support)) {
            return false;
        }
        previousSupport = support;
    }
    return true;
}

void Enemy::Update(float deltaTime,
                   const std::vector<std::unique_ptr<Enemy>>& neighbors,
                   const VECTOR& playerPosition, float playerCapsuleRadius)
{
    // 吹き飛びは状態によらず滑らせ、短く減衰させる。死亡直後の
    // 滑りも含め、命中した手応えが体の動きで返るようにする。
    if (!isStationaryTarget_ && VSize(knockbackVelocity_) > 0.01f) {
        const float previousY = position_.y;
        position_.x += knockbackVelocity_.x * deltaTime;
        position_.z += knockbackVelocity_.z * deltaTime;
        Arena::ResolveCollision(position_,
                                CurrentStats().moveRadius + 0.1f);
        if (!isAirborne_) {
            const float groundHeight = Arena::SupportHeight(
                position_.x, position_.z, previousY);
            if (groundHeight <= previousY + 0.55f &&
                groundHeight >= previousY - 0.9f) {
                position_.y = groundHeight;
            }
        }
        const float decay = std::exp(-7.0f * deltaTime);
        knockbackVelocity_.x *= decay;
        knockbackVelocity_.z *= decay;
    }
    if (isDead_) {
        // 被弾フラッシュは死亡中も減らす。止めたままだと、倒した一撃の
        // 透明な球が死亡モーションの間ずっと残ってしまう。
        hitFlashTimer_ = std::max(0.0f, hitFlashTimer_ - deltaTime);
        // 死亡アニメーション中だけ姿勢を進める。攻撃・移動・被弾は止まる。
        if (deathTimer_ > 0.0f) {
            deathTimer_ = std::max(0.0f, deathTimer_ - deltaTime);
            AnimatorParameters parameters;
            parameters.isDead = true;
            parameters.isGrounded = true;
            UpdateAnimator(deltaTime, parameters);
            UpdateAnimation(deltaTime);
        }
        return;
    }
    attackCooldownTimer_ = std::max(0.0f, attackCooldownTimer_ - deltaTime);
    weakMarkTimer_ = std::max(0.0f, weakMarkTimer_ - deltaTime);
    hitFlashTimer_ = std::max(0.0f, hitFlashTimer_ - deltaTime);
    hitReactionTimer_ =
        std::max(0.0f, hitReactionTimer_ - deltaTime);
    if (downTimer_ > 0.0f) {
        // 大ダウン中は移動も攻撃もできない。終わったら短い猶予を置く。
        downTimer_ = std::max(0.0f, downTimer_ - deltaTime);
        if (downTimer_ <= 0.0f) {
            isWeak_ = false;
            weakGauge_ = 0.0f;
            attackCooldownTimer_ = std::max(attackCooldownTimer_, 0.8f);
            if (type_ == EnemyType::Boss) {
                isDownRecoverPending_ = true;
            }
        }
        AnimatorParameters parameters;
        parameters.isGrounded = !isAirborne_;
        parameters.isDown = true;
        UpdateAnimator(deltaTime, parameters);
        UpdateAnimation(deltaTime);
        return;
    }

    // 打ち上げ中は重力で落下し、着地したらWEAK状態を解除する。
    if (isAirborne_) {
        const float previousY = position_.y;
        verticalVelocity_ -= kGravity * deltaTime;
        position_.y += verticalVelocity_ * deltaTime;
        // 通路の下で打ち上がった場合はデッキ上面へ吸い付かない。
        const float landingHeight = Arena::SupportHeight(
            position_.x, position_.z, previousY);
        if (verticalVelocity_ <= 0.0f && position_.y <= landingHeight) {
            position_.y = landingHeight;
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
    // プレイヤーの速度を推定し、逃げる相手の少し先を狙って回り込む。
    // 射撃型は射線確保を優先するため現在位置を目標にする。
    if (hasPreviousPlayerPosition_ && deltaTime > 0.0001f) {
        const VECTOR instantVelocity = VScale(
            VSub(playerPosition, previousPlayerPosition_),
            1.0f / deltaTime);
        const float speedSquared = instantVelocity.x * instantVelocity.x +
                                   instantVelocity.z * instantVelocity.z;
        if (speedSquared < 225.0f) {
            playerVelocity_.x += (instantVelocity.x - playerVelocity_.x) * 0.12f;
            playerVelocity_.z += (instantVelocity.z - playerVelocity_.z) * 0.12f;
        }
    }
    previousPlayerPosition_ = playerPosition;
    hasPreviousPlayerPosition_ = true;
    const EnemyStats earlyStats = CurrentStats();
    const float leadSeconds = type_ == EnemyType::Shooter
        ? 0.0f
        : std::clamp(playerDistance /
                         std::max(earlyStats.moveSpeed, 0.1f) * 0.35f,
                     0.0f, 0.55f);
    VECTOR predictedPlayerPosition = VAdd(
        playerPosition,
        VGet(playerVelocity_.x * leadSeconds, 0.0f,
             playerVelocity_.z * leadSeconds));
    // 先回り先が壁や崖の向こうなら現在位置へ戻す。届かない点を
    // 経路目標にすると、壁際で右往左往するだけになる。
    if (leadSeconds > 0.0f &&
        !HasWalkableLine(playerPosition, predictedPlayerPosition)) {
        predictedPlayerPosition = playerPosition;
    }
    const float turnSpeed = TypeTuning().turnSpeed > 0.0f
        ? std::clamp(TypeTuning().turnSpeed, 0.5f, 16.0f)
        : (type_ == EnemyType::Shield ? kShieldTurnSpeed : kTurnSpeed);
    const auto facePlayer = [this, &toPlayer, playerDistance, deltaTime,
                             turnSpeed]() {
        if (playerDistance <= 0.001f) {
            return;
        }
        // モデルの正面が進行方向と180度ずれているためπを足す。
        const float targetYaw = std::atan2(toPlayer.x, toPlayer.z) + DX_PI_F;
        yaw_ = ApproachAngle(yaw_, targetYaw, turnSpeed * deltaTime);
    };

    if (isStationaryTarget_) {
        // チュートリアルの的。移動も攻撃もせず、待機モーションだけを
        // 再生する。盾持ちが正面で受け止められるよう向きだけ合わせる。
        attackWindupTimer_ = 0.0f;
        attackAnimationTimer_ = 0.0f;
        isAttackHitPending_ = false;
        isShotPending_ = false;
        facePlayer();
        AnimatorParameters parameters;
        parameters.isGrounded = !isAirborne_;
        UpdateAnimator(deltaTime, parameters);
        UpdateAnimation(deltaTime);
        return;
    }

    const EnemyStats stats = CurrentStats();
    // 攻撃は予備動作（警告表示）を挟み、その終了時に判定を1回だけ
    // 発生させる。モーション自体はクリップの最後まで再生し、振り
    // 終わるまでは移動や次の行動へ移らない。予備動作の長さだけで
    // ステートを抜けると、長い攻撃クリップが一瞬で切れてしまう。
    attackHitFlashTimer_ =
        std::max(0.0f, attackHitFlashTimer_ - deltaTime);
    if (attackAnimationTimer_ > 0.0f) {
        attackAnimationTimer_ =
            std::max(0.0f, attackAnimationTimer_ - deltaTime);
        if (attackWindupTimer_ > 0.0f) {
            attackWindupTimer_ -= deltaTime;
            // 振り始めだけ向きを合わせ、後半は追尾しない。判定まで
            // 向きを合わせ続けると、横へ逃げても振りが付いてきて
            // 避けられない。後半は振り下ろしの見た目どおり固定する。
            if (attackWindupDuration_ <= 0.0f ||
                attackWindupTimer_ > attackWindupDuration_ * 0.55f) {
                facePlayer();
            }
            if (attackWindupTimer_ <= 0.0f) {
                attackWindupTimer_ = 0.0f;
                // 判定はこの瞬間に1回だけ発生する。持続判定にはしない。
                if (type_ == EnemyType::Shooter) {
                    isShotPending_ = true;
                } else {
                    isAttackHitPending_ = true;
                }
                attackHitFlashTimer_ = 0.18f;
                attackCooldownTimer_ = stats.attackCooldownSeconds;
            }
        }
        if (attackAnimationTimer_ <= 0.0f) {
            // 振り終わり直後に即攻撃し直さないよう短い隙を残す。
            attackCooldownTimer_ =
                std::max(attackCooldownTimer_, 0.35f);
        }
        AnimatorParameters parameters;
        parameters.isGrounded = !isAirborne_;
        parameters.isAttacking = attackAnimationTimer_ > 0.0f;
        UpdateAnimator(deltaTime, parameters);
        UpdateAnimation(deltaTime);
        return;
    }
    const bool isInAttackRange = type_ == EnemyType::Shooter
        ? (playerDistance >= 6.0f && playerDistance <= stats.attackRange &&
           HasLineOfSight(GetChestPosition(),
                          VAdd(playerPosition, VGet(0.0f, 1.2f, 0.0f))))
        : (playerDistance <= stats.attackRange &&
           std::abs(toPlayer.y) <= 0.9f);
    // 攻撃トークン。同時に攻撃できる数を近接系と射撃型で別枠に
    // 制限し、囲まれても全員が一斉に殴りかからないようにする。
    // 盾持ちの攻撃は弱いので枠を消費せず、盾持ちが枠を押さえて
    // ボスが攻撃できない形を避ける。ボス・大型は優先度が高く、
    // 自分より格下の攻撃中は数えない（枠が埋まっていても始められる）。
    const bool isShooter = type_ == EnemyType::Shooter;
    const int tokenLimit = std::max(
        1, isShooter
               ? tuningConfig_->GetValues().enemy.shooterAttackTokenLimit
               : tuningConfig_->GetValues().enemy.meleeAttackTokenLimit);
    const auto attackPriority = [](EnemyType type) {
        switch (type) {
        case EnemyType::Boss:
            return 3;
        case EnemyType::Heavy:
            return 2;
        case EnemyType::Melee:
            return 1;
        default:
            return 0;
        }
    };
    const int selfPriority = attackPriority(type_);
    int attackingCount = 0;
    for (const std::unique_ptr<Enemy>& other : neighbors) {
        if (!other || other.get() == this || other->IsDead() ||
            !other->IsAttackMotionPlaying()) {
            continue;
        }
        if (isShooter) {
            if (other->GetType() == EnemyType::Shooter) {
                ++attackingCount;
            }
        } else if (other->GetType() != EnemyType::Shooter &&
                   other->GetType() != EnemyType::Shield &&
                   attackPriority(other->GetType()) >= selfPriority) {
            ++attackingCount;
        }
    }
    const bool hasAttackToken =
        type_ == EnemyType::Shield || attackingCount < tokenLimit;
    // 向きが合っていないのに攻撃を始めない。振り向きながら間合いを
    // 詰めることで、背後を取られたときに理不尽な即攻撃にならない。
    const float facingDifference = std::abs(NormalizeAngle(
        std::atan2(toPlayer.x, toPlayer.z) + DX_PI_F - yaw_));
    const bool isFacingPlayer =
        facingDifference <= (isShooter ? 0.45f : 0.65f);
    if (!isAirborne_ && isInAttackRange && attackCooldownTimer_ <= 0.0f &&
        hasAttackToken && isFacingPlayer) {
        // 判定は固定秒数ではなく、攻撃クリップの振り下ろし位置で
        // 発生させる。長いクリップで固定秒数のまま判定すると、
        // モーションの始まりで当たって見える。予備動作の最低時間は
        // 警告表示と回避の猶予として下限に残す。
        const float clipDuration =
            ClipDurationSeconds(EnemyAnimation::Attack);
        const float hitTimingRate = std::clamp(
            TypeTuning().attackHitTimingRate, 0.05f, 0.95f);
        attackWindupTimer_ = std::max(
            stats.attackWindupSeconds, clipDuration * hitTimingRate);
        attackWindupDuration_ = attackWindupTimer_;
        attackAnimationTimer_ =
            std::max(attackWindupTimer_, clipDuration);
        isAttackStartPending_ = true;
        facePlayer();
        AnimatorParameters parameters;
        parameters.isGrounded = !isAirborne_;
        parameters.attackTrigger = true;
        parameters.isAttacking = true;
        UpdateAnimator(deltaTime, parameters);
        UpdateAnimation(deltaTime);
        return;
    }

    const bool hasSight = HasLineOfSight(position_, playerPosition);
    const bool canWalkToPlayer =
        HasWalkableLine(position_, playerPosition);

    pathRecalculationTimer_ -= deltaTime;
    if (navMesh_ != nullptr && pathRecalculationTimer_ <= 0.0f &&
        !isAirborne_) {
        // 全員が同じフレームに探索しないよう、個体ごとにずらす。
        const float stagger =
            0.15f + 0.05f * static_cast<float>(
                        static_cast<int>(std::abs(position_.x * 7.0f +
                                                  position_.z * 13.0f)) % 5);
        pathRecalculationTimer_ = kPathRecalculationInterval + stagger;
        // 直進できる間は経路探索をしない。目標が少し動いただけでも
        // 取り直すと、経路点が毎回先頭へ戻って進みが鈍る。目標が
        // 大きく動いたか、経路を使い切ったときだけ取り直す。
        const float goalShiftX =
            predictedPlayerPosition.x - lastPathGoal_.x;
        const float goalShiftZ =
            predictedPlayerPosition.z - lastPathGoal_.z;
        const bool goalMoved =
            !hasLastPathGoal_ ||
            goalShiftX * goalShiftX + goalShiftZ * goalShiftZ > 1.44f ||
            std::abs(predictedPlayerPosition.y - lastPathGoal_.y) > 0.6f;
        const bool pathExhausted =
            path_.empty() || currentPathIndex_ >= path_.size();
        if (!canWalkToPlayer && (goalMoved || pathExhausted)) {
            RequestPathTo(predictedPlayerPosition);
        }
    }

    // 詰まったら一度下がって横へ回り、経路を取り直す。横方向は
    // 足場の低い側（スロープなら入口側）を選び、角から離れる。
    const auto startBackoff = [this](const VECTOR& forward) {
        const float length = std::sqrt(forward.x * forward.x +
                                       forward.z * forward.z);
        const VECTOR normalizedForward =
            length > 0.001f
                ? VGet(forward.x / length, 0.0f, forward.z / length)
                : VGet(0.0f, 0.0f, 1.0f);
        VECTOR tangent = VGet(normalizedForward.z * detourDirection_, 0.0f,
                              -normalizedForward.x * detourDirection_);
        const VECTOR sideA = VAdd(position_, VScale(tangent, 1.4f));
        const VECTOR sideB = VSub(position_, VScale(tangent, 1.4f));
        const float heightA =
            Arena::SupportHeight(sideA.x, sideA.z, position_.y);
        const float heightB =
            Arena::SupportHeight(sideB.x, sideB.z, position_.y);
        // 下がる先が塞がれている側は選ばない。低い側（入口側）を
        // 優先しつつ、壁へ下がって押し合い続ける形を避ける。
        const float clearance = CurrentStats().moveRadius + 0.05f;
        const bool blockedA = Arena::IsPositionBlockedAtHeight(
            sideA.x, sideA.z, clearance, position_.y);
        const bool blockedB = Arena::IsPositionBlockedAtHeight(
            sideB.x, sideB.z, clearance, position_.y);
        if (blockedA && !blockedB) {
            tangent = VScale(tangent, -1.0f);
        } else if (!blockedA && blockedB) {
            // そのまま下がる。
        } else if (heightB < heightA - 0.05f) {
            tangent = VScale(tangent, -1.0f);
        } else if (std::abs(heightA - heightB) <= 0.05f) {
            detourDirection_ = -detourDirection_;
        }
        backoffDirection_ = VAdd(VScale(normalizedForward, -0.7f), tangent);
        backoffTimer_ =
            0.55f + 0.15f * static_cast<float>(std::min(stuckLevel_, 3));
        path_.clear();
        currentPathIndex_ = 0;
        waypointTimer_ = 0.0f;
        lastTargetDistance_ = -1.0f;
        // 下がり切ってから経路を取り直す。角の位置で取り直すと
        // 同じ入口の端を狙い続けてしまう。
        pathRecalculationTimer_ = backoffTimer_;
    };

    // 経路を辿りつつ、歩ける直線の範囲だけ先のウェイポイントへ近道する。
    // 射線が見えるだけでは近道にしない。崖やスロープ側面を切って
    // 突っかかる原因になるため。
    VECTOR moveTarget = predictedPlayerPosition;
    bool hasPathTarget = false;
    if (!path_.empty() && currentPathIndex_ < path_.size()) {
        while (currentPathIndex_ < path_.size()) {
            const VECTOR waypoint = path_[currentPathIndex_];
            const float offsetX = waypoint.x - position_.x;
            const float offsetZ = waypoint.z - position_.z;
            // 入口の端の経路点は衝突半径の分だけ中心へ届かないことが
            // あるため、到達判定はセル間隔より少し小さめに留める。
            const float arrivalRadius = std::clamp(
                stats.moveRadius + 0.25f, 0.6f, 0.95f);
            if (offsetX * offsetX + offsetZ * offsetZ >
                arrivalRadius * arrivalRadius) {
                break;
            }
            ++currentPathIndex_;
        }
        if (currentPathIndex_ < path_.size()) {
            size_t bestIndex = currentPathIndex_;
            const size_t lastCheckedIndex =
                std::min(path_.size() - 1, currentPathIndex_ + 4);
            for (size_t i = currentPathIndex_; i <= lastCheckedIndex; ++i) {
                // 高さの違う経路点への近道は入口を飛ばす原因になる。
                // スロープは経路点を辿って中央から登らせる。
                if (std::abs(path_[i].y - position_.y) <= 0.5f &&
                    HasWalkableLine(position_, path_[i])) {
                    bestIndex = i;
                }
            }
            currentPathIndex_ = bestIndex;
            moveTarget = path_[bestIndex];
            hasPathTarget = true;
        }
    }
    // 同じ経路点へ長く向かい続けたら、次点へ進めるか取り直す。
    // スロープの縁で経路点に届かず止まり続ける状態を残さない。
    if (hasPathTarget) {
        if (currentPathIndex_ != lastWaypointIndex_) {
            lastWaypointIndex_ = currentPathIndex_;
            waypointTimer_ = 0.0f;
        }
        waypointTimer_ += deltaTime;
        if (waypointTimer_ > 1.6f && backoffTimer_ <= 0.0f) {
            // 次の経路点へ進めると入口を飛ばして側面へ突っ込む。
            // 下がって横へ回り、入口から取り直す。
            ++stuckLevel_;
            startBackoff(VSub(moveTarget, position_));
            hasPathTarget = false;
        }
    } else {
        waypointTimer_ = 0.0f;
    }
    if (canWalkToPlayer && std::abs(toPlayer.y) <= 0.6f) {
        moveTarget = predictedPlayerPosition;
        hasPathTarget = true;
    } else if (navMesh_ != nullptr && !hasPathTarget) {
        // 経路が無くても止まらない。回り込み行動へ切り替える。
        detourTimer_ = std::max(detourTimer_, 0.9f);
    }

    detourTimer_ = std::max(0.0f, detourTimer_ - deltaTime);
    backoffTimer_ = std::max(0.0f, backoffTimer_ - deltaTime);
    strafeFlipTimer_ = std::max(0.0f, strafeFlipTimer_ - deltaTime);
    VECTOR desiredMove = VGet(0.0f, 0.0f, 0.0f);
    if (!isAirborne_) {
        if (backoffTimer_ > 0.0f) {
            // 一度下がって入り直す。スロープ側面や障害物の角で
            // 押し合い続けるより、離れて経路を取り直す方が早い。
            desiredMove = backoffDirection_;
        } else if (detourTimer_ > 0.0f && !canWalkToPlayer && !hasPathTarget) {
            // 経路が無い／壁に擦り続ける場合の代替行動。
            // プレイヤー方向へ少し寄せながら横へ回り込み、経路を取り直す。
            const float length = std::max(playerDistance, 0.001f);
            const VECTOR forward =
                VGet(toPlayer.x / length, 0.0f, toPlayer.z / length);
            const VECTOR side = VGet(forward.z * detourDirection_, 0.0f,
                                     -forward.x * detourDirection_);
            desiredMove = VAdd(VScale(side, 1.0f), VScale(forward, 0.35f));
        } else if (type_ == EnemyType::Shooter && hasSight &&
                   playerDistance <= 19.0f) {
            // 射撃型は間合いを保ち、横へ回り込みながら撃つ機会を狙う。
            const VECTOR toPlayerXZ = VGet(toPlayer.x, 0.0f, toPlayer.z);
            const float length = std::max(playerDistance, 0.001f);
            const VECTOR forward = VScale(toPlayerXZ, 1.0f / length);
            const VECTOR side = VGet(forward.z * strafeDirection_, 0.0f,
                                     -forward.x * strafeDirection_);
            if (playerDistance < 11.0f) {
                desiredMove = VAdd(VScale(forward, -1.0f), VScale(side, 0.45f));
            } else if (playerDistance > 16.0f) {
                desiredMove = VAdd(VScale(forward, 0.7f),
                                   VScale(side, 0.5f));
            } else {
                desiredMove = side;
            }
            // 横移動先が塞がっていたら反対へ回る。壁へ擦り続けない。
            // 反対側も塞がれている場合は反転を繰り返さず、その場で
            // 間合いだけ保つ。反転には間隔を空け、壁際で左右へ
            // 震える動きにならないようにする。
            const float probeDistance = stats.moveRadius + 1.1f;
            const VECTOR ahead = VAdd(
                position_, VScale(side, probeDistance));
            const VECTOR opposite = VSub(
                position_, VScale(side, probeDistance));
            const auto sideBlocked = [this](const VECTOR& point) {
                return Arena::IsPositionBlockedAtHeight(
                           point.x, point.z,
                           CurrentStats().moveRadius + 0.05f,
                           position_.y) ||
                       !HasWalkableLine(position_, point);
            };
            const bool aheadBlocked = sideBlocked(ahead);
            const bool oppositeBlocked = sideBlocked(opposite);
            const bool nearEdge =
                std::abs(position_.x) > Arena::kHalfSize - 3.0f ||
                std::abs(position_.z) > Arena::kHalfSize - 3.0f;
            if (strafeFlipTimer_ <= 0.0f &&
                ((aheadBlocked && !oppositeBlocked) || nearEdge)) {
                strafeDirection_ = -strafeDirection_;
                strafeFlipTimer_ = 0.9f;
            } else if (aheadBlocked && oppositeBlocked) {
                // 両側とも塞がれたら横移動を止め、前後だけ調整する。
                desiredMove.x -= side.x * 0.8f;
                desiredMove.z -= side.z * 0.8f;
            }
        } else if (type_ != EnemyType::Shooter &&
                   playerDistance <= stats.attackRange + 0.6f &&
                   std::abs(toPlayer.y) <= 0.6f) {
            // 攻撃権が無い／クールダウン中は、重なるほど寄らずに
            // 間合いを保ちながら横へ回り込んで順番を待つ。
            const float length = std::max(playerDistance, 0.001f);
            const VECTOR forward =
                VGet(toPlayer.x / length, 0.0f, toPlayer.z / length);
            const VECTOR side = VGet(forward.z * strafeDirection_, 0.0f,
                                     -forward.x * strafeDirection_);
            const float distanceError =
                playerDistance - stats.stopDistance;
            // 囲み位置を分担する。近接系の中で自分の順番を求め、
            // プレイヤーの周囲へ均等に散ってから順番を待つ。
            int slotIndex = 0;
            int slotCount = 0;
            for (const std::unique_ptr<Enemy>& other : neighbors) {
                if (!other || other->IsDead() || other->IsDown() ||
                    other->GetType() == EnemyType::Shooter) {
                    continue;
                }
                // 遠くの敵や別階の敵まで数えると、囲み位置が毎回
                // ずれ、全員が同じ場所へ寄って押し合う。近くで
                // 同じ高さにいる敵だけで分担する。
                const VECTOR otherToPlayer =
                    VSub(playerPosition, other->GetPosition());
                const float otherDistance = std::sqrt(
                    otherToPlayer.x * otherToPlayer.x +
                    otherToPlayer.z * otherToPlayer.z);
                if (other.get() != this &&
                    (otherDistance > stats.attackRange + 5.0f ||
                     std::abs(otherToPlayer.y) > 0.9f)) {
                    continue;
                }
                if (other.get() == this) {
                    slotIndex = slotCount;
                }
                ++slotCount;
            }
            const float slotAngle =
                slotCount > 1
                    ? DX_PI_F * 2.0f * static_cast<float>(slotIndex) /
                          static_cast<float>(slotCount)
                    : std::atan2(-toPlayer.x, -toPlayer.z);
            const float slotRadius = std::max(
                stats.stopDistance,
                stats.moveRadius + playerCapsuleRadius +
                    tuningConfig_->GetValues()
                        .enemy.playerSeparationGap +
                    0.15f);
            const VECTOR slotPosition = VAdd(
                playerPosition,
                VGet(std::sin(slotAngle) * slotRadius, 0.0f,
                     std::cos(slotAngle) * slotRadius));
            const VECTOR toSlot = VSub(slotPosition, position_);
            const float slotDistance = std::sqrt(
                toSlot.x * toSlot.x + toSlot.z * toSlot.z);
            if (slotCount > 1 && slotDistance > 0.45f &&
                HasWalkableLine(position_, slotPosition)) {
                desiredMove = VGet(toSlot.x / slotDistance, 0.0f,
                                   toSlot.z / slotDistance);
            } else {
                desiredMove = VAdd(
                    VScale(side, 0.8f),
                    VScale(forward,
                           std::clamp(distanceError, -0.8f, 0.8f)));
            }
        } else if (playerDistance > stats.stopDistance ||
                   std::abs(toPlayer.y) > 0.6f) {
            // 遠い場合と高さが違う場合はNavMeshの経路（スロープ経由）を辿る。
            const VECTOR toTarget = VSub(moveTarget, position_);
            const float length = std::sqrt(toTarget.x * toTarget.x + toTarget.z * toTarget.z);
            if (length > 0.001f) {
                desiredMove = VGet(toTarget.x / length, 0.0f, toTarget.z / length);
            }
        }
    }

    // 敵同士が重ならないよう、近い相手から離れる力を加える。
    // 下がって入り直している間は分離で打ち消さない。下がる向きが
    // 団子の押しで消えると、角から離れられず詰まり続ける。
    for (const std::unique_ptr<Enemy>& other : neighbors) {
        if (backoffTimer_ > 0.0f) {
            break;
        }
        if (!other || other.get() == this || other->IsDead()) {
            continue;
        }
        const VECTOR difference = VSub(position_, other->GetPosition());
        const float distanceSquared = difference.x * difference.x + difference.z * difference.z;
        // 分離距離は双方の移動半径の和に隙間を足したものにする。
        const float separationRadius = stats.moveRadius +
                                       other->GetMoveRadius() +
                                       tuningConfig_->GetValues()
                                           .enemy.enemySeparationGap;
        if (distanceSquared <= 0.0001f ||
            distanceSquared >= separationRadius * separationRadius ||
            std::abs(difference.y) > 0.8f) {
            continue;
        }
        const float distance = std::sqrt(distanceSquared);
        // 分離が進行方向を丸ごと打ち消して震えないよう上限を付ける。
        const float push = std::min(
            (separationRadius - distance) * kSeparationStrength, 0.85f) /
            distance;
        desiredMove.x += difference.x * push;
        desiredMove.z += difference.z * push;
    }

    const float moveLength =
        std::sqrt(desiredMove.x * desiredMove.x + desiredMove.z * desiredMove.z);
    if (moveLength > 0.001f && backoffTimer_ <= 0.0f) {
        lastDesiredDirection_ =
            VGet(desiredMove.x / moveLength, 0.0f,
                 desiredMove.z / moveLength);
    }
    const bool isMoving = moveLength > 0.0001f && !isAirborne_;
    if (isMoving) {
        if (!isRootMotionEnabled_) {
            // 分離の押しが正規化で消えないよう、長さ1まではそのまま
            // 速度へ反映し、超えた分だけ頭打ちにする。
            const float moveScale =
                std::min(moveLength, 1.0f) / moveLength;
            position_.x += desiredMove.x * moveScale * stats.moveSpeed *
                           deltaTime;
            position_.z += desiredMove.z * moveScale * stats.moveSpeed *
                           deltaTime;
            Arena::ResolveCollision(position_, stats.moveRadius + 0.1f);
        }
        // 見通せない間は進行方向を向き、スロープを登る姿が自然に見えるようにする。
        if (canWalkToPlayer || type_ == EnemyType::Shield ||
            type_ == EnemyType::Boss ||
            (type_ == EnemyType::Shooter && hasSight)) {
            facePlayer();
        } else if (moveLength > 0.001f) {
            const float targetYaw =
                std::atan2(desiredMove.x, desiredMove.z) + DX_PI_F;
            yaw_ = ApproachAngle(yaw_, targetYaw, turnSpeed * deltaTime);
        }
    } else if (!isAirborne_ &&
               (type_ == EnemyType::Shield ||
                type_ == EnemyType::Boss ||
                playerDistance <= stats.attackRange + 1.0f)) {
        // 攻撃権待ちやクールダウンで止まっている間も正面を保つ。
        // 盾持ちが横を向いたまま待つと、盾の意味がなくなる。
        facePlayer();
    }

    // 位置ベースの分離。移動方向の押しだけでは団子が解けないため、
    // 重なった分を弱めに押し戻す。経路を壊さないよう1フレームの
    // 押し戻し量に上限を付ける。
    if (!isAirborne_) {
        const float maxPush = 2.0f * deltaTime + 0.001f;
        for (const std::unique_ptr<Enemy>& other : neighbors) {
            if (!other || other.get() == this || other->IsDead()) {
                continue;
            }
            const VECTOR difference =
                VSub(position_, other->GetPosition());
            if (std::abs(difference.y) > 0.8f) {
                continue;
            }
            const float separationRadius =
                stats.moveRadius + other->GetMoveRadius() +
                tuningConfig_->GetValues().enemy.enemySeparationGap;
            const float distance = std::sqrt(
                difference.x * difference.x +
                difference.z * difference.z);
            if (distance >= separationRadius) {
                continue;
            }
            // 完全に重なった場合は個体ごとに違う向きへ逃がす。
            VECTOR direction;
            if (distance > 0.001f) {
                direction = VGet(difference.x / distance, 0.0f,
                                 difference.z / distance);
            } else {
                const float angle = strafeDirection_ * 1.7f +
                                    position_.x * 0.37f;
                direction = VGet(std::cos(angle), 0.0f, std::sin(angle));
            }
            const float push = std::min(
                (separationRadius - distance) * 0.5f, maxPush);
            position_.x += direction.x * push;
            position_.z += direction.z * push;
        }
        // プレイヤーとも重ならない。攻撃の間合い（停止距離）より
        // 内側へ入ったら押し戻し、体が重なる距離を保たない。
        const VECTOR fromPlayer = VSub(position_, playerPosition);
        if (std::abs(fromPlayer.y) <= 0.9f) {
            const float minimumDistance =
                stats.moveRadius + playerCapsuleRadius +
                tuningConfig_->GetValues().enemy.playerSeparationGap;
            const float distance = std::sqrt(
                fromPlayer.x * fromPlayer.x +
                fromPlayer.z * fromPlayer.z);
            if (distance < minimumDistance) {
                VECTOR direction;
                if (distance > 0.001f) {
                    direction = VGet(fromPlayer.x / distance, 0.0f,
                                     fromPlayer.z / distance);
                } else {
                    direction = VGet(strafeDirection_, 0.0f, 0.0f);
                }
                const float push = std::min(
                    minimumDistance - distance, maxPush * 1.5f);
                position_.x += direction.x * push;
                position_.z += direction.z * push;
            }
        }
        Arena::ResolveCollision(position_, stats.moveRadius + 0.1f);
    }

    // 詰まり検出。動こうとしているのに進んでいない、または目標へ
    // 近づいていない場合は、すぐに下がって横へ回り経路を取り直す。
    // 経路が有効でも入口の角で押し戻され続けることがあるため、
    // 経路の有無で復帰を遅らせない。
    stuckCheckTimer_ += deltaTime;
    if (stuckCheckTimer_ >= 0.5f) {
        const float movedX = position_.x - lastPosition_.x;
        const float movedZ = position_.z - lastPosition_.z;
        const float movedSquared = movedX * movedX + movedZ * movedZ;
        const float targetOffsetX = moveTarget.x - position_.x;
        const float targetOffsetZ = moveTarget.z - position_.z;
        const float targetDistance = std::sqrt(
            targetOffsetX * targetOffsetX + targetOffsetZ * targetOffsetZ);
        const bool isNotProgressing =
            lastTargetDistance_ > 1.0f && targetDistance > 1.0f &&
            targetDistance > lastTargetDistance_ - 0.05f &&
            movedSquared < 0.25f;
        // 囲んで順番を待っている間は、ゆっくり回るだけでも詰まり
        // 扱いにしない。下がって入り直すと囲みが崩れてしまう。
        const bool isWaitingAroundPlayer =
            type_ != EnemyType::Shooter &&
            playerDistance <= stats.attackRange + 0.6f &&
            std::abs(toPlayer.y) <= 0.6f;
        if (isMoving && !isRootMotionEnabled_ && backoffTimer_ <= 0.0f &&
            !isInAttackRange && !isWaitingAroundPlayer &&
            (movedSquared < 0.04f || isNotProgressing) &&
            (playerDistance > stats.stopDistance ||
             std::abs(toPlayer.y) > 0.6f)) {
            ++stuckLevel_;
            startBackoff(lastDesiredDirection_);
            strafeDirection_ = -strafeDirection_;
        } else if (movedSquared >= 0.25f && !isNotProgressing) {
            stuckLevel_ = 0;
        }
        lastPosition_ = position_;
        lastTargetDistance_ = targetDistance;
        stuckCheckTimer_ = 0.0f;
    }

    if (!isAirborne_) {
        // スロープと段差へ追従し、高台から出たら落下する。
        // 通路の下では地面高さが頭上にあるため、そのまま下を通る。
        const float groundHeight = Arena::SupportHeight(
            position_.x, position_.z, position_.y);
        if (groundHeight <= position_.y + 0.55f &&
            groundHeight >= position_.y - 0.9f) {
            position_.y = groundHeight;
        } else if (groundHeight < position_.y - 0.9f) {
            isAirborne_ = true;
            verticalVelocity_ = 0.0f;
        }
    }
    AnimatorParameters parameters;
    parameters.speed = isMoving ? stats.moveSpeed : 0.0f;
    parameters.moveInput = isMoving ? 1.0f : 0.0f;
    parameters.isGrounded = !isAirborne_;
    parameters.hitTrigger = isHitTriggerPending_;
    parameters.isHitReacting = hitReactionTimer_ > 0.0f;
    // WEAKで打ち上がっている間もダウン表示として扱う。
    parameters.isDown = isWeak_ && isAirborne_;
    isHitTriggerPending_ = false;
    UpdateAnimator(deltaTime, parameters);

    UpdateAnimation(deltaTime);
}

void Enemy::Draw(bool isMonochrome) const
{
    const EnemyStats stats = CurrentStats();
    // 影パスではモデル本体だけを描く。輪郭光・盾・予兆・軌跡・
    // 足元の輪まで描くと、影に余分な形が入るうえ描画も二重になる。
    // 反射パスでも、足元の輪・予兆・状態表示はゲーム用マーカーの
    // ため映さない（本体・輪郭線は映す）。
    const bool isShadowCaster = SceneLighting::IsInShadowPass() ||
                                SceneLighting::IsInReflectionPass();
    // 足元の色リングで役割を判別できるようにする。
    const unsigned int typeColor =
        isMonochrome ? GetColor(190, 190, 190)
        : type_ == EnemyType::Shooter
            ? GetColor(0, 225, 200)
            : (type_ == EnemyType::Heavy
                   ? GetColor(255, 150, 42)
                   : (type_ == EnemyType::Shield
                          ? GetColor(255, 210, 80)
                          : (type_ == EnemyType::Boss
                                 ? GetColor(255, 40, 160)
                                 : GetColor(255, 58, 38))));
    constexpr int kRingSegments = 28;
    const float ringRadius = stats.capsuleRadius + 0.4f;
    for (int i = 0; !isShadowCaster && i < kRingSegments; ++i) {
        const float angle0 = DX_PI_F * 2.0f * i / kRingSegments;
        const float angle1 = DX_PI_F * 2.0f * (i + 1) / kRingSegments;
        DrawLine3D(VAdd(position_, VGet(std::cos(angle0) * ringRadius, 0.06f,
                                       std::sin(angle0) * ringRadius)),
                   VAdd(position_, VGet(std::cos(angle1) * ringRadius, 0.06f,
                                       std::sin(angle1) * ringRadius)),
                   typeColor);
    }
    {
        // 攻撃予兆。TPSでは敵から離れて見るため、モーションだけでは
        // 判定の瞬間が読みにくい。地面に実際の判定範囲を示し、予備
        // 動作の進行に合わせて内側から満ちて濃くなる形にする。
        // 判定そのもの（発生タイミング・範囲）はここでは変えない。
        const float telegraphStrength = GetTelegraphStrength();
        if (!isShadowCaster && !isDead_ && attackWindupTimer_ > 0.0f &&
            telegraphStrength > 0.01f) {
            const float progress =
                std::clamp(GetAttackWindupProgress(), 0.0f, 1.0f);
            // 終盤ほど急に強める。序盤は構え、直前は警告として読める。
            const float urgency =
                progress * progress * (3.0f - 2.0f * progress);
            const float strengthRate = std::min(telegraphStrength, 1.5f);
            const unsigned int warningColor =
                isMonochrome ? GetColor(240, 240, 240)
                             : GetColor(255, 48, 40);
            const unsigned int fillColor =
                isMonochrome ? GetColor(210, 210, 210)
                             : GetColor(255, 90, 48);
            const VECTOR facing =
                VGet(-std::sin(yaw_), 0.0f, -std::cos(yaw_));
            const auto drawGroundFan = [&](float radius, float halfAngle,
                                           int alpha) {
                constexpr int kFanSegments = 36;
                VERTEX3D vertices[kFanSegments * 3]{};
                const float centerAngle = std::atan2(facing.z, facing.x);
                for (int i = 0; i < kFanSegments; ++i) {
                    const float rate0 =
                        static_cast<float>(i) / kFanSegments;
                    const float rate1 =
                        static_cast<float>(i + 1) / kFanSegments;
                    const float angle0 =
                        centerAngle - halfAngle + halfAngle * 2.0f * rate0;
                    const float angle1 =
                        centerAngle - halfAngle + halfAngle * 2.0f * rate1;
                    const VECTOR points[3] = {
                        VAdd(position_, VGet(0.0f, 0.045f, 0.0f)),
                        VAdd(position_,
                             VGet(std::cos(angle0) * radius, 0.045f,
                                  std::sin(angle0) * radius)),
                        VAdd(position_,
                             VGet(std::cos(angle1) * radius, 0.045f,
                                  std::sin(angle1) * radius)),
                    };
                    for (int j = 0; j < 3; ++j) {
                        VERTEX3D& vertex = vertices[i * 3 + j];
                        vertex.pos = points[j];
                        vertex.norm = VGet(0.0f, 1.0f, 0.0f);
                        vertex.dif = isMonochrome
                                         ? GetColorU8(215, 215, 215, 255)
                                         : GetColorU8(255, 64, 40, 255);
                        vertex.spc = GetColorU8(0, 0, 0, 0);
                        vertex.u = 0.0f;
                        vertex.v = 0.0f;
                        vertex.su = 0.0f;
                        vertex.sv = 0.0f;
                    }
                }
                SetDrawBlendMode(DX_BLENDMODE_ALPHA,
                                 std::clamp(alpha, 0, 255));
                SetUseBackCulling(FALSE);
                // 半透明の予兆が深度を書くと、後から描くモデルの
                // 足元などが深度テストで消えてしまう。
                SetWriteZBuffer3D(FALSE);
                DrawPolygon3D(vertices, kFanSegments, DX_NONE_GRAPH, FALSE);
                SetWriteZBuffer3D(TRUE);
                SetUseBackCulling(TRUE);
                SetDrawBlendMode(DX_BLENDMODE_NOBLEND, 0);
            };
            if (type_ == EnemyType::Shooter) {
                // 射撃型は弾の通り道を細長い帯で示す。壁の向こうまで
                // 長く引くと誤解を招くため、表示長には上限を置く。
                const float length = 12.0f;
                const float halfWidth = 0.30f + 0.18f * urgency;
                const VECTOR side = VGet(facing.z, 0.0f, -facing.x);
                // 帯は実際の弾の発生位置の真下から引く。発生位置を
                // エディタでずらしたら予兆も一緒に動く。
                const VECTOR shotOrigin = GetShotOriginPosition();
                const VECTOR origin = VGet(shotOrigin.x,
                                           position_.y + 0.05f,
                                           shotOrigin.z);
                const auto drawStrip = [&](float stripLength, int alpha) {
                    const VECTOR end =
                        VAdd(origin, VScale(facing, stripLength));
                    const VECTOR corners[4] = {
                        VAdd(origin, VScale(side, -halfWidth)),
                        VAdd(origin, VScale(side, halfWidth)),
                        VAdd(end, VScale(side, halfWidth)),
                        VAdd(end, VScale(side, -halfWidth)),
                    };
                    VERTEX3D vertices[6]{};
                    const int indices[6] = {0, 1, 2, 0, 2, 3};
                    for (int i = 0; i < 6; ++i) {
                        vertices[i].pos = corners[indices[i]];
                        vertices[i].norm = VGet(0.0f, 1.0f, 0.0f);
                        vertices[i].dif = isMonochrome
                                              ? GetColorU8(215, 215, 215, 255)
                                              : GetColorU8(255, 64, 40, 255);
                        vertices[i].spc = GetColorU8(0, 0, 0, 0);
                        vertices[i].u = 0.0f;
                        vertices[i].v = 0.0f;
                        vertices[i].su = 0.0f;
                        vertices[i].sv = 0.0f;
                    }
                    SetDrawBlendMode(DX_BLENDMODE_ALPHA,
                                     std::clamp(alpha, 0, 255));
                    SetUseBackCulling(FALSE);
                    SetWriteZBuffer3D(FALSE);
                    DrawPolygon3D(vertices, 2, DX_NONE_GRAPH, FALSE);
                    SetWriteZBuffer3D(TRUE);
                    SetUseBackCulling(TRUE);
                    SetDrawBlendMode(DX_BLENDMODE_NOBLEND, 0);
                };
                drawStrip(length, static_cast<int>(
                                      (34.0f + 46.0f * urgency) *
                                      strengthRate));
                drawStrip(length * progress,
                          static_cast<int>((70.0f + 110.0f * urgency) *
                                           strengthRate));
                // 発生位置そのものにも光を置く。弾がどこから出るかを
                // 構えの段階で読み取れて、エディタで発生位置を
                // 合わせるときの目印にもなる。
                SetDrawBlendMode(DX_BLENDMODE_ADD,
                                 static_cast<int>(
                                     (90.0f + 140.0f * urgency) *
                                     strengthRate));
                SetWriteZBuffer3D(FALSE);
                DrawSphere3D(shotOrigin, 0.13f + 0.09f * urgency, 10,
                             isMonochrome ? GetColor(235, 235, 235)
                                          : GetColor(255, 92, 36),
                             GetColor(255, 220, 180), TRUE);
                SetWriteZBuffer3D(TRUE);
                SetDrawBlendMode(DX_BLENDMODE_NOBLEND, 0);
            } else {
                // 近接系の判定は正面の扇（大型・ボスは全周）なので、
                // 予兆も判定とまったく同じ扇で示す。円と扇を重ねると
                // どちらが危険範囲か読めなくなる。
                const float hitRange = GetAttackHitRange();
                const float halfAngle = GetAttackHalfAngleRadians();
                drawGroundFan(hitRange, halfAngle,
                              static_cast<int>((30.0f + 52.0f * urgency) *
                                               strengthRate));
                drawGroundFan(hitRange * progress, halfAngle,
                              static_cast<int>((58.0f + 96.0f * urgency) *
                                               strengthRate));
                // 外周は線を重ねて太く見せ、遠くからでも範囲が読める
                // ようにする。判定直前は白へ寄せて合図にする。
                const unsigned int edgeColor =
                    urgency > 0.82f && !isMonochrome
                        ? GetColor(255, 240, 220)
                        : warningColor;
                SetDrawBlendMode(
                    DX_BLENDMODE_ADD,
                    std::clamp(static_cast<int>(
                                   (120.0f + 120.0f * urgency) *
                                   strengthRate),
                               0, 255));
                constexpr int kEdgeSegments = 40;
                const float centerAngle = std::atan2(facing.z, facing.x);
                for (int ring = 0; ring < 3; ++ring) {
                    const float radius = hitRange - ring * 0.07f;
                    for (int i = 0; i < kEdgeSegments; ++i) {
                        const float angle0 = centerAngle - halfAngle +
                            halfAngle * 2.0f * i / kEdgeSegments;
                        const float angle1 = centerAngle - halfAngle +
                            halfAngle * 2.0f * (i + 1) / kEdgeSegments;
                        DrawLine3D(
                            VAdd(position_,
                                 VGet(std::cos(angle0) * radius, 0.08f,
                                      std::sin(angle0) * radius)),
                            VAdd(position_,
                                 VGet(std::cos(angle1) * radius, 0.08f,
                                      std::sin(angle1) * radius)),
                            ring == 0 ? edgeColor : fillColor);
                    }
                    if (halfAngle < DX_PI_F - 0.01f) {
                        // 扇の両端も線で閉じ、範囲の境目を読めるようにする。
                        for (const float sign : {-1.0f, 1.0f}) {
                            const float angle =
                                centerAngle + sign * halfAngle;
                            DrawLine3D(
                                VAdd(position_, VGet(0.0f, 0.08f, 0.0f)),
                                VAdd(position_,
                                     VGet(std::cos(angle) * radius, 0.08f,
                                          std::sin(angle) * radius)),
                                ring == 0 ? edgeColor : fillColor);
                        }
                    }
                }
                SetDrawBlendMode(DX_BLENDMODE_NOBLEND, 0);
            }
            // 体の周りの警告色の光。地面が見えない位置関係でも、
            // どの敵が攻撃しようとしているか判別できるようにする。
            // ワイヤーフレーム球は当たり判定の可視化と見分けが
            // つかないため、塗りつぶしの発光として描く。モデルを
            // 覆い隠さないよう、線描画のときより薄くする。
            SetDrawBlendMode(
                DX_BLENDMODE_ADD,
                std::clamp(static_cast<int>((20.0f + 64.0f * urgency) *
                                            strengthRate),
                           0, 255));
            // 塗りつぶしの球が深度を書くと、後から描くモデルが
            // 球の範囲だけ消える（射撃敵の下半身が消えた原因）。
            // 発光は深度を読んで隠れるだけにし、書かない。
            SetWriteZBuffer3D(FALSE);
            DrawSphere3D(GetChestPosition(),
                         stats.capsuleRadius * (1.12f + 0.10f * urgency),
                         16, warningColor, fillColor, TRUE);
            SetWriteZBuffer3D(TRUE);
            SetDrawBlendMode(DX_BLENDMODE_NOBLEND, 0);
        }
    }
    // 盾はモデルを描いた後に描く。先に描くと深度を書かない盾の
    // 上へモデルが重なり、盾が盾持ちの後ろにあるように見える。
    // 深度テストは有効のままにするため、建造物が手前にあれば
    // 盾は建造物に隠れ、盾持ち自身よりは手前に出る。
    const auto drawShield = [this, &stats, isMonochrome]() {
        if (type_ == EnemyType::Shield && !isWeak_ && downTimer_ <= 0.0f) {
            // 正面の盾は半透明のもや状に描く。格子状に割った面へ
            // 縁ほど薄く、時間で濃さが揺らぐ明るさを与え、
            // 大きさの違う層を重ねることで、板ではなく霧の膜に
            // 見せる。通常射撃が効かない向きは、明るい縁で示す。
            // 半透明面が深度を書くと後から描くモデルが消えるため、
            // 深度は読むだけにして、描画状態は必ず戻す。
            const EnemyTypeTuning& shieldTuning = TypeTuning();
            const float shieldOpacity = std::clamp(
                shieldTuning.shieldOpacity, 0.0f, 1.0f);
            const float shieldGlowStrength = std::clamp(
                shieldTuning.shieldGlowStrength, 0.0f, 3.0f);
            if (shieldOpacity > 0.001f) {
                const VECTOR facing =
                    VGet(-std::sin(yaw_), 0.0f, -std::cos(yaw_));
                const VECTOR side = VGet(facing.z, 0.0f, -facing.x);
                const VECTOR center = VAdd(
                    VAdd(position_,
                         VScale(facing, stats.capsuleRadius + 0.22f)),
                    VGet(0.0f, stats.capsuleHeight * 0.52f, 0.0f));
                // 大きさ倍率は見た目と受け止める角度の両方に効く。
                const float shieldSizeScale = std::clamp(
                    shieldTuning.shieldSizeScale, 0.2f, 3.0f);
                const float halfWidth = 0.62f * shieldSizeScale;
                const float halfHeight =
                    stats.capsuleHeight * 0.42f * shieldSizeScale;
                // 色1と色2を層・上下位置で混ぜる。モノクロ時は灰色。
                const int red1 = isMonochrome ? 200
                                              : std::clamp(
                                                    shieldTuning.shieldColor.red,
                                                    0, 255);
                const int green1 = isMonochrome
                                       ? 200
                                       : std::clamp(
                                             shieldTuning.shieldColor.green, 0,
                                             255);
                const int blue1 = isMonochrome
                                      ? 200
                                      : std::clamp(
                                            shieldTuning.shieldColor.blue, 0,
                                            255);
                const int red2 = isMonochrome ? 200
                                              : std::clamp(
                                                    shieldTuning.shieldColor2.red,
                                                    0, 255);
                const int green2 = isMonochrome
                                       ? 200
                                       : std::clamp(
                                             shieldTuning.shieldColor2.green, 0,
                                             255);
                const int blue2 = isMonochrome
                                      ? 200
                                      : std::clamp(
                                            shieldTuning.shieldColor2.blue, 0,
                                            255);
                constexpr int kShieldColumns = 8;
                constexpr int kShieldRows = 10;
                constexpr int kShieldLayers = 3;
                // 敵モデルはライティングと影を受ける状態で描かれるが、
                // 水平な盾面は光の向きと合わず暗くなり、濃さを最大に
                // してもほぼ見えなかった。盾は発光として扱い、
                // ライティングと影の受け側を切って描く。描き終わったら
                // 受け側へ戻し、後続のモデル描画に影響させない。
                SceneLighting::SetReceiverEnabled(false);
                SetUseBackCulling(FALSE);
                SetUseZBuffer3D(TRUE);
                SetWriteZBuffer3D(FALSE);
                SetDrawBlendMode(DX_BLENDMODE_ADD, 255);
                for (int layer = 0; layer < kShieldLayers; ++layer) {
                    // 奥の層ほど大きく薄く、手前の層ほど小さく濃くする。
                    const float layerRate =
                        static_cast<float>(layer) /
                        static_cast<float>(kShieldLayers - 1);
                    const float width = halfWidth * (1.10f - 0.18f * layerRate);
                    const float height =
                        halfHeight * (1.08f - 0.14f * layerRate);
                    const VECTOR layerCenter = VAdd(
                        center, VScale(facing, 0.05f * layerRate));
                    const float layerOpacity =
                        shieldOpacity * (0.45f + 0.55f * layerRate);
                    VERTEX3D vertices[kShieldColumns * kShieldRows * 6]{};
                    int vertexIndex = 0;
                    const auto shieldVertex = [&](float rateX, float rateY) {
                        VERTEX3D vertex{};
                        vertex.pos = VAdd(
                            VAdd(layerCenter,
                                 VScale(side, rateX * width)),
                            VGet(0.0f, rateY * height, 0.0f));
                        vertex.norm = facing;
                        // 縁ほど薄くし、場所と時間で濃さを揺らして
                        // もやのむらを作る。
                        const float edgeRate = std::max(
                            0.0f, 1.0f - std::max(std::abs(rateX),
                                                  std::abs(rateY)));
                        const float haze = 0.62f + 0.38f * std::sin(
                            animationTime_ * 2.6f + rateX * 4.2f +
                            rateY * 5.1f + layer * 1.7f);
                        const float alpha = std::clamp(
                            layerOpacity * edgeRate * haze *
                                shieldGlowStrength,
                            0.0f, 1.0f);
                        // 下と奥の層は色1、上と手前の層は色2へ寄せ、
                        // 時間の揺らぎでも混ざり方が移るようにする。
                        const float colorMix = std::clamp(
                            0.5f + rateY * 0.32f +
                                (layerRate - 0.5f) * 0.36f +
                                0.12f * std::sin(animationTime_ * 1.9f +
                                                 rateX * 3.1f),
                            0.0f, 1.0f);
                        const float red =
                            red1 + (red2 - red1) * colorMix;
                        const float green =
                            green1 + (green2 - green1) * colorMix;
                        const float blue =
                            blue1 + (blue2 - blue1) * colorMix;
                        // 加算描画では色の明るさがそのまま濃さになる。
                        vertex.dif = GetColorU8(
                            static_cast<int>(red * alpha),
                            static_cast<int>(green * alpha),
                            static_cast<int>(blue * alpha), 255);
                        vertex.spc = GetColorU8(0, 0, 0, 0);
                        vertex.u = 0.0f;
                        vertex.v = 0.0f;
                        vertex.su = 0.0f;
                        vertex.sv = 0.0f;
                        return vertex;
                    };
                    for (int row = 0; row < kShieldRows; ++row) {
                        const float rateY0 =
                            -1.0f + 2.0f * row / kShieldRows;
                        const float rateY1 =
                            -1.0f + 2.0f * (row + 1) / kShieldRows;
                        for (int column = 0; column < kShieldColumns;
                             ++column) {
                            const float rateX0 =
                                -1.0f + 2.0f * column / kShieldColumns;
                            const float rateX1 =
                                -1.0f +
                                2.0f * (column + 1) / kShieldColumns;
                            vertices[vertexIndex++] =
                                shieldVertex(rateX0, rateY0);
                            vertices[vertexIndex++] =
                                shieldVertex(rateX1, rateY0);
                            vertices[vertexIndex++] =
                                shieldVertex(rateX1, rateY1);
                            vertices[vertexIndex++] =
                                shieldVertex(rateX0, rateY0);
                            vertices[vertexIndex++] =
                                shieldVertex(rateX1, rateY1);
                            vertices[vertexIndex++] =
                                shieldVertex(rateX0, rateY1);
                        }
                    }
                    DrawPolygon3D(vertices,
                                  kShieldColumns * kShieldRows * 2,
                                  DX_NONE_GRAPH, FALSE);
                }
                // 縁は加算の細い光にして、盾の範囲だけ読めるようにする。
                const VECTOR corners[4] = {
                    VAdd(VAdd(center, VScale(side, -halfWidth)),
                         VGet(0.0f, -halfHeight, 0.0f)),
                    VAdd(VAdd(center, VScale(side, halfWidth)),
                         VGet(0.0f, -halfHeight, 0.0f)),
                    VAdd(VAdd(center, VScale(side, halfWidth)),
                         VGet(0.0f, halfHeight, 0.0f)),
                    VAdd(VAdd(center, VScale(side, -halfWidth)),
                         VGet(0.0f, halfHeight, 0.0f)),
                };
                // 縁は2色の中間で引く。
                const unsigned int shieldEdgeColor = GetColor(
                    (red1 + red2) / 2, (green1 + green2) / 2,
                    (blue1 + blue2) / 2);
                SetDrawBlendMode(
                    DX_BLENDMODE_ADD,
                    std::clamp(static_cast<int>(shieldOpacity * 220.0f *
                                                shieldGlowStrength),
                               0, 255));
                for (int i = 0; i < 4; ++i) {
                    DrawLine3D(corners[i], corners[(i + 1) % 4],
                               shieldEdgeColor);
                }
                SetDrawBlendMode(DX_BLENDMODE_NOBLEND, 0);
                SetWriteZBuffer3D(TRUE);
                SetUseZBuffer3D(TRUE);
                SetUseBackCulling(TRUE);
                SceneLighting::SetReceiverEnabled(true);
            }
        }
    };
    {
        // WEAKと大ダウンは、状態が続く間ずっと足元と頭上で示す。
        // 「今が攻めどき」が遠くからでも分かるよう、脈打つ二重の輪にする。
        // VFX量が0のときは出さない（役割リングと頭上表示は残る）。
        const float vfxAmount = std::clamp(
            tuningConfig_->GetValues().shader.vfxAmount, 0.0f, 2.0f);
        if (!isShadowCaster && vfxAmount > 0.01f &&
            (isWeak_ || downTimer_ > 0.0f)) {
            const bool isDown = downTimer_ > 0.0f;
            const unsigned int stateColor =
                isMonochrome ? GetColor(235, 235, 235)
                : isDown     ? GetColor(255, 110, 64)
                             : GetColor(120, 240, 255);
            const float pulse =
                0.5f + 0.5f * std::sin(animationTime_ * 9.0f);
            const int alpha = static_cast<int>(
                std::min(1.0f, vfxAmount) * (150.0f + 80.0f * pulse));
            SetDrawBlendMode(DX_BLENDMODE_ADD, alpha);
            SetWriteZBuffer3D(FALSE);
            constexpr int kStateSegments = 36;
            const float groundRadius =
                stats.capsuleRadius + 0.55f + 0.12f * pulse;
            for (int ringIndex = 0; ringIndex < 2; ++ringIndex) {
                const float radius = groundRadius + ringIndex * 0.28f;
                const float height = 0.07f + ringIndex * 0.05f;
                for (int i = 0; i < kStateSegments; ++i) {
                    // 破線にして回す。実線より状態表示として目に留まる。
                    if (((i + static_cast<int>(animationTime_ * 18.0f)) % 6) >=
                        4) {
                        continue;
                    }
                    const float angle0 =
                        DX_PI_F * 2.0f * i / kStateSegments;
                    const float angle1 =
                        DX_PI_F * 2.0f * (i + 1) / kStateSegments;
                    DrawLine3D(
                        VAdd(position_,
                             VGet(std::cos(angle0) * radius, height,
                                  std::sin(angle0) * radius)),
                        VAdd(position_,
                             VGet(std::cos(angle1) * radius, height,
                                  std::sin(angle1) * radius)),
                        ringIndex == 0
                            ? stateColor
                            : (isMonochrome ? GetColor(210, 210, 210)
                                            : GetColor(255, 246, 220)));
                }
            }
            {
                // 頭上に輪を出し、追撃の合図にする。大ダウンでは残り
                // 時間の分だけ輪が残り、終わり際が一目で分かる。
                const VECTOR center = VAdd(
                    position_, VGet(0.0f, GetModelTopOffset() + 0.55f, 0.0f));
                const float headRadius = 0.62f + 0.14f * pulse;
                const int visibleSegments =
                    isDown ? std::max(
                                 1, static_cast<int>(
                                        kStateSegments *
                                        GetDownRemainingRate()))
                           : kStateSegments;
                for (int i = 0; i < visibleSegments; ++i) {
                    const float angle0 =
                        DX_PI_F * 2.0f * i / kStateSegments;
                    const float angle1 =
                        DX_PI_F * 2.0f * (i + 1) / kStateSegments;
                    DrawLine3D(
                        VAdd(center, VGet(std::cos(angle0) * headRadius, 0.0f,
                                          std::sin(angle0) * headRadius)),
                        VAdd(center, VGet(std::cos(angle1) * headRadius, 0.0f,
                                          std::sin(angle1) * headRadius)),
                        isMonochrome ? GetColor(240, 240, 240)
                        : isDown     ? GetColor(255, 220, 90)
                                     : GetColor(140, 245, 255));
                }
            }
            SetWriteZBuffer3D(TRUE);
            SetDrawBlendMode(DX_BLENDMODE_NOBLEND, 0);
        }
    }
    if (!isDead_ && hitFlashTimer_ > 0.0f) {
        // 被弾した瞬間だけ暖色に光らせる。全身を白い球で覆うと
        // モデルとコインが見えなくなるため、薄く小さく短くする。
        const VECTOR center = GetChestPosition();
        const float flashRate = std::clamp(hitFlashTimer_ / 0.14f, 0.0f, 1.0f);
        // モノクロ中は暖色にせず、白飛びしない薄い灰色に留める。
        SetDrawBlendMode(
            DX_BLENDMODE_ADD,
            static_cast<int>((isMonochrome ? 55.0f : 95.0f) * flashRate));
        SetWriteZBuffer3D(FALSE);
        DrawSphere3D(center, stats.capsuleRadius * 0.82f, 12,
                     isMonochrome ? GetColor(235, 235, 235)
                                  : GetColor(255, 226, 170),
                     isMonochrome ? GetColor(190, 190, 190)
                                  : GetColor(255, 190, 110),
                     TRUE);
        SetWriteZBuffer3D(TRUE);
        SetDrawBlendMode(DX_BLENDMODE_NOBLEND, 0);
    }
    const EnemyTypeTuning& typeTuning = TypeTuningFor(*tuningConfig_, type_);
    const VECTOR forward = VGet(std::sin(yaw_), 0.0f, std::cos(yaw_));
    const VECTOR right = VGet(forward.z, 0.0f, -forward.x);
    VECTOR drawPosition = position_;
    drawPosition = VAdd(drawPosition, VScale(right, typeTuning.offset.x));
    drawPosition.y += typeTuning.offset.y;
    // 倒れた姿勢では立ち姿勢向けの上下調整の分だけ浮くことがあるため、
    // 死亡モーションの進行に合わせて接地補正を効かせる。
    drawPosition.y += DeathGroundOffsetY();
    drawPosition.y += DownGroundOffsetY();
    drawPosition = VAdd(drawPosition, VScale(forward, typeTuning.offset.z));
    drawPosition = VAdd(drawPosition, rootMotionCorrection_);
    // アニメーション側スケルトンの単位違いで装着前後で大きさが
    // 変わらないよう、描画倍率へ補正を掛ける。カプセルと頭上表示は
    // 静止ポーズの実寸×Scaleで求めるため、補正後の見た目と合う。
    float modelScale = stats.modelScale * AnimationScaleCorrection();
    if (!std::isfinite(modelScale) || modelScale <= 0.0f) {
        // 異常値で描くとモデルが消えるため、設定Scaleへ戻す。
        modelScale = std::isfinite(stats.modelScale) &&
                             stats.modelScale > 0.0f
                         ? stats.modelScale
                         : 1.0f;
    }
    // 最終描画倍率と位置、見えない場合の理由を種類ごとに1回だけ
    // 残す。次に見えない報告があったとき、この行だけで倍率・位置・
    // ハンドルのどれが原因か分かるようにする。
    {
        static bool loggedDrawState[8] = {};
        const size_t typeIndex = static_cast<size_t>(type_);
        if (typeIndex < 8 && !loggedDrawState[typeIndex]) {
            loggedDrawState[typeIndex] = true;
            EnsureModelBounds();
            const AnimationBoneMatch& currentMatch =
                animationClips_[static_cast<size_t>(currentAnimation_)]
                    .boneMatch;
            // 見た目の身長は、メッシュ範囲×最終描画倍率だけでは
            // 足りない。アニメーション骨による拡大分（近接・射撃は
            // 約80倍）を含めないと、ステージに合う大きさで見えて
            // いる敵を身長4cm級と誤判定してしまう。
            const float boneExpansion =
                currentMatch.isExpansionMeasured &&
                        std::isfinite(
                            currentMatch.attachedBoneExpansion) &&
                        currentMatch.attachedBoneExpansion > 0.0f
                    ? currentMatch.attachedBoneExpansion
                    : 1.0f;
            const float visualHeight =
                ModelBounds::VisualHeight(
                    modelBounds_, modelScale,
                    ModelPitchOffsetDegrees() * DX_PI_F / 180.0f,
                    ModelRollOffsetDegrees() * DX_PI_F / 180.0f) *
                boneExpansion;
            const char* reason =
                (directAnimationModelHandle_ == -1 &&
                 modelHandle_ == -1)
                    ? "モデルハンドル無し（代替表示）"
                    : !modelBounds_.isValid
                          ? "実寸測定不可（倍率は設定値のまま）"
                          : visualHeight < 0.2f
                                ? "小さすぎて見えない可能性"
                                : visualHeight > 8.0f
                                      ? "大きすぎて画面を覆う可能性"
                                      : "描画倍率は正常範囲";
            DebugLog::Write(
                "Enemy: 描画状態 type=%d configuredScale=%.6f "
                "animationCorrection=%.4f finalScale=%.6f "
                "visualHeight=%.3f boundsValid=%s "
                "boundsSize=%.3f,%.3f,%.3f "
                "drawPosition=%.2f,%.2f,%.2f "
                "modelHandle=%d directHandle=%d "
                "attachedIndex=%d poseChecked=%s poseValid=%s "
                "poseFallback=%s attachedHips=%.3f,%.3f,%.3f "
                "restHips=%.3f,%.3f,%.3f spreadRatio=%.4f "
                "hipsOffsetRate=%.4f frameScaleRatio=%.4f "
                "boneExpansion=%.4f animSlot=%d animTime=%.3f "
                "animTotal=%.3f blendRate=%.3f nameCheck=%s "
                "poseChange=%.4f poseStatic=%s "
                "pitch=%.1f roll=%.1f yaw=%.1f reason=%s\n",
                static_cast<int>(type_), stats.modelScale,
                AnimationScaleCorrection(), modelScale, visualHeight,
                modelBounds_.isValid ? "YES" : "NO",
                modelBounds_.maximum.x - modelBounds_.minimum.x,
                modelBounds_.maximum.y - modelBounds_.minimum.y,
                modelBounds_.maximum.z - modelBounds_.minimum.z,
                drawPosition.x, drawPosition.y, drawPosition.z,
                modelHandle_, directAnimationModelHandle_,
                attachedAnimationIndex_,
                currentMatch.isPoseChecked ? "YES" : "NO",
                currentMatch.isPoseValid ? "YES" : "NO",
                currentMatch.isPoseChecked && !currentMatch.isPoseValid
                    ? "YES（静止ポーズ）"
                    : "NO",
                currentMatch.attachedHipsModelPosition.x,
                currentMatch.attachedHipsModelPosition.y,
                currentMatch.attachedHipsModelPosition.z,
                currentMatch.restHipsModelPosition.x,
                currentMatch.restHipsModelPosition.y,
                currentMatch.restHipsModelPosition.z,
                currentMatch.boneSpreadRatio,
                currentMatch.hipsOffsetRate,
                currentMatch.frameScaleRatio, boneExpansion,
                static_cast<int>(currentAnimation_), animationTime_,
                attachedAnimationTotalTime_, blendRate_,
                currentMatch.attachWithNameCheck ? "YES" : "NO",
                currentMatch.poseChangeRate,
                currentMatch.isPoseStatic ? "YES" : "NO",
                ModelPitchOffsetDegrees(), ModelRollOffsetDegrees(),
                ModelYawOffsetDegrees(), reason);
        }
    }
    const float modelYaw =
        yaw_ + ModelYawOffsetDegrees() * DX_PI_F / 180.0f;
    // 横倒し補正。ヨーより先にモデル空間で回すため、敵が向きを
    // 変えても起き上がり方が変わらない。設定は毎フレーム読むので
    // エディタで変えると実行中の敵へそのまま反映される。
    const float modelPitch =
        ModelPitchOffsetDegrees() * DX_PI_F / 180.0f;
    const float modelRoll =
        ModelRollOffsetDegrees() * DX_PI_F / 180.0f;
    // WIPEOUT中は拡大した像の加算描画を省く。モノクロの階調で
    // 十分読めるため、モデル描画を1回分減らして軽くする。
    const float rimStrength =
        isMonochrome || SceneLighting::IsInShadowPass()
            ? 0.0f
            : std::clamp(
                  tuningConfig_->GetValues().lights.modelRimLightStrength,
                  0.0f, 1.5f);
    const float modelBrightness = std::clamp(
        typeTuning.modelBrightness, 0.05f, 2.0f);
    // 障害物に隠れている割合。3分の1ほど隠れたら、壁越しに
    // シルエットを出して位置が分かるようにする。半分以上を
    // 条件にすると、柱や台の向こうで上半身が見えている敵に
    // 出なかった。WIPEOUT中と死亡時は出さない。
    const auto& uiTuning = tuningConfig_->GetValues().ui;
    const float occludedRate =
        (!isMonochrome && !SceneLighting::IsInShadowPass() &&
         !SceneLighting::IsInReflectionPass() && !isDead_ &&
         uiTuning.showOccludedOutline &&
         uiTuning.occludedOutlineStrength > 0.01f)
            ? Arena::OccludedRateFromCamera(GetCameraPosition(),
                                            position_,
                                            stats.capsuleHeight,
                                            stats.capsuleRadius)
            : 0.0f;
    const auto drawWithRim = [this, rimStrength, modelScale, modelYaw,
                              modelPitch, modelRoll, modelBrightness,
                              isMonochrome, occludedRate, &uiTuning,
                              &drawPosition](int handle,
                                             float extraPitchRadians) {
        const auto setModelMatrix = [&](float scale) {
            MV1SetMatrix(handle, ModelBounds::ComposeModelMatrix(
                                     drawPosition, scale,
                                     modelPitch + extraPitchRadians,
                                     modelYaw, modelRoll));
        };
        setModelMatrix(modelScale);
        SceneLighting::ApplyModelShadowFloor(
            handle, tuningConfig_->GetValues(), modelBrightness);
        // WIPEOUT中は白黒映画のように、明暗を残したモノクロで描く。
        // 輪郭光の加算描画も含め、破棄時に元の色へ戻る。
        const SceneLighting::ScopedModelMonochrome monochrome(
            isMonochrome ? handle : -1);
        (void)monochrome; // 破棄時に元の色へ戻すための保持。
        SetUseBackCulling(FALSE);
        const bool toonShaderAvailable =
            !isMonochrome && !SceneLighting::IsInShadowPass() &&
            SceneLighting::IsToonShaderAvailable(
                handle, tuningConfig_->GetValues());
        // 輪郭光は輪郭線より先に描く。後に描くと加算された像が
        // 輪郭線を覆って消してしまう。段階シェーディングが使える
        // 場合は輪郭光もシェーダー側で出すため、拡大像は省く。
        if (rimStrength > 0.01f && !toonShaderAvailable) {
            setModelMatrix(modelScale * 1.018f);
            SetDrawBlendMode(DX_BLENDMODE_ADD,
                             static_cast<int>(rimStrength *
                                              modelBrightness * 36.0f));
            // 輪郭光は少し拡大して先に描くため、深度を書くと
            // 本体の描画が深度テストで消えてしまう。
            SetWriteZBuffer3D(FALSE);
            MV1DrawModel(handle);
            SetWriteZBuffer3D(TRUE);
            setModelMatrix(modelScale);
            SetDrawBlendMode(DX_BLENDMODE_NOBLEND, 0);
        }
        // トゥーンの輪郭線。本体よりわずかに拡大した像を輪郭色で
        // 先に描き、本体で内側を覆って縁だけを残す。WIPEOUT中と
        // 影パスでは描かない。盾のもやはこの後で従来どおり描く。
        const float toonOutlineFactor =
            isMonochrome || SceneLighting::IsInShadowPass()
                ? 1.0f
                : SceneLighting::ToonOutlineScaleFactor(
                      tuningConfig_->GetValues());
        if (toonOutlineFactor > 1.0f &&
            !SceneLighting::DrawToonOutlineModel(
                handle, tuningConfig_->GetValues(), 255)) {
            setModelMatrix(modelScale * toonOutlineFactor);
            SceneLighting::BeginToonOutline(tuningConfig_->GetValues(),
                                            255);
            MV1DrawModel(handle);
            SceneLighting::EndToonOutline();
            setModelMatrix(modelScale);
        }
        if (isMonochrome || SceneLighting::IsInShadowPass()) {
            // ソフトシャドウの深度パスでは深度シェーダーで描く。
            // それ以外は通常のモデル描画になる。
            SceneLighting::DrawShadowCasterModel(handle);
        } else {
            SceneLighting::DrawToonModel(handle,
                                         tuningConfig_->GetValues(),
                                         modelBrightness, 255);
            SetDrawBlendMode(DX_BLENDMODE_NOBLEND, 0);
        }
        // 本体の上へソフトシャドウを乗算で重ねる。盾のもやと
        // 攻撃軌跡はこの後で従来どおり描く。
        SceneLighting::DrawSoftShadowOverlayModel(handle, 255);
        // 遮蔽率は9点サンプルの離散値のため、閾値で二値に切り替える
        // と境界付近でシルエットが点滅して見える。遮蔽率に応じて
        // 滑らかに濃くし、境界でも明るさが跳ねないようにする。
        const float occludedFade = std::clamp(
            (occludedRate - 0.18f) / 0.42f, 0.0f, 1.0f);
        const float occludedSmooth =
            occludedFade * occludedFade * (3.0f - 2.0f * occludedFade);
        if (occludedSmooth > 0.01f) {
            // 隠れ表示。少し拡大した像を深度テストなしで加算し、
            // 障害物の向こうでも色のシルエットとして読めるようにする。
            // 深度は書かず、ブレンド・明るさ・深度設定は全て戻す。
            const TuningColor& outlineColor = uiTuning.occludedEnemyColor;
            setModelMatrix(modelScale * 1.035f);
            // シルエットは発光として描く。ライティングと影を受ける
            // 状態のままだと、暗い側のモデルでは加算してもほぼ
            // 見えなかった（盾のもやと同じ理由）。描き終わったら
            // 受け側へ戻す。
            SetDrawBright(outlineColor.red, outlineColor.green,
                          outlineColor.blue);
            SetDrawBlendMode(
                DX_BLENDMODE_ADD,
                static_cast<int>(std::clamp(
                    uiTuning.occludedOutlineStrength *
                        occludedSmooth * 150.0f,
                    0.0f, 255.0f)));
            SetUseZBuffer3D(FALSE);
            SetWriteZBuffer3D(FALSE);
            SceneLighting::SetReceiverEnabled(false);
            MV1DrawModel(handle);
            SceneLighting::SetReceiverEnabled(true);
            SetWriteZBuffer3D(TRUE);
            SetUseZBuffer3D(TRUE);
            SetDrawBlendMode(DX_BLENDMODE_NOBLEND, 0);
            SetDrawBright(255, 255, 255);
            setModelMatrix(modelScale);
        }
        SetUseBackCulling(TRUE);
    };
    if (directAnimationModelHandle_ != -1) {
        drawWithRim(directAnimationModelHandle_, 0.0f);
        if (!SceneLighting::IsInShadowPass() &&
            !SceneLighting::IsInReflectionPass()) {
            drawShield();
            DrawAttackTrail(directAnimationModelHandle_, isMonochrome);
        }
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
        // 薄い板ポリゴンの両面表示のため裏面カリングを切る。
        drawWithRim(modelHandle_, pitch);
        if (!SceneLighting::IsInShadowPass() &&
            !SceneLighting::IsInReflectionPass()) {
            drawShield();
            DrawAttackTrail(modelHandle_, isMonochrome);
        }
        return;
    }

    // モデルが無い環境でも敵の位置が分かるよう、箱のワイヤーフレームで代替する。
    const float kHalfWidth = stats.capsuleRadius + 0.1f;
    const float kHeight = stats.capsuleHeight;
    const unsigned int color =
        isMonochrome ? GetColor(200, 200, 200)
        : isWeak_    ? GetColor(255, 226, 190)
                     : typeColor;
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
    // 代替の線描画を深度テクスチャへ書くと影が壊れるため、
    // 影パスでは描かない。
    if (!SceneLighting::IsInShadowPass()) {
        for (const auto& edge : kEdges) {
            DrawLine3D(corners[edge[0]], corners[edge[1]], color);
        }
    }
    if (!SceneLighting::IsInShadowPass() &&
        !SceneLighting::IsInReflectionPass()) {
        drawShield();
        DrawAttackTrail(-1, isMonochrome);
    }
}

void Enemy::DrawAttackTrail(int modelHandle, bool isMonochrome) const
{
    const EnemyTypeTuning& typeTuning = TypeTuning();
    const bool isAttackingNow = attackAnimationTimer_ > 0.0f;
    // WIPEOUT中・死亡時・射撃型・設定オフでは軌跡を出さない。
    // 予兆の地面円とは役割を分け、こちらは振りの動きだけを見せる。
    if (isMonochrome || isDead_ || type_ == EnemyType::Shooter ||
        !typeTuning.attackTrailEnabled ||
        typeTuning.attackTrailOpacity <= 0.01f) {
        attackTrailSamples_.clear();
        wasAttackMotionPlaying_ = isAttackingNow;
        return;
    }
    if (isAttackingNow && !wasAttackMotionPlaying_) {
        // 新しい攻撃の軌跡は前の攻撃とつながない。
        attackTrailSamples_.clear();
    }
    wasAttackMotionPlaying_ = isAttackingNow;

    const float lifetime = std::clamp(
        typeTuning.attackTrailLifetimeSeconds, 0.05f, 1.0f);
    const float now = attackTrailClockSeconds_;
    while (!attackTrailSamples_.empty() &&
           now - attackTrailSamples_.front().timeSeconds > lifetime) {
        attackTrailSamples_.erase(attackTrailSamples_.begin());
    }

    if (isAttackingNow) {
        // 手・指・武器のフレームを探す。モデルが変わったら探し直す。
        // 左右どちらの手も探しておくので、手の選択を変えると
        // 実行中でも次の攻撃からその手の軌跡になる。
        if (trailFrameModelHandle_ != modelHandle) {
            trailFrameModelHandle_ = modelHandle;
            trailRightHandFrameIndex_ = -2;
            trailLeftHandFrameIndex_ = -2;
            trailRightFingerFrameIndex_ = -2;
            trailLeftFingerFrameIndex_ = -2;
            trailWeaponFrameIndex_ = -2;
            trailRightFootFrameIndex_ = -2;
            trailLeftFootFrameIndex_ = -2;
            trailRightToeFrameIndex_ = -2;
            trailLeftToeFrameIndex_ = -2;
        }
        if (trailHandSelection_ != typeTuning.attackTrailHand) {
            // 手を切り替えたら、反対の手の軌跡と帯をつながない。
            trailHandSelection_ = typeTuning.attackTrailHand;
            attackTrailSamples_.clear();
        }
        const auto searchFrame =
            [modelHandle](std::initializer_list<const char*> candidates) {
                if (modelHandle == -1) {
                    return -1;
                }
                for (const char* candidate : candidates) {
                    const int frameIndex =
                        MV1SearchFrame(modelHandle, candidate);
                    if (frameIndex >= 0) {
                        return frameIndex;
                    }
                }
                return -1;
            };
        if (trailRightHandFrameIndex_ == -2) {
            trailRightHandFrameIndex_ = searchFrame(
                {"mixamorig:RightHand", "RightHand", "J_Bip_R_Hand",
                 "右手首", "Hand_R", "R_Hand", "Right_Hand", "right_hand",
                 "hand_r", "Bip01 R Hand"});
        }
        if (trailLeftHandFrameIndex_ == -2) {
            trailLeftHandFrameIndex_ = searchFrame(
                {"mixamorig:LeftHand", "LeftHand", "J_Bip_L_Hand",
                 "左手首", "Hand_L", "L_Hand", "Left_Hand", "left_hand",
                 "hand_l", "Bip01 L Hand"});
        }
        if (trailRightFingerFrameIndex_ == -2) {
            trailRightFingerFrameIndex_ = searchFrame(
                {"mixamorig:RightHandMiddle1", "RightHandMiddle1",
                 "J_Bip_R_Middle1", "mixamorig:RightHandIndex1",
                 "RightHandIndex1", "J_Bip_R_Index1"});
        }
        if (trailLeftFingerFrameIndex_ == -2) {
            trailLeftFingerFrameIndex_ = searchFrame(
                {"mixamorig:LeftHandMiddle1", "LeftHandMiddle1",
                 "J_Bip_L_Middle1", "mixamorig:LeftHandIndex1",
                 "LeftHandIndex1", "J_Bip_L_Index1"});
        }
        if (trailWeaponFrameIndex_ == -2) {
            trailWeaponFrameIndex_ = searchFrame(
                {"Weapon", "weapon", "Sword", "sword", "Blade", "Knife",
                 "Axe", "Club", "Mace", "Hammer", "武器", "右手武器",
                 "左手武器"});
        }
        if (trailRightFootFrameIndex_ == -2) {
            trailRightFootFrameIndex_ = searchFrame(
                {"mixamorig:RightFoot", "RightFoot", "J_Bip_R_Foot",
                 "右足首", "Foot_R", "R_Foot", "Right_Foot", "right_foot",
                 "foot_r", "Bip01 R Foot", "mixamorig:RightLeg",
                 "RightLeg"});
        }
        if (trailLeftFootFrameIndex_ == -2) {
            trailLeftFootFrameIndex_ = searchFrame(
                {"mixamorig:LeftFoot", "LeftFoot", "J_Bip_L_Foot",
                 "左足首", "Foot_L", "L_Foot", "Left_Foot", "left_foot",
                 "foot_l", "Bip01 L Foot", "mixamorig:LeftLeg",
                 "LeftLeg"});
        }
        if (trailRightToeFrameIndex_ == -2) {
            trailRightToeFrameIndex_ = searchFrame(
                {"mixamorig:RightToeBase", "RightToeBase",
                 "J_Bip_R_ToeBase", "右つま先", "Toe_R", "R_Toe",
                 "mixamorig:RightToe_End", "RightToe_End"});
        }
        if (trailLeftToeFrameIndex_ == -2) {
            trailLeftToeFrameIndex_ = searchFrame(
                {"mixamorig:LeftToeBase", "LeftToeBase",
                 "J_Bip_L_ToeBase", "左つま先", "Toe_L", "L_Toe",
                 "mixamorig:LeftToe_End", "LeftToe_End"});
        }
        const auto framePosition = [modelHandle](int frameIndex,
                                                 VECTOR& position) {
            if (modelHandle == -1 || frameIndex < 0) {
                return false;
            }
            const MATRIX matrix =
                MV1GetFrameLocalWorldMatrix(modelHandle, frameIndex);
            position = VGet(matrix.m[3][0], matrix.m[3][1],
                            matrix.m[3][2]);
            return std::isfinite(position.x) &&
                   std::isfinite(position.y) &&
                   std::isfinite(position.z);
        };
        const VECTOR facing = VGet(-std::sin(yaw_), 0.0f, -std::cos(yaw_));
        // 軌跡を付ける部位。autoは右手優先、right / leftはその手、
        // autoFootは右足優先、rightFoot / leftFootはその足を使う。
        // 見つからなければ反対側へ落とす。足を選ぶと蹴り
        // モーションでも軌跡が出る。
        const bool useFoot =
            typeTuning.attackTrailHand == "autoFoot" ||
            typeTuning.attackTrailHand == "rightFoot" ||
            typeTuning.attackTrailHand == "leftFoot";
        const bool preferLeft =
            typeTuning.attackTrailHand == "left" ||
            typeTuning.attackTrailHand == "leftFoot";
        VECTOR rightHandPosition{};
        VECTOR leftHandPosition{};
        const bool hasRightHand =
            framePosition(trailRightHandFrameIndex_, rightHandPosition);
        const bool hasLeftHand =
            framePosition(trailLeftHandFrameIndex_, leftHandPosition);
        VECTOR rightFootPosition{};
        VECTOR leftFootPosition{};
        const bool hasRightFoot =
            framePosition(trailRightFootFrameIndex_, rightFootPosition);
        const bool hasLeftFoot =
            framePosition(trailLeftFootFrameIndex_, leftFootPosition);
        const bool useLeftHand =
            preferLeft ? hasLeftHand : !hasRightHand && hasLeftHand;
        const bool useLeftFoot =
            preferLeft ? hasLeftFoot : !hasRightFoot && hasLeftFoot;
        const bool hasHand = hasRightHand || hasLeftHand;
        const bool hasFoot = hasRightFoot || hasLeftFoot;
        const VECTOR handPosition =
            useLeftHand ? leftHandPosition : rightHandPosition;
        const VECTOR footPosition =
            useLeftFoot ? leftFootPosition : rightFootPosition;
        VECTOR basePosition{};
        VECTOR tipDirection = facing;
        VECTOR weaponPosition{};
        // 足を明示的に選んだ場合は、武器フレームより足を優先する。
        const bool hasWeaponFrame =
            !useFoot && typeTuning.attackTrailHasWeapon &&
            framePosition(trailWeaponFrameIndex_, weaponPosition);
        if (useFoot && hasFoot) {
            basePosition = footPosition;
            VECTOR toePosition{};
            if (framePosition(useLeftFoot
                                  ? trailLeftToeFrameIndex_
                                  : trailRightToeFrameIndex_,
                              toePosition) &&
                VSize(VSub(toePosition, footPosition)) > 0.02f) {
                // つま先方向が素足の先端になる。
                tipDirection = VNorm(VSub(toePosition, footPosition));
            }
        } else if (!useFoot && hasHand) {
            basePosition = handPosition;
            VECTOR fingerPosition{};
            if (framePosition(useLeftHand
                                  ? trailLeftFingerFrameIndex_
                                  : trailRightFingerFrameIndex_,
                              fingerPosition) &&
                VSize(VSub(fingerPosition, handPosition)) > 0.02f) {
                // 指先方向が素手の先端、武器持ちでは刃の向きの基準。
                tipDirection = VNorm(VSub(fingerPosition, handPosition));
            }
        }
        if (hasWeaponFrame) {
            // 武器持ちでは武器フレームが優先で、手の選択は
            // 武器フレームが無いときにだけ効く。
            if (hasHand &&
                VSize(VSub(weaponPosition, handPosition)) > 0.05f) {
                tipDirection =
                    VNorm(VSub(weaponPosition, handPosition));
            }
            basePosition = weaponPosition;
        } else if (!(useFoot && hasFoot) &&
                   !(!useFoot && hasHand)) {
            // ボーンが見つからないモデルでも振りが見えるよう、
            // 予備動作の進行で横へ振る位置を基準にする。
            // 左選択では左側から振り始めるよう左右を反転する。
            // 足選択では足元の高さで振る。
            const float progress =
                std::clamp(GetAttackWindupProgress(), 0.0f, 1.0f);
            const VECTOR side = VGet(facing.z, 0.0f, -facing.x);
            const float handSign = preferLeft ? -1.0f : 1.0f;
            const VECTOR anchor = useFoot
                                      ? VAdd(position_,
                                             VGet(0.0f, 0.25f, 0.0f))
                                      : GetChestPosition();
            basePosition = VAdd(
                anchor,
                VAdd(VScale(facing, 0.55f),
                     VScale(side,
                            handSign * (0.7f - 1.4f * progress))));
            tipDirection = facing;
        }
        // 体格の大きい種類ほど軌跡も大きくなるよう高さで比例させる。
        const float bodyScale = std::clamp(
            CurrentStats().capsuleHeight / 1.85f, 0.6f, 2.0f);
        const float reach = std::clamp(
                                 typeTuning.attackTrailReachMeters, 0.05f,
                                 3.0f) *
                             std::clamp(typeTuning.attackTrailWidthScale,
                                        0.1f, 3.0f) *
                             bodyScale;
        const VECTOR tipPosition =
            VAdd(basePosition, VScale(tipDirection, reach));
        // 振りの速さで濃さを決める。予備動作の遅い動きでは薄く、
        // 振り下ろしの速い区間ほど濃くなる。判定直前はさらに強める。
        float intensity = 0.25f;
        if (!attackTrailSamples_.empty()) {
            const AttackTrailSample& last = attackTrailSamples_.back();
            const float elapsed = now - last.timeSeconds;
            if (elapsed > 0.001f) {
                const float speed =
                    VSize(VSub(tipPosition, last.outer)) / elapsed;
                intensity = std::clamp(speed / 7.0f, 0.08f, 1.0f);
            }
        }
        const float urgency =
            attackWindupTimer_ > 0.0f
                ? std::clamp(GetAttackWindupProgress(), 0.0f, 1.0f)
                : 1.0f;
        intensity *= 0.35f + 0.65f * urgency;
        const bool isFarFromLast =
            attackTrailSamples_.empty() ||
            VSize(VSub(tipPosition,
                       attackTrailSamples_.back().outer)) > 0.03f ||
            now - attackTrailSamples_.back().timeSeconds > 1.0f / 30.0f;
        if (isFarFromLast) {
            if (!attackTrailSamples_.empty() &&
                VSize(VSub(tipPosition,
                           attackTrailSamples_.back().outer)) > 2.5f) {
                // 位置が跳んだ場合は帯をつながない。
                attackTrailSamples_.clear();
            }
            attackTrailSamples_.push_back(
                {basePosition, tipPosition, now, intensity});
            constexpr size_t kMaxTrailSamples = 48;
            while (attackTrailSamples_.size() > kMaxTrailSamples) {
                attackTrailSamples_.erase(attackTrailSamples_.begin());
            }
        }
    }

    if (attackTrailSamples_.size() < 2) {
        return;
    }
    const TuningColor& color = typeTuning.attackTrailColor;
    const float opacity =
        std::clamp(typeTuning.attackTrailOpacity, 0.0f, 1.5f);
    SetUseBackCulling(FALSE);
    SetWriteZBuffer3D(FALSE);
    for (size_t i = 1; i < attackTrailSamples_.size(); ++i) {
        const AttackTrailSample& previous = attackTrailSamples_[i - 1];
        const AttackTrailSample& current = attackTrailSamples_[i];
        // 古い点ほど薄くし、帯の尾が消えていくようにする。
        const float ageRate = std::clamp(
            1.0f - (now - current.timeSeconds) / lifetime, 0.0f, 1.0f);
        const float alpha = 200.0f * opacity * current.intensity *
                            ageRate * ageRate;
        if (alpha < 2.0f) {
            continue;
        }
        const VECTOR corners[4] = {previous.inner, previous.outer,
                                   current.outer, current.inner};
        VERTEX3D vertices[6]{};
        const int indices[6] = {0, 1, 2, 0, 2, 3};
        for (int j = 0; j < 6; ++j) {
            vertices[j].pos = corners[indices[j]];
            vertices[j].norm = VGet(0.0f, 1.0f, 0.0f);
            vertices[j].dif = GetColorU8(
                static_cast<unsigned char>(std::clamp(color.red, 0, 255)),
                static_cast<unsigned char>(
                    std::clamp(color.green, 0, 255)),
                static_cast<unsigned char>(
                    std::clamp(color.blue, 0, 255)),
                255);
            vertices[j].spc = GetColorU8(0, 0, 0, 0);
            vertices[j].u = 0.0f;
            vertices[j].v = 0.0f;
            vertices[j].su = 0.0f;
            vertices[j].sv = 0.0f;
        }
        SetDrawBlendMode(
            DX_BLENDMODE_ADD,
            std::clamp(static_cast<int>(alpha), 0, 255));
        DrawPolygon3D(vertices, 2, DX_NONE_GRAPH, FALSE);
    }
    SetWriteZBuffer3D(TRUE);
    SetDrawBlendMode(DX_BLENDMODE_NOBLEND, 0);
    SetUseBackCulling(TRUE);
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

bool Enemy::ConsumeAttackStart()
{
    const bool wasPending = isAttackStartPending_;
    isAttackStartPending_ = false;
    return wasPending && !isDead_;
}

bool Enemy::ConsumeDownRecover()
{
    const bool wasPending = isDownRecoverPending_;
    isDownRecoverPending_ = false;
    return wasPending && !isDead_;
}

void Enemy::EnsureModelBounds() const
{
    const int handle = directAnimationModelHandle_ != -1
                           ? directAnimationModelHandle_
                           : modelHandle_;
    if (handle == boundsModelHandle_) {
        return;
    }
    boundsModelHandle_ = handle;
    // 実寸は複製元モデルで決まるため、種類（複製元）ごとに1回だけ
    // 測って共有する。出現のたびに全メッシュを測り直さない。
    // キーはAssetManagerが所有し続けるハンドルだけを使う。
    const int cacheKey = directAnimationModelHandle_ != -1
                             ? directAnimationModelHandle_
                             : baseModelHandle_;
    static std::unordered_map<int, ModelBounds::Bounds> boundsCache;
    const auto cached = boundsCache.find(cacheKey);
    if (cacheKey != -1 && cached != boundsCache.end()) {
        modelBounds_ = cached->second;
        return;
    }
    modelBounds_ = ModelBounds::Measure(handle);
    if (!modelBounds_.isValid && handle != modelHandle_) {
        // アニメーション専用モデルにメッシュが無い場合は本体で測る。
        modelBounds_ = ModelBounds::Measure(modelHandle_);
    }
    if (cacheKey != -1) {
        boundsCache.emplace(cacheKey, modelBounds_);
    }
}

void Enemy::PreloadAllTypes(AssetManager& assetManager,
                            const TuningConfig& tuningConfig)
{
    // 種類ごとに1体だけ仮生成し、モデル・アニメーション・テクスチャの
    // 読み込みとボーン照合・姿勢検証・実寸測定を済ませる。結果は
    // 各キャッシュへ残るため、実際の出現時は複製と初期化だけになる。
    // 仮生成した個体はこの場で破棄し、戦闘へは出さない。
    const EnemyType types[] = {EnemyType::Melee, EnemyType::Shooter,
                               EnemyType::Heavy, EnemyType::Shield,
                               EnemyType::Boss};
    for (const EnemyType type : types) {
        Enemy preload(assetManager, VGet(0.0f, -100.0f, 0.0f), type,
                      tuningConfig);
        preload.EnsureModelBounds();
        // WIPEOUTのモノクロ複製もここで済ませ、演出開始の瞬間に
        // 大きなテクスチャをまとめて複製して固まらないようにする。
        SceneLighting::PrewarmMonochromeTextures(preload.modelHandle_);
        SceneLighting::PrewarmMonochromeTextures(
            preload.directAnimationModelHandle_);
        // 全スロットを一度付けて、アタッチ側の初回処理も済ませる。
        const EnemyAnimation animations[] = {
            EnemyAnimation::Idle, EnemyAnimation::Move,
            EnemyAnimation::Attack, EnemyAnimation::Hit,
            EnemyAnimation::Down, EnemyAnimation::Death};
        for (const EnemyAnimation animation : animations) {
            preload.PlayAnimation(animation, true, 0.0f, 1.0f, true);
        }
    }
    DebugLog::Write("Enemy: 全種類の事前読み込み完了\n");
}

EnemyDetail::Stats Enemy::CurrentStats() const
{
    EnemyStats stats = GetStats(type_, *tuningConfig_);
    const EnemyTypeTuning& tuning = TypeTuningFor(*tuningConfig_, type_);
    // 移動判定は被弾カプセルと分ける。実寸カプセルは頭・翼・武器
    // まで含んで太くなり、そのまま壁・台・スロープ側面の押し出しや
    // 敵同士の分離に使うと、入口で引っ掛かり、団子になって押し合い、
    // 経路どおりに動けなくなる。移動側だけ種類ごとの上限にし、
    // 見た目の大きさと被弾判定はそのまま残す。エディタで移動半径を
    // 入れた種類はその値で固定する（0は自動）。
    const auto applyMoveRadius = [this, &tuning](EnemyStats& target) {
        if (tuning.moveRadius > 0.0f) {
            target.moveRadius =
                std::clamp(tuning.moveRadius, 0.15f, 1.5f);
            return;
        }
        const float automaticCap = type_ == EnemyType::Boss    ? 0.85f
                                   : type_ == EnemyType::Heavy ? 0.80f
                                                               : 0.50f;
        target.moveRadius =
            std::clamp(std::min(target.capsuleRadius, automaticCap),
                       0.15f, automaticCap);
    };
    applyMoveRadius(stats);
    if (!tuning.capsuleAutoFit) {
        return stats;
    }
    EnsureModelBounds();
    if (!modelBounds_.isValid) {
        return stats;
    }
    // 描画倍率は設定Scaleそのまま使う。実寸からの自動フィットで
    // 倍率を上書きすると、測定のずれがそのまま不可視化につながる
    // ため、カプセルと頭上表示だけ実寸へ合わせる。
    const ModelBounds::FittedCapsule fitted = ModelBounds::Fit(
        modelBounds_, stats.modelScale, tuning.offset.y,
        stats.capsuleRadius, stats.capsuleHeight,
        ModelPitchOffsetDegrees() * DX_PI_F / 180.0f,
        ModelRollOffsetDegrees() * DX_PI_F / 180.0f);
    const float radiusDelta = fitted.radius - stats.capsuleRadius;
    stats.capsuleRadius = fitted.radius;
    stats.capsuleHeight = fitted.height;
    applyMoveRadius(stats);
    if (type_ != EnemyType::Shooter) {
        // 間合いも体の太さへ追従させ、大きいモデルへめり込まない。
        stats.stopDistance = std::max(0.8f, stats.stopDistance + radiusDelta);
        stats.attackRange = std::max(stats.stopDistance,
                                     stats.attackRange + radiusDelta);
    }
    return stats;
}

float Enemy::GetModelTopOffset() const
{
    const EnemyStats stats = CurrentStats();
    EnsureModelBounds();
    if (!modelBounds_.isValid) {
        return stats.capsuleHeight;
    }
    const EnemyTypeTuning& tuning = TypeTuningFor(*tuningConfig_, type_);
    return ModelBounds::Fit(modelBounds_, stats.modelScale, tuning.offset.y,
                            stats.capsuleRadius, stats.capsuleHeight,
                            ModelPitchOffsetDegrees() * DX_PI_F / 180.0f,
                            ModelRollOffsetDegrees() * DX_PI_F / 180.0f)
        .topOffset;
}

VECTOR Enemy::GetOverheadPosition() const
{
    const EnemyStats stats = CurrentStats();
    const EnemyTypeTuning& tuning = TypeTuningFor(*tuningConfig_, type_);
    EnsureModelBounds();
    const ModelBounds::FittedCapsule fitted = ModelBounds::Fit(
        modelBounds_, stats.modelScale, tuning.offset.y,
        stats.capsuleRadius, stats.capsuleHeight,
        ModelPitchOffsetDegrees() * DX_PI_F / 180.0f,
        ModelRollOffsetDegrees() * DX_PI_F / 180.0f);
    const VECTOR forward = VGet(std::sin(yaw_), 0.0f, std::cos(yaw_));
    const VECTOR right = VGet(forward.z, 0.0f, -forward.x);
    VECTOR position = position_;
    position = VAdd(position, VScale(right, tuning.offset.x +
                                                fitted.centerOffsetX));
    position = VAdd(position, VScale(forward, tuning.offset.z +
                                                  fitted.centerOffsetZ));
    position.y += fitted.topOffset;
    return position;
}

float Enemy::GetAttackDamage() const
{
    return CurrentStats().attackDamage *
           tuningConfig_->GetValues().gameplay.enemyDamageScale;
}

float Enemy::GetAttackRange() const
{
    return CurrentStats().attackRange;
}

float Enemy::GetAttackHitRange() const
{
    // 振り下ろしの届く距離。デバッグ表示のリングと実際の判定で
    // 同じ値を使い、表示より外で当たる食い違いをなくす。
    switch (type_) {
    case EnemyType::Boss:
        return 4.4f;
    case EnemyType::Heavy:
        return 3.7f;
    default:
        return 2.7f;
    }
}

float Enemy::GetAttackHalfAngleRadians() const
{
    const float configured = TypeTuning().attackHalfAngleDegrees;
    if (configured > 0.0f) {
        return std::clamp(configured, 10.0f, 180.0f) * DX_PI_F / 180.0f;
    }
    // 自動: 大型・ボスは衝撃波として全周、近接・盾持ちは正面±70度。
    if (type_ == EnemyType::Heavy || type_ == EnemyType::Boss ||
        type_ == EnemyType::Shooter) {
        return DX_PI_F;
    }
    return 70.0f * DX_PI_F / 180.0f;
}

bool Enemy::IsPlayerInAttackHitArea(const VECTOR& playerPosition) const
{
    const VECTOR difference = VSub(playerPosition, position_);
    const float horizontalDistance =
        std::sqrt(difference.x * difference.x +
                  difference.z * difference.z);
    if (horizontalDistance > GetAttackHitRange() ||
        std::abs(difference.y) >= 1.1f) {
        return false;
    }
    const float halfAngle = GetAttackHalfAngleRadians();
    if (halfAngle >= DX_PI_F - 0.01f || horizontalDistance <= 0.001f) {
        return true;
    }
    // 振りの見た目どおり正面の扇だけ当てる。真後ろでは当たらない。
    const float facingDifference = std::abs(NormalizeAngle(
        std::atan2(difference.x, difference.z) + DX_PI_F - yaw_));
    return facingDifference <= halfAngle;
}

float Enemy::GetTelegraphStrength() const
{
    return std::clamp(
        tuningConfig_->GetValues().gameplay.enemyTelegraphStrength, 0.0f,
        2.0f);
}

float Enemy::GetCapsuleRadius() const
{
    return CurrentStats().capsuleRadius;
}

float Enemy::GetMoveRadius() const
{
    return CurrentStats().moveRadius;
}

float Enemy::GetHeight() const
{
    return CurrentStats().capsuleHeight;
}

VECTOR Enemy::GetCapsuleBottom() const
{
    // 中心線は半径分だけ内側に置き、カプセル全体が足元から頭まで届く。
    return VAdd(position_, VGet(0.0f, GetCapsuleRadius(), 0.0f));
}

VECTOR Enemy::GetCapsuleTop() const
{
    return VAdd(position_,
                VGet(0.0f, GetHeight() - GetCapsuleRadius(), 0.0f));
}

float Enemy::RaycastCapsule(const VECTOR& origin,
                            const VECTOR& direction) const
{
    const VECTOR bottom = GetCapsuleBottom();
    const VECTOR top = GetCapsuleTop();
    const float radius = GetCapsuleRadius();
    const VECTOR axis = VSub(top, bottom);
    const float axisLengthSquared = VDot(axis, axis);
    const VECTOR toOrigin = VSub(origin, bottom);
    // 起点がカプセル内なら距離0として扱う。
    {
        const float rate = axisLengthSquared > 0.0f
                               ? std::clamp(VDot(toOrigin, axis) /
                                                axisLengthSquared,
                                            0.0f, 1.0f)
                               : 0.0f;
        const VECTOR closest = VAdd(bottom, VScale(axis, rate));
        const VECTOR difference = VSub(origin, closest);
        if (VDot(difference, difference) <= radius * radius) {
            return 0.0f;
        }
    }
    float bestDistance = -1.0f;
    const auto consider = [&bestDistance](float distance) {
        if (distance >= 0.0f &&
            (bestDistance < 0.0f || distance < bestDistance)) {
            bestDistance = distance;
        }
    };
    // 両端の球。
    for (const VECTOR& center : {bottom, top}) {
        const VECTOR toCenter = VSub(center, origin);
        const float projection = VDot(toCenter, direction);
        if (projection < 0.0f) {
            continue;
        }
        const float distanceSquared =
            VDot(toCenter, toCenter) - projection * projection;
        if (distanceSquared <= radius * radius) {
            consider(projection -
                     std::sqrt(radius * radius - distanceSquared));
        }
    }
    // 中心線まわりの円柱部分。軸方向の成分を除いた2次方程式を解く。
    if (axisLengthSquared > 0.0f) {
        const VECTOR axisUnit =
            VScale(axis, 1.0f / std::sqrt(axisLengthSquared));
        const float directionAlongAxis = VDot(direction, axisUnit);
        const VECTOR directionPerpendicular =
            VSub(direction, VScale(axisUnit, directionAlongAxis));
        const float originAlongAxis = VDot(toOrigin, axisUnit);
        const VECTOR originPerpendicular =
            VSub(toOrigin, VScale(axisUnit, originAlongAxis));
        const float a = VDot(directionPerpendicular, directionPerpendicular);
        if (a > 0.000001f) {
            const float b = VDot(directionPerpendicular, originPerpendicular);
            const float c = VDot(originPerpendicular, originPerpendicular) -
                            radius * radius;
            const float discriminant = b * b - a * c;
            if (discriminant >= 0.0f) {
                const float distance =
                    (-b - std::sqrt(discriminant)) / a;
                const float alongAxis =
                    originAlongAxis + directionAlongAxis * distance;
                const float axisLength = std::sqrt(axisLengthSquared);
                if (distance >= 0.0f && alongAxis >= 0.0f &&
                    alongAxis <= axisLength) {
                    consider(distance);
                }
            }
        }
    }
    return bestDistance;
}

VECTOR Enemy::GetChestPosition() const
{
    return VAdd(position_, VGet(0.0f, GetModelTopOffset() * 0.55f, 0.0f));
}

VECTOR Enemy::GetBodyCenterPosition() const
{
    // 被弾カプセルの中心線の中点。モデル実寸に追従するカプセルを
    // 基準にするため、大きい敵でも小さい敵でも体の中心を指す。
    const VECTOR bottom = GetCapsuleBottom();
    const VECTOR top = GetCapsuleTop();
    return VScale(VAdd(bottom, top), 0.5f);
}

VECTOR Enemy::GetShotOriginPosition() const
{
    const EnemyTypeTuning& typeTuning = TypeTuning();
    VECTOR basePosition = GetChestPosition();
    if (typeTuning.shotOriginUseHand) {
        // 手ボーンの現在位置を基準にする。描画で決まった行列を使う
        // ため、モーションやモデル差し替えにそのまま追従する。
        const int modelHandle = directAnimationModelHandle_ != -1
                                    ? directAnimationModelHandle_
                                    : modelHandle_;
        if (modelHandle != -1) {
            if (shotFrameModelHandle_ != modelHandle) {
                shotFrameModelHandle_ = modelHandle;
                shotRightHandFrameIndex_ = -2;
                shotLeftHandFrameIndex_ = -2;
            }
            const auto searchFrame =
                [modelHandle](
                    std::initializer_list<const char*> candidates) {
                    for (const char* candidate : candidates) {
                        const int frameIndex =
                            MV1SearchFrame(modelHandle, candidate);
                        if (frameIndex >= 0) {
                            return frameIndex;
                        }
                    }
                    return -1;
                };
            if (shotRightHandFrameIndex_ == -2) {
                shotRightHandFrameIndex_ = searchFrame(
                    {"mixamorig:RightHand", "RightHand", "J_Bip_R_Hand",
                     "右手首", "Hand_R", "R_Hand", "Right_Hand",
                     "right_hand", "hand_r", "Bip01 R Hand"});
            }
            if (shotLeftHandFrameIndex_ == -2) {
                shotLeftHandFrameIndex_ = searchFrame(
                    {"mixamorig:LeftHand", "LeftHand", "J_Bip_L_Hand",
                     "左手首", "Hand_L", "L_Hand", "Left_Hand",
                     "left_hand", "hand_l", "Bip01 L Hand"});
            }
            const auto framePosition = [modelHandle](int frameIndex,
                                                     VECTOR& position) {
                if (frameIndex < 0) {
                    return false;
                }
                const MATRIX matrix =
                    MV1GetFrameLocalWorldMatrix(modelHandle, frameIndex);
                position = VGet(matrix.m[3][0], matrix.m[3][1],
                                matrix.m[3][2]);
                return std::isfinite(position.x) &&
                       std::isfinite(position.y) &&
                       std::isfinite(position.z);
            };
            VECTOR rightHandPosition{};
            VECTOR leftHandPosition{};
            const bool hasRightHand =
                framePosition(shotRightHandFrameIndex_, rightHandPosition);
            const bool hasLeftHand =
                framePosition(shotLeftHandFrameIndex_, leftHandPosition);
            // 手の選択は攻撃の軌跡と共通。自動は右手優先で、選んだ
            // 手が無ければ反対の手へ落とす。
            const bool preferLeftHand =
                typeTuning.attackTrailHand == "left" ||
                typeTuning.attackTrailHand == "leftFoot";
            const bool useLeftHand =
                preferLeftHand ? hasLeftHand
                               : !hasRightHand && hasLeftHand;
            if (hasRightHand || hasLeftHand) {
                const VECTOR handPosition =
                    useLeftHand ? leftHandPosition : rightHandPosition;
                // まだ一度も描画されていないと行列が原点のままの
                // ことがある。敵の近くにあるときだけ手として使う。
                const float offsetX = handPosition.x - position_.x;
                const float offsetY = handPosition.y - position_.y;
                const float offsetZ = handPosition.z - position_.z;
                if (offsetX * offsetX + offsetZ * offsetZ < 9.0f &&
                    offsetY > -1.0f && offsetY < 3.5f) {
                    basePosition = handPosition;
                }
            }
        }
    }
    // ずれは敵の向き基準。xは敵から見て右、zは正面方向。
    const VECTOR facing = VGet(-std::sin(yaw_), 0.0f, -std::cos(yaw_));
    const VECTOR right = VGet(-facing.z, 0.0f, facing.x);
    VECTOR origin = basePosition;
    origin = VAdd(origin, VScale(right, typeTuning.shotOriginOffset.x));
    origin.y += typeTuning.shotOriginOffset.y;
    origin = VAdd(origin, VScale(facing, typeTuning.shotOriginOffset.z));
    return origin;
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
        downTimer_ = 0.0f;
        downDuration_ = 0.0f;
        attackWindupTimer_ = 0.0f;
        attackAnimationTimer_ = 0.0f;
        isAttackHitPending_ = false;
        isShotPending_ = false;
        hitReactionTimer_ = 0.0f;
        // 倒した一撃の被弾フラッシュ球を死亡モーション中へ残さない。
        hitFlashTimer_ = 0.0f;
        isHitTriggerPending_ = false;
        // 死亡スロットが使える場合だけ、クリップを最後まで再生する
        // 時間ぶんモデルを残す。短い上限で切ると、長い死亡モーション
        // が途中で消えてしまう。ウェーブ進行とWIPEOUTはこの再生が
        // 終わってから進む。異常に長いクリップだけ安全上限で止める。
        deathTimer_ = std::min(
            ClipDurationSeconds(EnemyAnimation::Death), 12.0f);
        deathDuration_ = deathTimer_;
        verticalVelocity_ = 0.0f;
        // 空中で倒れても死亡アニメーションは足元の高さで再生する。
        position_.y =
            Arena::SupportHeight(position_.x, position_.z, position_.y);
        return true;
    }
    // 被弾リアクション。攻撃の予備動作や打ち上げ中は姿勢を奪わない。
    if (attackAnimationTimer_ <= 0.0f && !isAirborne_ &&
        downTimer_ <= 0.0f) {
        hitReactionTimer_ = 0.35f;
        isHitTriggerPending_ = true;
    }
    AddWeakGauge(weakGain);
    if (isWeak_ && type_ == EnemyType::Boss) {
        // ボスは打ち上がらない。WEAK満タンで大ダウンになる。
        if (downTimer_ <= 0.0f) {
            ApplyDown(3.0f);
        }
    } else if (isWeak_) {
        Launch();
    }
    return false;
}

void Enemy::ApplyKnockback(const VECTOR& direction, float speed)
{
    if (speed <= 0.0f) {
        return;
    }
    VECTOR horizontal = VGet(direction.x, 0.0f, direction.z);
    const float length = VSize(horizontal);
    if (length <= 0.001f) {
        return;
    }
    horizontal = VScale(horizontal, 1.0f / length);
    // 重い種類は動きにくく、ボスはほとんど動かない。攻撃の予備動作中は
    // 判定の位置がずれないよう、さらに抑える。
    float weightScale = 1.0f;
    switch (type_) {
    case EnemyType::Heavy: weightScale = 0.45f; break;
    case EnemyType::Shield: weightScale = 0.65f; break;
    case EnemyType::Boss: weightScale = 0.12f; break;
    default: break;
    }
    if (attackAnimationTimer_ > 0.0f && !isDead_) {
        weightScale *= 0.35f;
    }
    knockbackVelocity_.x += horizontal.x * speed * weightScale;
    knockbackVelocity_.z += horizontal.z * speed * weightScale;
    // 連打で際限なく加速しないよう上限を置く。
    const float knockbackSpeed = VSize(knockbackVelocity_);
    constexpr float kMaxKnockbackSpeed = 7.0f;
    if (knockbackSpeed > kMaxKnockbackSpeed) {
        knockbackVelocity_ =
            VScale(knockbackVelocity_, kMaxKnockbackSpeed / knockbackSpeed);
    }
}

bool Enemy::IsShieldBlocking(const VECTOR& fromPosition) const
{
    if (type_ != EnemyType::Shield || isDead_ || isWeak_ ||
        downTimer_ > 0.0f || isAirborne_) {
        return false;
    }
    // モデルの正面は yaw の逆向き（facePlayer の π 補正と対応）。
    const VECTOR facing = VGet(-std::sin(yaw_), 0.0f, -std::cos(yaw_));
    VECTOR toAttacker = VSub(fromPosition, position_);
    toAttacker.y = 0.0f;
    const float length = VSize(toAttacker);
    if (length <= 0.001f) {
        return true;
    }
    // 正面の範囲だけ盾で受け止める。背後からは通常どおり効く。
    // 角度は盾の大きさ倍率に比例させ、見た目と判定を合わせる。
    // 倍率1で従来どおり正面±60度、上限は±85度まで。
    const float shieldSizeScale = std::clamp(
        TypeTuning().shieldSizeScale, 0.2f, 3.0f);
    const float halfAngleDegrees =
        std::min(60.0f * shieldSizeScale, 85.0f);
    const float cosThreshold =
        std::cos(halfAngleDegrees * DX_PI_F / 180.0f);
    return VDot(facing, VScale(toAttacker, 1.0f / length)) >
           cosThreshold;
}

void Enemy::ApplyDown(float durationSeconds)
{
    if (isDead_ || durationSeconds <= 0.0f) {
        return;
    }
    if (durationSeconds >= downTimer_) {
        downDuration_ = durationSeconds;
    }
    downTimer_ = std::max(downTimer_, durationSeconds);
    attackWindupTimer_ = 0.0f;
    attackAnimationTimer_ = 0.0f;
    isAttackHitPending_ = false;
    isShotPending_ = false;
    isAirborne_ = false;
    verticalVelocity_ = 0.0f;
}

void Enemy::AddWeakGauge(float weakGain)
{
    if (isDead_ || isWeak_) {
        return;
    }
    weakGauge_ = std::min(100.0f, weakGauge_ + weakGain * CurrentStats().weakGainScale);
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
    verticalVelocity_ = CurrentStats().launchVelocity;
    attackWindupTimer_ = 0.0f;
    attackAnimationTimer_ = 0.0f;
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
