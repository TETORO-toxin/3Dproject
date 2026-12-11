#include "Player.h"
#include "Enemy.h"
#include "../Sys/Input.h"
#include "../Sys/DebugPrint.h"
#include "CameraRig.h"
#include "GameParams.h"
#include <cmath>
#include <algorithm>

// Camera-relative forward used for movement, dodging and the coin throw.
static VECTOR GetPlayerForward(const Player* player, const CameraRig* camera)
{
    if (camera != nullptr) {
        VECTOR fwd = camera->GetForwardXZ();
        float len = sqrtf(fwd.x * fwd.x + fwd.y * fwd.y + fwd.z * fwd.z);
        if (len > 1e-6f) return VGet(fwd.x / len, 0.0f, fwd.z / len);
        return VGet(0.0f, 0.0f, 1.0f);
    }
    float yaw = player->GetCurrentYaw();
    return VGet(sinf(yaw), 0.0f, cosf(yaw));
}

static VECTOR NormalizeXZ(const VECTOR& v, const VECTOR& fallback)
{
    float len = sqrtf(v.x * v.x + v.z * v.z);
    if (len < 1e-6f) return fallback;
    return VGet(v.x / len, 0.0f, v.z / len);
}

bool Player::IsJustWindow() const
{
    return state_ == PlayerState::STATE_THROW_CHARGING && coinAlive_ &&
           fabsf(coinVel_.y) <= Game::Params::JUST_COIN_VY_THRESHOLD;
}

void Player::ResetForBattle()
{
    x_ = 0.0f; y_ = 0.0f; z_ = 0.0f;
    velY_ = 0.0f;
    onGround_ = true;
    hp = maxHp;
    currentYaw_ = 0.0f;
    targetYaw_ = 0.0f;
    state_ = PlayerState::STATE_NORMAL;
    coinAlive_ = false;
    coinPos_ = VGet(0.0f, 0.0f, 0.0f);
    coinVel_ = VGet(0.0f, 0.0f, 0.0f);
    chargeTime_ = 0.0f;
    currentTimeScale_ = 1.0f;
    attackKeyHeld_ = false;
    reflectShotDrawn_ = false;
    reflectHit_ = false;
    reflectDrawTimer_ = 0.0f;
    reflectHitEnemy_ = nullptr;
    lastHitJust_ = false;
    justExecuted_ = false;
    justFeedbackTimer_ = 0.0f;
    comboCount_ = 0;
    maxComboCount_ = 0;
    justCount_ = 0;
    comboTimer_ = 0.0f;
    dodgeTimer_ = 0.0f;
    dodgeCooldownTimer_ = 0.0f;
    hurtInvulnerableTimer_ = 0.0f;
    awakened = false;
    auxGauge = 100.0f;
    prevAttackBtnDown_ = false;
    if (equippedWeaponModelOwned_ && equippedWeaponModelHandle_ != -1) {
        MV1DeleteModel(equippedWeaponModelHandle_);
    }
    equippedWeaponModelHandle_ = -1;
    equippedWeaponModelOwned_ = false;
    equippedWeapon_ = Game::WeaponType::None;
    PlayAnimation("idle", true, AnimLayer::Lower);
}

bool Player::TakeDamage(float amount)
{
    if (amount <= 0.0f || IsDead() || IsInvulnerable()) return false;
    hp = (std::max)(0.0f, hp - amount);
    hurtInvulnerableTimer_ = 1.0f;
    lastIncomingTimeMs_ = GetNowCount();
    // Being hit interrupts the throw so the slow-motion state cannot stick.
    state_ = PlayerState::STATE_NORMAL;
    coinAlive_ = false;
    attackKeyHeld_ = false;
    currentTimeScale_ = 1.0f;
    comboCount_ = 0;
    comboTimer_ = 0.0f;
    return true;
}

// dt is RAW (unscaled) seconds. The coin applies COIN_TIMESCALE exactly once;
// the rest of the world receives world-scaled dt from SceneMgr.
void Player::UpdateCoinThrow(float dt, const InputState& in, const std::vector<Enemy*>& enemies)
{
    if (reflectDrawTimer_ > 0.0f) {
        reflectDrawTimer_ -= dt;
        if (reflectDrawTimer_ <= 0.0f) {
            reflectDrawTimer_ = 0.0f;
            reflectShotDrawn_ = false;
        }
    }
    if (justFeedbackTimer_ > 0.0f) justFeedbackTimer_ = (std::max)(0.0f, justFeedbackTimer_ - dt);
    if (comboTimer_ > 0.0f) {
        comboTimer_ -= dt;
        if (comboTimer_ <= 0.0f) comboCount_ = 0;
    }

    const bool attackKeyDown = in.attackLightDown || in.attackHeavyDown;
    const bool attackKeyPressed = in.attackLightPressed || in.attackHeavyPressed;

    if (state_ == PlayerState::STATE_NORMAL)
    {
        if (attackKeyPressed && !IsDead() && !IsDodging())
        {
            state_ = PlayerState::STATE_THROW_CHARGING;
            chargeTime_ = 0.0f;
            coinAlive_ = true;
            attackKeyHeld_ = true;
            reflectHitEnemy_ = nullptr;
            lastHitJust_ = false;
            justExecuted_ = false;

            VECTOR forward = GetPlayerForward(this, camera_);
            VECTOR muzzlePos = VAdd(GetPosition(), VGet(0.0f, 1.5f, 0.0f));
            muzzlePos = VAdd(muzzlePos, VScale(forward, 1.5f));

            coinPos_ = muzzlePos;
            coinVel_ = VGet(forward.x * Game::Params::COIN_FORWARD_SPEED,
                            Game::Params::COIN_UP_SPEED,
                            forward.z * Game::Params::COIN_FORWARD_SPEED);
            currentTimeScale_ = Game::Params::TIMESCALE_SLOW;
            reflectShotDrawn_ = false;
            reflectHit_ = false;
            reflectTarget_ = coinPos_;
            reflectDrawTimer_ = 0.0f;
            PlayAnimation("aim", false, AnimLayer::Upper);
        }
        return;
    }

    // STATE_THROW_CHARGING
    attackKeyHeld_ = attackKeyDown;
    const float coinDt = dt * Game::Params::COIN_TIMESCALE;
    chargeTime_ += coinDt;
    coinVel_.y -= Game::Params::COIN_GRAVITY * coinDt;
    coinPos_ = VAdd(coinPos_, VScale(coinVel_, coinDt));
    coinFocusTarget_ = coinPos_;

    if (coinPos_.y <= 0.0f)
    {
        coinPos_.y = 0.0f;
        coinAlive_ = false;
        state_ = PlayerState::STATE_NORMAL;
        currentTimeScale_ = 1.0f;
        reflectShotDrawn_ = false;
        comboCount_ = 0;
        comboTimer_ = 0.0f;
        return;
    }

    if (!attackKeyDown)
    {
        const bool just = IsJustWindow();
        Enemy* bestEnemy = nullptr;
        float bestDistSq = Game::Params::COIN_HIT_RANGE * Game::Params::COIN_HIT_RANGE;

        for (Enemy* e : enemies)
        {
            if (!e || e->IsDead()) continue;
            VECTOR diff = VSub(e->GetPosition(), coinPos_);
            float distSq = diff.x * diff.x + diff.y * diff.y + diff.z * diff.z;
            if (distSq < bestDistSq)
            {
                bestDistSq = distSq;
                bestEnemy = e;
            }
        }

        reflectHitEnemy_ = nullptr;
        lastHitJust_ = false;
        justExecuted_ = false;
        if (bestEnemy != nullptr)
        {
            const bool wasAirborne = bestEnemy->IsAirborne();
            float damage = Game::Params::DAMAGE_PER_COIN;
            if (just) damage *= Game::Params::JUST_HIT_DAMAGE_MULT;
            if (wasAirborne) damage *= Game::Params::AIRBORNE_DAMAGE_MULT;
            const float weakGain = just ? Game::Params::WEAK_PER_JUST_COIN
                                        : Game::Params::WEAK_PER_COIN;

            reflectHit_ = true;
            reflectTarget_ = VAdd(bestEnemy->GetPosition(), VGet(0.0f, 1.0f, 0.0f));
            const bool killed = bestEnemy->ApplyReflectHit(damage, weakGain);
            if (!killed && wasAirborne) bestEnemy->FinishAssault();

            ++comboCount_;
            maxComboCount_ = (std::max)(maxComboCount_, comboCount_);
            comboTimer_ = 4.0f;
            if (just) {
                ++justCount_;
                lastHitJust_ = true;
                justExecuted_ = true;
                justFeedbackTimer_ = 0.9f;
            }
            DebugPrint("Reflect hit: just=%d airborne=%d damage=%.1f killed=%d\n",
                       just ? 1 : 0, wasAirborne ? 1 : 0, damage, killed ? 1 : 0);
        }
        else
        {
            reflectHit_ = false;
            reflectTarget_ = VAdd(coinPos_, VGet(
                (GetRand(200) - 100) * 0.05f,
                1.0f + (GetRand(100) * 0.02f),
                (GetRand(200) - 100) * 0.05f));
            comboCount_ = 0;
            comboTimer_ = 0.0f;
        }

        reflectShotDrawn_ = true;
        reflectDrawTimer_ = 0.8f;
        coinAlive_ = false;
        state_ = PlayerState::STATE_NORMAL;
        currentTimeScale_ = 1.0f;
    }
}

// dt is world-scaled seconds from SceneMgr.
void Player::UpdateLogic(float dt, const InputState& in)
{
    if (dodgeTimer_ > 0.0f) dodgeTimer_ = (std::max)(0.0f, dodgeTimer_ - dt);
    if (dodgeCooldownTimer_ > 0.0f) dodgeCooldownTimer_ = (std::max)(0.0f, dodgeCooldownTimer_ - dt);
    if (hurtInvulnerableTimer_ > 0.0f) hurtInvulnerableTimer_ = (std::max)(0.0f, hurtInvulnerableTimer_ - dt);

    const float moveX = in.moveX;
    const float moveY = in.moveY;
    VECTOR camForward = GetPlayerForward(this, camera_);
    VECTOR camRight = VGet(camForward.z, 0.0f, -camForward.x);
    // Input convention: moveY is -1 when pushing forward (keyboard W and pad up).
    VECTOR desired = VAdd(VScale(camRight, moveX), VScale(camForward, -moveY));
    float desiredLen = sqrtf(desired.x * desired.x + desired.z * desired.z);
    if (desiredLen > 1.0f) desired = VScale(desired, 1.0f / desiredLen);
    const bool moving = desiredLen > 0.0001f;

    if (in.dodgePressed && !IsDead() && dodgeCooldownTimer_ <= 0.0f && dodgeTimer_ <= 0.0f) {
        dodgeDirection_ = moving ? NormalizeXZ(desired, camForward) : camForward;
        dodgeTimer_ = 0.30f;
        dodgeCooldownTimer_ = 0.80f;
        lastDodgeTimeMs_ = GetNowCount();
        // Dodging cancels a held coin throw instead of leaving slow-motion stuck on.
        state_ = PlayerState::STATE_NORMAL;
        coinAlive_ = false;
        attackKeyHeld_ = false;
        currentTimeScale_ = 1.0f;
        PlayAnimation("dodge", false, AnimLayer::Full);
    }

    VECTOR velocity = VGet(0.0f, 0.0f, 0.0f);
    if (IsDodging()) {
        velocity = VScale(dodgeDirection_, 18.0f);
    } else if (!IsDead()) {
        velocity = VScale(desired, 12.0f); // 0.2/frame at 60fps, now dt-based
    }
    x_ += velocity.x * dt;
    z_ += velocity.z * dt;
    x_ = clamp(x_, -48.0f, 48.0f);
    z_ = clamp(z_, -48.0f, 48.0f);

    VECTOR face = IsDodging() ? dodgeDirection_ : desired;
    if (fabsf(face.x) > 0.0001f || fabsf(face.z) > 0.0001f) {
        float desiredYaw = atan2f(face.x, face.z);
        targetYaw_ = desiredYaw;
        float diff = desiredYaw - currentYaw_;
        while (diff > DX_PI_F) diff -= DX_PI_F * 2.0f;
        while (diff < -DX_PI_F) diff += DX_PI_F * 2.0f;
        float maxStep = yawTurnSpeed_ * dt;
        if (fabsf(diff) <= maxStep) currentYaw_ = desiredYaw;
        else currentYaw_ += (diff > 0.0f ? 1.0f : -1.0f) * maxStep;
    }

    if (onGround_ && !IsDodging() && currentAnim_ != "jump") {
        if (moving && currentAnim_ != "move") PlayAnimation("move", true, AnimLayer::Lower);
        else if (!moving && currentAnim_ != "idle") PlayAnimation("idle", true, AnimLayer::Lower);
    }

    if (in.jumpPressed && onGround_ && !IsDead() && !IsDodging()) {
        unsigned int nowJ = GetNowCount();
        if (nowJ - lastJumpTimeMs_ > 200) {
            lastJumpTimeMs_ = nowJ;
            velY_ = jumpVelocity_;
            onGround_ = false;
            PlayAnimation("jump", false, AnimLayer::Full);
        }
    }

    if (!onGround_) {
        velY_ += gravity_ * dt;
        y_ += velY_ * dt;
        if (y_ <= 0.0f) {
            y_ = 0.0f;
            velY_ = 0.0f;
            onGround_ = true;
            if (!IsDodging()) PlayAnimation(moving ? "move" : "idle", true, AnimLayer::Lower);
        }
    }

    prevAttackBtnDown_ = in.attackLightDown || in.attackHeavyDown;
    UpdateAnimation(dt);
}

void Player::DrawCoinThrowEffect() const
{
    if (!coinAlive_) return;
    if (IsJustWindow()) {
        // Clear just-window feedback: larger, bright cyan/white coin.
        DrawSphere3D(coinPos_, 0.38f, 16, GetColor(180, 255, 255), GetColor(0, 220, 255), TRUE);
        DrawSphere3D(coinPos_, 0.52f, 16, GetColor(0, 255, 255), GetColor(0, 180, 255), FALSE);
    } else {
        DrawSphere3D(coinPos_, 0.25f, 16, GetColor(255, 210, 80), GetColor(255, 180, 20), TRUE);
    }
}

void Player::DrawReflectTrajectory() const
{
    if (!reflectShotDrawn_ || reflectDrawTimer_ <= 0.0f) return;

    VECTOR muzzle = VAdd(GetPosition(), VGet(0.0f, 1.4f, 0.0f));
    muzzle = VAdd(muzzle, VScale(GetPlayerForward(this, camera_), 1.5f));

    const unsigned int hitColor = lastHitJust_ ? GetColor(0, 255, 255) : GetColor(0, 255, 120);
    DrawLine3D(muzzle, coinPos_, GetColor(255, 220, 90));
    DrawLine3D(coinPos_, reflectTarget_, reflectHit_ ? hitColor : GetColor(255, 90, 90));
    DrawSphere3D(reflectTarget_, 0.18f, 10,
                 reflectHit_ ? hitColor : GetColor(255, 120, 120),
                 reflectHit_ ? GetColor(40, 180, 90) : GetColor(180, 60, 60), TRUE);
}
