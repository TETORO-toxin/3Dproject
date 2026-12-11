#include "Enemy.h"
#include "Log.h"
#include "../Sys/Assets.h"
#include <cmath>
#include <algorithm>
#include <string>
#include <iostream>
#include <cstdio>
#ifdef _WIN32
#include <windows.h>
#endif
#include "NavMesh.h"
#include <vector>


static float NormalizeAngle(float a)
{
    while (a > 3.14159265f) a -= 6.2831853f;
    while (a < -3.14159265f) a += 6.2831853f;
    return a;
}

static float ApproachAngle(float current, float target, float maxDelta)
{
    float diff = NormalizeAngle(target - current);
    if (diff > maxDelta) diff = maxDelta;
    if (diff < -maxDelta) diff = -maxDelta;
    return NormalizeAngle(current + diff);
}

// DXLib functions used: MV1LoadModel, MV1SetPosition, MV1SetRotationXYZ, MV1DrawModel,
// MV1DeleteModel, MV1AttachAnim, MV1GetAttachAnimTotalTime, MV1SetAttachAnimTime,
// MV1DetachAnim

Enemy::Enemy(const VECTOR& pos)
    : pos_(pos)
{
    // try to load base model: prefer NX, fall back to mirai
    LogMsg("Enemy: constructor start");
    // Use AssetsMgr to obtain a duplicated instance of the shared base model.
    AssetsMgr& am = GetAssetsMgr();
    modelHandle_ = am.CreateEnemyModelInstance();
    if (modelHandle_ >= 0) {
        LogMsg(std::string("Enemy: created duplicated base model (handle=") + std::to_string(modelHandle_) + ")");
    } else {
        LogMsg("Enemy: failed to create duplicated base model from shared assets");
    }
    // scale down base model for visual size
    if (modelHandle_ >= 0) {
        MV1SetScale(modelHandle_, VGet(0.04f, 0.04f, 0.04f));
    }
    // load animations
    LoadAnimations();
    // default playback speed: make move animation slightly faster
    SetAnimationSpeed("move", 30.0f);
    attachedAnimAttachIndex_ = -1;
    currentAnim_ = "idle";
    animTime_ = 0.0f;
    animLoop_ = true;
    yaw_ = 0.0f;
    moveSpeed_ = 3.5f;
    targetPos_ = pos_;
    // start idle if model loaded
    if (modelHandle_ >= 0) PlayAnimation("idle", true);
}

void Enemy::RequestPathTo(const VECTOR& goal)
{
    if (!navMesh_) return;
    // If the goal cell is not walkable, find the nearest walkable cell and request
    // a path to that cell instead. This prevents freezing pursuit when the target
    // (player) stands on an impassable node ? enemy will approach as close as
    // possible rather than stop chasing entirely.
    int gx, gz;
    VECTOR adjustedGoal = goal;
    if (navMesh_->WorldToCell(goal, gx, gz)) {
        if (!navMesh_->IsWalkable(gx, gz)) {
            const int maxRadius = 10; // search up to this many cells away
            bool found = false;
            for (int r = 1; r <= maxRadius && !found; ++r) {
                for (int dx = -r; dx <= r && !found; ++dx) {
                    for (int dz = -r; dz <= r && !found; ++dz) {
                        // only consider cells on current ring (chebyshev distance)
                        if ((std::max)(std::abs(dx), std::abs(dz)) != r) continue;
                        int cx = gx + dx;
                        int cz = gz + dz;
                        if (navMesh_->IsWalkable(cx, cz)) {
                            adjustedGoal = navMesh_->CellToWorld(cx, cz);
                            found = true;
                        }
                    }
                }
            }
            // if none found within radius, adjustedGoal remains original and FindPath
            // will likely return empty; that's acceptable fallback.
        }
    }

    path_ = navMesh_->FindPath(pos_, adjustedGoal);
    currentPathIndex_ = 0;
}

bool Enemy::HasLineOfSight(const VECTOR& a, const VECTOR& b) const
{
    // If no NavMesh available, assume visible
    if (!navMesh_) return true;

    // sample along segment a->b and ensure sampled cells are walkable
    const int samples = 8;
    for (int i = 1; i < samples; ++i) {
        float t = (float)i / (float)samples;
        VECTOR p = VGet(a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, a.z + (b.z - a.z) * t);
        int cx, cz;
        if (!navMesh_->WorldToCell(p, cx, cz)) return false;
        if (!navMesh_->IsWalkable(cx, cz)) return false;
    }
    return true;
}

Enemy::~Enemy()
{
    // delete loaded models if owned
    // modelHandle_ is a duplicated instance created via AssetsMgr::CreateEnemyModelInstance
    if (modelHandle_ >= 0) MV1DeleteModel(modelHandle_);
    // animModelHandles_ store shared cached handles from AssetsMgr; do NOT delete them here.
}

void Enemy::Update(float dt)
{
    Update(dt, {}, targetPos_);
}

void Enemy::Update(float dt, const std::vector<Enemy*>& neighbors, const VECTOR& playerPos)
{
    if (dead_) return;

    if (attackCooldownTimer_ > 0.0f) attackCooldownTimer_ = (std::max)(0.0f, attackCooldownTimer_ - dt);

    // Airborne vertical physics. Landing without a follow-up resets WEAK.
    if (airborne) {
        velY -= 9.8f * dt;
        pos_.y += velY * dt;
        if (pos_.y <= 0.0f) {
            pos_.y = 0.0f;
            airborne = false;
            velY = 0.0f;
            isWeak = false;
            weakGauge = 0.0f;
        }
    }

    if (attachedAnimAttachIndex_ == -1 && modelHandle_ >= 0 && !currentAnim_.empty()) {
        PlayAnimation(currentAnim_, animLoop_);
    }

    VECTOR toPlayer = VSub(playerPos, pos_);
    const float playerDistXZ = sqrtf(toPlayer.x * toPlayer.x + toPlayer.z * toPlayer.z);
    auto facePlayer = [&]() {
        if (playerDistXZ <= 0.001f) return;
        float targetYaw = atan2f(toPlayer.x, toPlayer.z) + 3.14159265f;
        yaw_ = ApproachAngle(yaw_, targetYaw, turnSpeed_ * dt);
    };

    // Attack: clear wind-up, then one pending hit for SceneMgr to resolve.
    if (attackWindupTimer_ > 0.0f) {
        attackWindupTimer_ -= dt;
        facePlayer();
        if (attackWindupTimer_ <= 0.0f) {
            attackWindupTimer_ = 0.0f;
            attackHitPending_ = true;
            attackCooldownTimer_ = 1.6f;
            if (currentAnim_ != "idle") PlayAnimation("idle", true);
        }
        UpdateAnimation(dt);
        return;
    }
    if (!airborne && playerDistXZ <= 2.45f && attackCooldownTimer_ <= 0.0f) {
        attackWindupTimer_ = 0.45f;
        facePlayer();
        PlayAnimation("attack", false);
        UpdateAnimation(dt);
        return;
    }

    pathRecalcTimer_ -= dt;
    if (navMesh_ && pathRecalcTimer_ <= 0.0f && !airborne) {
        pathRecalcTimer_ = 0.2f;
        RequestPathTo(targetPos_);
    }

    // Follow the NavMesh path; only cut directly to the player with line of sight.
    VECTOR moveTarget = targetPos_;
    if (!path_.empty() && currentPathIndex_ < (int)path_.size()) {
        while (currentPathIndex_ < (int)path_.size()) {
            VECTOR wp = path_[currentPathIndex_];
            float dx = wp.x - pos_.x;
            float dz = wp.z - pos_.z;
            if (dx * dx + dz * dz > 0.36f) break;
            ++currentPathIndex_;
        }
        if (currentPathIndex_ < (int)path_.size()) {
            int bestIndex = currentPathIndex_;
            const int lastIndex = (int)path_.size() - 1;
            for (int i = currentPathIndex_; i <= lastIndex && i <= currentPathIndex_ + 4; ++i) {
                if (HasLineOfSight(pos_, path_[i])) bestIndex = i;
            }
            currentPathIndex_ = bestIndex;
            moveTarget = path_[bestIndex];
        }
    } else if (navMesh_ && !HasLineOfSight(pos_, targetPos_)) {
        moveTarget = pos_; // no path and no sight: do not walk through blocked cells
    }
    if (HasLineOfSight(pos_, playerPos)) moveTarget = playerPos;

    VECTOR desiredMove = VGet(0.0f, 0.0f, 0.0f);
    if (!airborne && playerDistXZ > playerStopDistance_) {
        VECTOR toTarget = VSub(moveTarget, pos_);
        float len = sqrtf(toTarget.x * toTarget.x + toTarget.z * toTarget.z);
        if (len > 0.001f) desiredMove = VGet(toTarget.x / len, 0.0f, toTarget.z / len);
    }

    for (Enemy* other : neighbors) {
        if (!other || other == this || other->IsDead()) continue;
        VECTOR diff = VSub(pos_, other->GetPosition());
        float distXZ = sqrtf(diff.x * diff.x + diff.z * diff.z);
        if (distXZ > 0.0001f && distXZ < enemySeparationRadius_) {
            float push = enemySeparationRadius_ - distXZ;
            desiredMove.x += (diff.x / distXZ) * push * enemySeparationStrength_;
            desiredMove.z += (diff.z / distXZ) * push * enemySeparationStrength_;
        }
    }

    float moveLen = sqrtf(desiredMove.x * desiredMove.x + desiredMove.z * desiredMove.z);
    if (moveLen > 0.0001f && !airborne) {
        VECTOR dir = VGet(desiredMove.x / moveLen, 0.0f, desiredMove.z / moveLen);
        pos_.x += dir.x * moveSpeed_ * dt;
        pos_.z += dir.z * moveSpeed_ * dt;
        pos_.x = (std::max)(-48.0f, (std::min)(48.0f, pos_.x));
        pos_.z = (std::max)(-48.0f, (std::min)(48.0f, pos_.z));
        facePlayer();
        if (currentAnim_ != "move") PlayAnimation("move", true);
    } else if (!airborne && currentAnim_ != "idle") {
        PlayAnimation("idle", true);
    }

    UpdateAnimation(dt);
}

void Enemy::Draw() const
{
    // If attach failed for current animation, we may draw the anim model directly as a fallback.
    if (animDirectModelHandle_ >= 0) {
        MV1SetPosition(animDirectModelHandle_, pos_);
        VECTOR rot = VGet(0.0f, yaw_, 0.0f);
        MV1SetRotationXYZ(animDirectModelHandle_, rot);
        MV1DrawModel(animDirectModelHandle_);
        return;
    }

    if (modelHandle_ >= 0) {
        // set position and rotation then draw
        MV1SetPosition(modelHandle_, pos_);
        VECTOR rot = VGet(0.0f, yaw_, 0.0f);
        MV1SetRotationXYZ(modelHandle_, rot);
        MV1DrawModel(modelHandle_);
    } else {
        // fallback: draw box
        const float halfX = 0.5f;
        const float halfZ = 0.5f;
        const float height = 2.0f;

        VECTOR base = pos_; // base center
        VECTOR corners[8]{};
        // bottom face
        corners[0] = VAdd(base, VGet(-halfX, 0.0f, -halfZ));
        corners[1] = VAdd(base, VGet( halfX, 0.0f, -halfZ));
        corners[2] = VAdd(base, VGet( halfX, 0.0f,  halfZ));
        corners[3] = VAdd(base, VGet(-halfX, 0.0f,  halfZ));
        // top face
        corners[4] = VAdd(base, VGet(-halfX, height, -halfZ));
        corners[5] = VAdd(base, VGet( halfX, height, -halfZ));
        corners[6] = VAdd(base, VGet( halfX, height,  halfZ));
        corners[7] = VAdd(base, VGet(-halfX, height,  halfZ));

        unsigned int colEdge = isWeak ? GetColor(200,200,255) : GetColor(255,100,100);

        auto drawEdge3D = [&](int a, int b){
            DrawLine3D(corners[a], corners[b], colEdge);
        };

        // bottom
        drawEdge3D(0,1); drawEdge3D(1,2); drawEdge3D(2,3); drawEdge3D(3,0);
        // top
        drawEdge3D(4,5); drawEdge3D(5,6); drawEdge3D(6,7); drawEdge3D(7,4);
        // verticals
        drawEdge3D(0,4); drawEdge3D(1,5); drawEdge3D(2,6); drawEdge3D(3,7);
    }
}

VECTOR Enemy::GetPosition() const { return pos_; }

void Enemy::NudgePosition(const VECTOR& delta)
{
    pos_.x += delta.x;
    pos_.y += delta.y;
    pos_.z += delta.z;
}

bool Enemy::ConsumeAttackHit()
{
    const bool pending = attackHitPending_;
    attackHitPending_ = false;
    return pending && !dead_;
}

bool Enemy::ApplyReflectHit(float damage, float weakGain)
{
    if (dead_ || damage <= 0.0f) return dead_;
    hp_ = (std::max)(0.0f, hp_ - damage);
    if (hp_ <= 0.0f) {
        dead_ = true;
        airborne = false;
        isWeak = false;
        attackWindupTimer_ = 0.0f;
        attackHitPending_ = false;
        pos_.y = 0.0f;
        velY = 0.0f;
        return true;
    }
    ApplyHitWEAK(weakGain);
    if (isWeak) Launch();
    return false;
}

void Enemy::ApplyHitWEAK(float weakGain)
{
    if (dead_ || isWeak) return;
    weakGauge = (std::min)(100.0f, weakGauge + weakGain);
    if (weakGauge >= 100.0f) isWeak = true;
}

void Enemy::Launch()
{
    if (!dead_ && isWeak && !airborne) {
        airborne = true;
        velY = 12.0f;
        attackWindupTimer_ = 0.0f;
        attackHitPending_ = false;
    }
}

void Enemy::FinishAssault()
{
    if (airborne) {
        airborne = false;
        isWeak = false;
        weakGauge = 0.0f;
        pos_.y = 0.0f;
        velY = 0.0f;
        attackCooldownTimer_ = (std::max)(attackCooldownTimer_, 0.8f);
    }
}
