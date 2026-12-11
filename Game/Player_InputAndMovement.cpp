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

// Pick the enemy the coin will reflect to. The same selection drives the
// guide line while holding and the actual hit on release, so what the
// player sees is what happens. Enemies must be in front of the camera;
// the lock-on target (preferred) wins whenever it is in range and not
// directly behind the coin.
static Enemy* SelectReflectCandidate(const VECTOR& coinPos, const VECTOR& camForward,
                                     const std::vector<Enemy*>& enemies, Enemy* preferred,
                                     VECTOR* outChestPos)
{
    Enemy* best = nullptr;
    float bestScore = 1e9f;
    const float range = Game::Params::COIN_HIT_RANGE;
    for (Enemy* e : enemies) {
        if (!e || e->IsDead()) continue;
        VECTOR chest = VAdd(e->GetPosition(), VGet(0.0f, 1.0f, 0.0f));
        VECTOR diff = VSub(chest, coinPos);
        const float dist = VSize(diff);
        if (dist > range) continue;
        VECTOR diffXZ = VGet(diff.x, 0.0f, diff.z);
        const float lenXZ = VSize(diffXZ);
        float dot = 1.0f;
        if (lenXZ > 0.001f) dot = (diffXZ.x * camForward.x + diffXZ.z * camForward.z) / lenXZ;
        const bool isPreferred = (e == preferred);
        // Reject side/behind targets unless this is the locked enemy.
        if (dot < (isPreferred ? -0.35f : 0.42f)) continue;
        float score = (1.0f - dot) * 2.2f + (dist / range) * 0.8f;
        if (isPreferred) score -= 10.0f;
        if (score < bestScore) {
            bestScore = score;
            best = e;
            if (outChestPos) *outChestPos = chest;
        }
    }
    return best;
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
    reflectCandidate_ = nullptr;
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
    reflectCandidate_ = nullptr;
    attackKeyHeld_ = false;
    currentTimeScale_ = 1.0f;
    comboCount_ = 0;
    comboTimer_ = 0.0f;
    return true;
}

// dt is RAW (unscaled) seconds. The coin applies COIN_TIMESCALE exactly once;
// the rest of the world receives world-scaled dt from SceneMgr.
void Player::UpdateCoinThrow(float dt, const InputState& in, const std::vector<Enemy*>& enemies, Enemy* preferredTarget)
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

    const bool attackKeyDown = in.attackLightDown;
    const bool attackKeyPressed = in.attackLightPressed;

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
            targetYaw_ = atan2f(forward.x, forward.z);
            currentYaw_ = targetYaw_;
            reflectCandidate_ = nullptr;
            // Spawn over the right shoulder, matching the aim camera, so
            // the coin does not start hidden behind the player model.
            VECTOR right = VGet(forward.z, 0.0f, -forward.x);
            VECTOR muzzlePos = VAdd(GetPosition(), VGet(0.0f, 1.55f, 0.0f));
            muzzlePos = VAdd(muzzlePos, VScale(forward, 1.2f));
            muzzlePos = VAdd(muzzlePos, VScale(right, 0.55f));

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
    reflectCandidate_ = SelectReflectCandidate(coinPos_, GetPlayerForward(this, camera_),
                                               enemies, preferredTarget, &reflectCandidatePos_);

    if (coinPos_.y <= 0.0f)
    {
        coinPos_.y = 0.0f;
        coinAlive_ = false;
        reflectCandidate_ = nullptr;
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
        // Same candidate the guide line was showing this frame.
        Enemy* bestEnemy = (reflectCandidate_ && !reflectCandidate_->IsDead())
                               ? reflectCandidate_ : nullptr;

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
            reflectTarget_ = reflectCandidatePos_;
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
            // Miss: the shot continues along the camera forward, so the
            // result reads as "aimed there, hit nothing" instead of random.
            VECTOR fwd = GetPlayerForward(this, camera_);
            reflectTarget_ = VAdd(coinPos_, VAdd(VScale(fwd, 6.0f), VGet(0.0f, 0.5f, 0.0f)));
            comboCount_ = 0;
            comboTimer_ = 0.0f;
        }

        reflectShotDrawn_ = true;
        reflectDrawTimer_ = 0.8f;
        reflectCandidate_ = nullptr;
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
        reflectCandidate_ = nullptr;
        attackKeyHeld_ = false;
        currentTimeScale_ = 1.0f;
        PlayAnimation("dodge", false, AnimLayer::Full);
    }

    VECTOR velocity = VGet(0.0f, 0.0f, 0.0f);
    if (IsDodging()) {
        velocity = VScale(dodgeDirection_, 18.0f);
    } else if (!IsDead()) {
        // dt is world-scaled: while charging it runs at slow-motion rate,
        // so a larger nominal speed still means a slow, deliberate step.
        const float moveSpeed = IsThrowCharging() ? 9.0f : 7.5f;
        velocity = VScale(desired, moveSpeed);
    }
    x_ += velocity.x * dt;
    z_ += velocity.z * dt;
    x_ = clamp(x_, -48.0f, 48.0f);
    z_ = clamp(z_, -48.0f, 48.0f);

    VECTOR face = IsDodging() ? dodgeDirection_
                  : (IsThrowCharging() ? camForward : desired);
    if (fabsf(face.x) > 0.0001f || fabsf(face.z) > 0.0001f) {
        float desiredYaw = atan2f(face.x, face.z);
        targetYaw_ = desiredYaw;
        float diff = desiredYaw - currentYaw_;
        while (diff > DX_PI_F) diff -= DX_PI_F * 2.0f;
        while (diff < -DX_PI_F) diff += DX_PI_F * 2.0f;
        float maxStep = yawTurnSpeed_ * (IsThrowCharging() ? 2.5f : 1.0f) * dt;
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

    prevAttackBtnDown_ = in.attackLightDown;
    UpdateAnimation(dt);
}

void Player::DrawCoinThrowEffect() const
{
    if (!coinAlive_) return;
    if (reflectCandidate_ != nullptr) {
        // Guide line to the enemy the release will hit right now.
        const unsigned int guide = IsJustWindow() ? GetColor(0, 255, 255)
                                                  : GetColor(255, 220, 90);
        DrawLine3D(coinPos_, reflectCandidatePos_, guide);
        DrawSphere3D(reflectCandidatePos_, 0.32f, 12, guide, guide, FALSE);
    }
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
