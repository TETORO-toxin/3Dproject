/// @file PlayerCombat.cpp
/// @brief 銃撃、コイン投げ、コインを撃って跳弾させる反射、スタイル評価。

#include "Player.h"

#include <algorithm>
#include <array>
#include <cmath>

#include "../Sys/AudioManager.h"
#include "../Sys/EffectManager.h"
#include "../Sys/TuningConfig.h"
#include "../Sys/Input.h"
#include "Arena.h"
#include "CameraRig.h"
#include "Enemy.h"
#include "GameParameters.h"

namespace {

constexpr float kComboWindowSeconds = 4.0f;
constexpr float kJustFeedbackSeconds = 0.9f;
constexpr float kMuzzleFlashSeconds = 0.05f;
constexpr float kStyleDecayPerSecond = 22.0f;
constexpr float kStyleDecayDelaySeconds = 2.5f;
/// @brief コインが前方へ倒れ込む回転速度（ラジアン/秒）。
constexpr float kCoinFlipSpeed = 11.0f;
/// @brief コイン面の模様が回る速度（ラジアン/秒）。倒れ込みと逆向きにする。
constexpr float kCoinSpinSpeed = -4.5f;
/// @brief 残像の履歴を残す間隔（秒）。
constexpr float kCoinTrailSampleSeconds = 0.012f;
/// @brief 飛行中に火花を出す間隔（秒）。
constexpr float kCoinSparkIntervalSeconds = 0.035f;

/// @brief レイと球の交差距離を求める。交わらなければ負の値を返す。
float RaySphereDistance(const VECTOR& origin, const VECTOR& direction,
                        const VECTOR& center, float radius)
{
    const VECTOR toCenter = VSub(center, origin);
    const float projection = VDot(toCenter, direction);
    if (projection < 0.0f) {
        return -1.0f;
    }
    const float distanceSquared = VDot(toCenter, toCenter) - projection * projection;
    const float radiusSquared = radius * radius;
    if (distanceSquared > radiusSquared) {
        return -1.0f;
    }
    return projection - std::sqrt(radiusSquared - distanceSquared);
}

/// @brief 2つの線分の最短距離を求める。
/// @details 速いコインが1フレームで敵カプセルを通り過ぎても、
///          移動区間とカプセル軸の距離で命中を拾うために使う。
float SegmentSegmentDistance(const VECTOR& a0, const VECTOR& a1,
                             const VECTOR& b0, const VECTOR& b1)
{
    const VECTOR u = VSub(a1, a0);
    const VECTOR v = VSub(b1, b0);
    const VECTOR w = VSub(a0, b0);
    const float a = VDot(u, u);
    const float b = VDot(u, v);
    const float c = VDot(v, v);
    const float d = VDot(u, w);
    const float e = VDot(v, w);
    const float denominator = a * c - b * b;
    float sRate = 0.0f;
    float tRate = 0.0f;
    if (denominator > 0.000001f) {
        sRate = std::clamp((b * e - c * d) / denominator, 0.0f, 1.0f);
        tRate = std::clamp((a * e - b * d) / denominator, 0.0f, 1.0f);
    }
    // 端点へ寄った場合は、相手側の最近点を取り直す。
    sRate = a > 0.000001f
                ? std::clamp(VDot(VSub(VAdd(b0, VScale(v, tRate)), a0), u) / a,
                             0.0f, 1.0f)
                : 0.0f;
    tRate = c > 0.000001f
                ? std::clamp(VDot(VSub(VAdd(a0, VScale(u, sRate)), b0), v) / c,
                             0.0f, 1.0f)
                : 0.0f;
    const VECTOR closestA = VAdd(a0, VScale(u, sRate));
    const VECTOR closestB = VAdd(b0, VScale(v, tRate));
    return VSize(VSub(closestA, closestB));
}

/// @brief 反射先の敵を選ぶ。
/// @details ガイド表示と命中判定で同じ選択を使い、見えていた相手へ
///          当たることを保証する。ロックオン対象は範囲内なら最優先する。
Enemy* SelectReflectCandidate(const VECTOR& coinPosition,
                              const VECTOR& cameraForward,
                              const std::vector<std::unique_ptr<Enemy>>& enemies,
                              Enemy* preferredTarget,
                              VECTOR& candidatePosition)
{
    Enemy* bestEnemy = nullptr;
    float bestScore = 1.0e9f;
    const float range = GameParameters::kCoinReflectRange;

    for (const std::unique_ptr<Enemy>& enemy : enemies) {
        if (!enemy || enemy->IsDead()) {
            continue;
        }
        const VECTOR chestPosition = enemy->GetChestPosition();
        const VECTOR difference = VSub(chestPosition, coinPosition);
        // 反射範囲は胸までの距離ではなく、カプセル表面までの距離で見る。
        const VECTOR capsuleBottom = enemy->GetCapsuleBottom();
        const VECTOR capsuleAxis =
            VSub(enemy->GetCapsuleTop(), capsuleBottom);
        const float axisLengthSquared = VDot(capsuleAxis, capsuleAxis);
        const float axisRate =
            axisLengthSquared > 0.0f
                ? std::clamp(VDot(VSub(coinPosition, capsuleBottom),
                                  capsuleAxis) /
                                 axisLengthSquared,
                             0.0f, 1.0f)
                : 0.0f;
        const VECTOR closestPoint =
            VAdd(capsuleBottom, VScale(capsuleAxis, axisRate));
        const VECTOR toClosest = VSub(closestPoint, coinPosition);
        const float surfaceDistance =
            std::max(0.0f, VSize(toClosest) - enemy->GetCapsuleRadius());
        if (surfaceDistance > range) {
            continue;
        }
        const float distance = surfaceDistance;
        const float horizontalLength =
            std::sqrt(difference.x * difference.x + difference.z * difference.z);
        const float forwardDot =
            horizontalLength > 0.001f
                ? (difference.x * cameraForward.x + difference.z * cameraForward.z) /
                      horizontalLength
                : 1.0f;
        const bool isPreferred = enemy.get() == preferredTarget;
        // 横・後方の敵は選ばない。ロックオン対象だけは真後ろ以外を許容する。
        if (forwardDot < (isPreferred ? -0.35f : 0.42f)) {
            continue;
        }
        float score = (1.0f - forwardDot) * 2.2f + (distance / range) * 0.8f;
        if (isPreferred) {
            score -= 10.0f;
        }
        if (score < bestScore) {
            bestScore = score;
            bestEnemy = enemy.get();
            candidatePosition = chestPosition;
        }
    }
    return bestEnemy;
}

/// @brief 決定的な疑似乱数。破片の散らばりにだけ使う。
float RandomUnit(unsigned int& seed)
{
    seed = seed * 1664525u + 1013904223u;
    return static_cast<float>((seed >> 8) & 0xFFFFu) / 65535.0f;
}

} // namespace

bool Player::HasCoinInAir() const
{
    for (const Coin& coin : coins_) {
        if (coin.isAlive && !coin.isPlaced && !coin.isWeakMarkThrow) {
            return true;
        }
    }
    return false;
}

bool Player::HasPlacedCoin() const
{
    for (const Coin& coin : coins_) {
        if (coin.isAlive && coin.isPlaced) {
            return true;
        }
    }
    return false;
}

bool Player::IsJustWindow() const
{
    bool hasCoin = false;
    for (const Coin& coin : coins_) {
        if (!coin.isAlive || coin.isPlaced || coin.isWeakMarkThrow) {
            continue;
        }
        hasCoin = true;
        // まとめて投げた全コインの頂点がそろう瞬間だけをジャストとする。
        if (std::abs(coin.velocity.y) >
            std::max(0.05f, tuningConfig_->GetValues()
                                .coin.justVerticalSpeedThreshold)) {
            return false;
        }
    }
    return hasCoin;
}

void Player::TopUpCoinsTo(int count)
{
    // ウェーブ開始時の初期ストック補充。上限は超えない。
    availableCoinCount_ = std::clamp(
        std::max(availableCoinCount_, count), 0, GetMaxCoinCount());
}

int Player::GetMaxCoinCount() const
{
    // 武器ステータスの最大枚数。配列上限5枚を超えないよう2〜5へ収める。
    return std::clamp(tuningConfig_->GetValues().coin.maxCount, 2,
                      GameParameters::kMaxCoinCount);
}

VECTOR Player::GetCoinPosition() const
{
    // 直近に投げたコインほど配列の後ろへ入るため、後ろから探す。
    for (size_t i = coins_.size(); i > 0; --i) {
        if (coins_[i - 1].isAlive && !coins_[i - 1].isPlaced &&
            !coins_[i - 1].isWeakMarkThrow) {
            return coins_[i - 1].position;
        }
    }
    return position_;
}

bool Player::HasReflectCandidate() const
{
    for (const Coin& coin : coins_) {
        if (coin.isAlive && coin.reflectCandidate != nullptr) {
            return true;
        }
    }
    return false;
}

VECTOR Player::GetReflectCandidatePosition() const
{
    for (size_t i = coins_.size(); i > 0; --i) {
        const Coin& coin = coins_[i - 1];
        if (coin.isAlive && coin.reflectCandidate != nullptr) {
            return coin.reflectCandidatePosition;
        }
    }
    return GetCoinPosition();
}

int Player::GetMagazineCapacity() const
{
    return std::max(1, tuningConfig_->GetValues().gun.magazineCapacity);
}

float Player::GetReloadRate() const
{
    if (reloadTimer_ <= 0.0f || reloadDurationSeconds_ <= 0.0f) {
        return 1.0f;
    }
    return std::clamp(1.0f - reloadTimer_ / reloadDurationSeconds_,
                      0.0f, 1.0f);
}

void Player::StartReload()
{
    if (IsDead() || IsReloading() ||
        magazineAmmo_ >= GetMagazineCapacity()) {
        return;
    }
    reloadDurationSeconds_ =
        std::max(0.05f, tuningConfig_->GetValues().gun.reloadSeconds);
    reloadTimer_ = reloadDurationSeconds_;
    if (audioManager_ != nullptr) {
        audioManager_->Play(SoundEffect::ReloadStart);
    }
    RequestUpperAction(AnimatorState::Reload);
}

void Player::CancelReload()
{
    reloadTimer_ = 0.0f;
}

void Player::UpdateReticleTarget(
    const std::vector<std::unique_ptr<Enemy>>& enemies)
{
    reticleTarget_ = ReticleTarget::None;
    if (camera_ == nullptr || IsDead()) {
        return;
    }
    const VECTOR origin = camera_->GetPosition();
    const VECTOR direction = camera_->GetAimDirection();
    const float obstacleDistance =
        Arena::RaycastDistance(origin, direction, GameParameters::kShootRange);
    float bestDistance = GameParameters::kShootRange;
    for (const Coin& coin : coins_) {
        if (!coin.isAlive || coin.isWeakMarkThrow) {
            continue;
        }
        const float distance = RaySphereDistance(
            origin, direction, coin.position, GameParameters::kCoinHitRadius);
        if (distance >= 0.0f && distance < bestDistance &&
            (obstacleDistance < 0.0f || distance <= obstacleDistance + 0.2f)) {
            bestDistance = distance;
            reticleTarget_ = ReticleTarget::Coin;
        }
    }
    // 空中コインに照準が合っている間は、敵が手前にいてもコインを
    // 優先表示する。射撃時のコイン優先（少し奥でも反射を優先）と
    // 表示をそろえ、敵へ吸い込まれる感覚をなくす。
    if (reticleTarget_ == ReticleTarget::Coin) {
        return;
    }
    for (const std::unique_ptr<Enemy>& enemy : enemies) {
        if (!enemy || enemy->IsDead()) {
            continue;
        }
        const float distance = enemy->RaycastCapsule(origin, direction);
        if (distance >= 0.0f && distance < bestDistance &&
            (obstacleDistance < 0.0f || distance <= obstacleDistance + 0.2f)) {
            bestDistance = distance;
            reticleTarget_ = ReticleTarget::Enemy;
        }
    }
}

float Player::GetCoinRechargeRate() const
{
    if (availableCoinCount_ >= GetMaxCoinCount()) {
        return 1.0f;
    }
    const float interval =
        tuningConfig_->GetValues().coin.autoRecoverySeconds;
    if (interval <= 0.0f) {
        return 0.0f;
    }
    return std::clamp(1.0f - coinAutoRecoveryTimer_ / interval, 0.0f, 1.0f);
}

float Player::GetPendingCoinThrowTimeRate() const
{
    if (pendingCoinThrowCount_ <= 0) {
        return 0.0f;
    }
    const float window = std::max(
        0.05f, tuningConfig_->GetValues().coin.throwInputWindowSeconds);
    return std::clamp(pendingCoinThrowTimer_ / window, 0.0f, 1.0f);
}

float Player::GetCoinZoomRate() const
{
    // プレイヤーから最も遠い空中コインまでの距離と高さで広がりを測る。
    // 近いうちは0、離れるほど1へ近づき、構えカメラが画角と距離を広げる。
    float spread = 0.0f;
    for (const Coin& coin : coins_) {
        if (!coin.isAlive || coin.isPlaced || coin.isWeakMarkThrow) {
            continue;
        }
        const float distance = VSize(VSub(coin.position, position_));
        const float height = std::max(0.0f, coin.position.y - position_.y);
        spread = std::max(spread, distance + height * 0.6f);
    }
    return std::clamp((spread - 3.5f) / 7.0f, 0.0f, 1.0f);
}

const char* Player::GetStyleRank() const
{
    if (stylePoints_ >= 1200.0f) {
        return "S";
    }
    if (stylePoints_ >= 700.0f) {
        return "A";
    }
    if (stylePoints_ >= 350.0f) {
        return "B";
    }
    if (stylePoints_ >= 150.0f) {
        return "C";
    }
    return "D";
}

float Player::GetStyleScoreMultiplier() const
{
    // 到達した最高ランクでスコア倍率が決まる。被弾で現在ランクが
    // 落ちても、攻め切った記録は残る。
    if (maxStylePoints_ >= 1200.0f) {
        return 2.0f;
    }
    if (maxStylePoints_ >= 700.0f) {
        return 1.5f;
    }
    if (maxStylePoints_ >= 350.0f) {
        return 1.25f;
    }
    if (maxStylePoints_ >= 150.0f) {
        return 1.1f;
    }
    return 1.0f;
}

void Player::ClearCoins()
{
    for (Coin& coin : coins_) {
        coin.isAlive = false;
        coin.isPlaced = false;
        coin.isWeakMarkThrow = false;
        coin.placedTimer = 0.0f;
        coin.isDetonationPending = false;
        coin.detonationDelaySeconds = 0.0f;
        coin.detonationSource = 0;
        coin.detonationChainDepth = 0;
        coin.reflectCandidate = nullptr;
        coin.trailPointCount = 0;
        coin.nextTrailPointIndex = 0;
    }
    pendingCoinThrowCount_ = 0;
    pendingCoinThrowTimer_ = 0.0f;
    isCoinReloadActive_ = false;
    coinReloadResultTimer_ = 0.0f;
    omenSoundCount_ = 0;
    omenSoundPlayedCount_ = 0;
    for (CoinShatter& shatter : coinShatters_) {
        shatter.isPending = false;
    }
}

void Player::AddStylePoints(float points)
{
    // ランク帯をまたいだ瞬間だけ、短いアクセント音を重ねる。
    const auto rankIndex = [](float value) {
        if (value >= 1200.0f) return 4;
        if (value >= 700.0f) return 3;
        if (value >= 350.0f) return 2;
        if (value >= 150.0f) return 1;
        return 0;
    };
    const int previousRank = rankIndex(stylePoints_);
    stylePoints_ +=
        points * tuningConfig_->GetValues().gameplay.stylePointScale;
    if (audioManager_ != nullptr && rankIndex(stylePoints_) > previousRank) {
        audioManager_->Play(SoundEffect::StyleRankUp);
    }
    maxStylePoints_ = std::max(maxStylePoints_, stylePoints_);
    styleDecayTimer_ = kStyleDecayDelaySeconds;
}

void Player::AddTracer(const VECTOR& from, const VECTOR& to, unsigned int color,
                       float duration, float width, float delaySeconds)
{
    Tracer& tracer = tracers_[nextTracerIndex_];
    nextTracerIndex_ = (nextTracerIndex_ + 1) % tracers_.size();
    tracer.from = from;
    tracer.to = to;
    tracer.color = color;
    tracer.timer = duration;
    tracer.duration = duration;
    tracer.width = width;
    tracer.delaySeconds = std::max(0.0f, delaySeconds);
}

float Player::GetVfxAmount() const
{
    // エディタの「VFXの量」を主とし、描画品質が軽量なら粒を間引く。
    // 品質を上げたときは少しだけ増やすが、上限は固定長バッファで守る。
    const auto& shader = tuningConfig_->GetValues().shader;
    const float qualityScale = shader.quality <= 0 ? 0.55f
                               : shader.quality >= 2 ? 1.45f
                                                     : 1.15f;
    return std::clamp(shader.vfxAmount, 0.0f, 2.0f) * qualityScale;
}

void Player::SpawnVfxParticles(const VECTOR& position, unsigned int color,
                               int count, float speed, float size,
                               ParticleKind kind)
{
    const int scaled =
        static_cast<int>(count * GetVfxAmount() + 0.5f);
    if (scaled > 0) {
        SpawnParticles(position, color, scaled, speed, size, kind);
    }
}

void Player::SpawnShockwave(const VECTOR& position, unsigned int color,
                            float maxRadius, float duration,
                            float delaySeconds, float thickness,
                            bool isFacingCamera)
{
    const float vfxAmount = GetVfxAmount();
    if (vfxAmount <= 0.01f) {
        return;
    }
    ShockwaveRing& ring = shockwaves_[nextShockwaveIndex_];
    nextShockwaveIndex_ = (nextShockwaveIndex_ + 1) % shockwaves_.size();
    ring.position = position;
    ring.color = color;
    ring.duration = std::max(0.05f, duration);
    ring.timer = ring.duration;
    ring.delaySeconds = std::max(0.0f, delaySeconds);
    ring.thickness = std::max(0.02f, thickness) *
                     (0.7f + 0.3f * std::min(vfxAmount, 1.5f));
    ring.isFacingCamera = isFacingCamera;
    ring.maxRadius = maxRadius * (0.6f + 0.4f * std::min(vfxAmount, 1.5f));
}

void Player::SpawnHitFlash(const VECTOR& position, unsigned int color,
                           float radius, float duration, int spikeCount,
                           float delaySeconds)
{
    const float vfxAmount = GetVfxAmount();
    if (vfxAmount <= 0.01f) {
        return;
    }
    static unsigned int seed = 2244668899u;
    HitFlash& flash = hitFlashes_[nextHitFlashIndex_];
    nextHitFlashIndex_ = (nextHitFlashIndex_ + 1) % hitFlashes_.size();
    flash.position = position;
    flash.color = color;
    // 閃光は短く切る。残すと白飛びして敵とコインが見えなくなる。
    flash.duration = std::clamp(duration, 0.05f, 0.22f);
    flash.timer = flash.duration;
    flash.radius = radius * (0.65f + 0.35f * std::min(vfxAmount, 1.5f));
    flash.seed = RandomUnit(seed) * DX_PI_F * 2.0f;
    flash.spikeCount = std::clamp(spikeCount, 0, 12);
    flash.delaySeconds = std::max(0.0f, delaySeconds);
}

void Player::SpawnParticles(const VECTOR& position, unsigned int color, int count,
                            float speed, float size, ParticleKind kind)
{
    static unsigned int seed = 123456789u;
    for (int i = 0; i < count; ++i) {
        Particle& particle = particles_[nextParticleIndex_];
        nextParticleIndex_ = (nextParticleIndex_ + 1) % particles_.size();
        const float angle = RandomUnit(seed) * DX_PI_F * 2.0f;
        const float horizontal = (0.25f + RandomUnit(seed) * 0.75f) * speed;
        particle.position = position;
        particle.velocity = VGet(std::cos(angle) * horizontal,
                                 (RandomUnit(seed) * 1.4f - 0.25f) * speed,
                                 std::sin(angle) * horizontal);
        particle.color = color;
        particle.kind = kind;
        particle.seed = RandomUnit(seed) * DX_PI_F * 2.0f;
        // 煙と塵は長く漂い、火花と破片は短く散る。
        // 伸びる火花は速い代わりに短命にし、画面を埋めない。
        particle.duration =
            kind == ParticleKind::Smoke
                ? 0.65f + RandomUnit(seed) * 0.7f
            : kind == ParticleKind::Dust
                ? 1.6f + RandomUnit(seed) * 1.8f
            : kind == ParticleKind::Streak
                ? 0.16f + RandomUnit(seed) * 0.16f
            : kind == ParticleKind::Shard
                ? 0.45f + RandomUnit(seed) * 0.45f
                : 0.30f + RandomUnit(seed) * 0.35f;
        particle.timer = particle.duration;
        particle.size = size * (0.7f + RandomUnit(seed) * 0.7f);
    }
}

void Player::SpawnDirectedParticles(const VECTOR& position,
                                    unsigned int color, int count, float speed,
                                    float size, ParticleKind kind,
                                    const VECTOR& direction, float spreadRate)
{
    const int scaledCount =
        static_cast<int>(count * GetVfxAmount() + 0.5f);
    if (scaledCount <= 0) {
        return;
    }
    static unsigned int seed = 1357924680u;
    const float directionLength = VSize(direction);
    const VECTOR forward = directionLength > 0.001f
                               ? VScale(direction, 1.0f / directionLength)
                               : VGet(0.0f, 1.0f, 0.0f);
    // 前方に直交する2軸を作り、その平面内で散らす。
    const VECTOR helper = std::abs(forward.y) < 0.9f
                              ? VGet(0.0f, 1.0f, 0.0f)
                              : VGet(1.0f, 0.0f, 0.0f);
    VECTOR side = VCross(forward, helper);
    side = VScale(side, 1.0f / std::max(0.001f, VSize(side)));
    const VECTOR up = VCross(side, forward);
    const float spread = std::clamp(spreadRate, 0.0f, 1.0f);
    for (int i = 0; i < scaledCount; ++i) {
        Particle& particle = particles_[nextParticleIndex_];
        nextParticleIndex_ = (nextParticleIndex_ + 1) % particles_.size();
        const float angle = RandomUnit(seed) * DX_PI_F * 2.0f;
        const float radial = spread * std::sqrt(RandomUnit(seed));
        VECTOR velocity = VAdd(
            forward,
            VAdd(VScale(side, std::cos(angle) * radial),
                 VScale(up, std::sin(angle) * radial)));
        velocity = VScale(velocity, 1.0f / std::max(0.001f, VSize(velocity)));
        particle.position = position;
        particle.velocity =
            VScale(velocity, speed * (0.45f + RandomUnit(seed) * 0.85f));
        particle.color = color;
        particle.kind = kind;
        particle.seed = RandomUnit(seed) * DX_PI_F * 2.0f;
        particle.duration =
            kind == ParticleKind::Shard
                ? 0.45f + RandomUnit(seed) * 0.45f
                : 0.16f + RandomUnit(seed) * 0.20f;
        particle.timer = particle.duration;
        particle.size = size * (0.7f + RandomUnit(seed) * 0.7f);
    }
}

void Player::OnEnemyKilled(bool isCoinKill, const VECTOR& hitPosition)
{
    // 連続撃破は受付時間内に倒し続けた数。2体目から追加スコアと
    // スタイルが跳ね、表示と音程でも勢いが分かるようにする。
    killChainCount_ = killChainTimer_ > 0.0f ? killChainCount_ + 1 : 1;
    killChainTimer_ = std::clamp(
        tuningConfig_->GetValues().gameplay.killChainWindowSeconds, 0.5f,
        10.0f);
    if (killChainCount_ >= 2) {
        killChainBonusScore_ += (killChainCount_ - 1) * 250;
    }
    if (!isCoinKill) {
        return;
    }
    // コイン撃破の返し。銃だけでも倒せる前提を崩さないよう、1体分は
    // 控えめにし、密集した敵をまとめて倒したときに積み上がる形にする。
    const CoinTuning& coinTuning = tuningConfig_->GetValues().coin;
    lastCoinKillBonusScore_ =
        std::clamp(coinTuning.coinKillBonusScore, 0, 5000);
    coinKillBonusScore_ += lastCoinKillBonusScore_;
    coinKillFeedbackTimer_ = 1.6f;
    if (!IsDead()) {
        hitPoints_ = std::min(
            maxHitPoints_,
            hitPoints_ + std::clamp(coinTuning.coinKillHeal, 0.0f, 30.0f));
    }
    AddStylePoints(
        std::clamp(coinTuning.coinKillStylePoints, 0.0f, 300.0f));
    // 次の1枚までの自動回復を少し早め、切り札を切った後も次へつなげる。
    // ストックが満ちている間はタイマーが進まないため触らない。
    if (availableCoinCount_ < GetMaxCoinCount()) {
        coinAutoRecoveryTimer_ = std::max(
            0.01f,
            coinAutoRecoveryTimer_ -
                std::clamp(coinTuning.coinKillRecoveryBoostSeconds, 0.0f,
                           3.0f));
    }
    // 金色の輪で、銃だけの撃破と見分けが付くようにする。強さは既存の
    // 返し倍率（impactFeedbackScale）に合わせ、過剰にしない。
    const float impactScale = std::clamp(
        tuningConfig_->GetValues().gameplay.impactFeedbackScale, 0.0f,
        3.0f);
    SpawnShockwave(hitPosition, GetColor(255, 205, 95),
                   1.35f * std::clamp(impactScale, 0.5f, 1.5f), 0.34f,
                   0.0f, 0.06f, true);
    SpawnHitFlash(hitPosition, GetColor(255, 220, 130), 0.65f, 0.12f, 8);
}

void Player::RegisterReflectedBulletKill(const VECTOR& hitPosition)
{
    // 反射弾の着弾はSceneManager側で判定するため、撃破の数え方と
    // コイン撃破の返しだけをここへ寄せる。
    ++comboCount_;
    maxComboCount_ = std::max(maxComboCount_, comboCount_);
    comboTimer_ = kComboWindowSeconds;
    OnEnemyKilled(true, hitPosition);
    AddStylePoints(100.0f);
}

void Player::ApplyShotHit(Enemy& enemy, const VECTOR& hitPosition, float damage,
                          float weakGain, bool isReflect, bool isJust,
                          bool isCoinArea, bool isCoinAssisted)
{
    damage *= tuningConfig_->GetValues().gameplay.playerDamageScale;
    if (enemy.IsDown()) {
        // 大ダウン中は無防備。追撃のダメージを増やす。
        damage *= 1.5f;
    }
    const bool wasAirborne = enemy.IsAirborne();
    const bool wasWeak = enemy.IsWeak();
    const bool wasDown = enemy.IsDown();
    if (wasAirborne) {
        damage *= GameParameters::kAirborneDamageMultiplier;
    }
    const bool wasKilled = enemy.ApplyHit(damage, weakGain);
    // WEAKへ入った瞬間と、ボスが大ダウンへ入った瞬間を拾う。
    // 音・吹き飛び・演出の段階分けで共用する。
    const bool becameWeak = !wasKilled && !wasWeak && enemy.IsWeak();
    const bool becameDown = !wasKilled && !wasDown && enemy.IsDown();
    const bool isBoss = enemy.GetType() == EnemyType::Boss;
    const float impactScale = std::clamp(
        tuningConfig_->GetValues().gameplay.impactFeedbackScale, 0.0f,
        3.0f);
    if (wasKilled) {
        // 連鎖跳弾・破片・置きコイン起爆はコイン撃破。弱点マーク中の
        // 銃撃も、コインで作った好機として同じ返しを付ける。
        OnEnemyKilled(isReflect || isCoinArea || isCoinAssisted,
                      hitPosition);
    }
    // 命中方向へ吹き飛ばす。跳弾・ジャスト・撃破ほど強く、
    // 通常射撃は軽く押す程度に留める。
    {
        const float knockbackScale = std::clamp(
            tuningConfig_->GetValues().gameplay.knockbackScale, 0.0f,
            3.0f);
        const float knockbackSpeed =
            (isCoinArea ? 2.6f
             : becameDown ? 4.5f
             : wasKilled ? (isJust ? 5.5f : isReflect ? 4.5f : 3.0f)
             : becameWeak ? 3.5f
             : isJust ? 3.0f
             : isReflect ? 2.2f
                         : 1.0f) *
            knockbackScale;
        enemy.ApplyKnockback(VSub(hitPosition, position_),
                             knockbackSpeed);
    }
    if (isReflect && !isCoinArea) {
        // 跳弾が敵へ届いた時点で数える。コインはこの前に消えているため、
        // 空中コインの有無から後追いで判定すると取りこぼす。
        ++ricochetHitCount_;
    }
    if (audioManager_ != nullptr) {
        // 強い命中ほど音量と音程を上げる。連続撃破では倒すたびに
        // 少しずつ高くなり、勢いが耳でも分かる。
        const float stagePitch =
            becameDown ? 1.18f
            : wasKilled ? 1.10f
            : becameWeak ? 1.12f
            : isJust ? 1.08f
            : isReflect ? 1.04f
                        : 1.0f;
        const float chainPitch =
            wasKilled && killChainCount_ >= 2
                ? 1.0f + 0.04f * std::min(killChainCount_ - 1, 5)
                : 1.0f;
        const float pitch = 1.0f + (stagePitch * chainPitch - 1.0f) *
                                       std::min(impactScale, 1.5f);
        audioManager_->Play(wasKilled ? SoundEffect::EnemyKill
                                      : SoundEffect::EnemyHit,
                            wasKilled || becameDown || becameWeak ? 1.0f
                            : isReflect || isJust ? 0.9f
                                                  : 0.75f,
                            pitch);
        if (becameDown && isBoss) {
            const VECTOR forward = camera_ != nullptr
                                       ? camera_->GetForwardXZ()
                                       : VGet(0.0f, 0.0f, 1.0f);
            const VECTOR enemyPosition = enemy.GetPosition();
            audioManager_->PlayVoiceAt(
                VoiceLine::BossDown, enemyPosition.x, enemyPosition.z,
                position_.x, position_.z, forward.x, forward.z);
        } else if (becameDown || becameWeak) {
            if (enemy.GetType() == EnemyType::Shield) {
                const VECTOR forward = camera_ != nullptr
                                           ? camera_->GetForwardXZ()
                                           : VGet(0.0f, 0.0f, 1.0f);
                const VECTOR enemyPosition = enemy.GetPosition();
                audioManager_->PlayVoiceAt(
                    VoiceLine::ShieldBreak, enemyPosition.x,
                    enemyPosition.z, position_.x, position_.z, forward.x,
                    forward.z);
            }
            audioManager_->PlayVoice(VoiceLine::EnemyDown);
        }
    }
    if (effectManager_ != nullptr) {
        effectManager_->Play(wasKilled ? EffectEvent::EnemyKill
                                       : EffectEvent::EnemyHit,
                             hitPosition, currentYaw_);
    }
    if (!wasKilled && wasAirborne && isReflect) {
        // 反射で空中追撃を決めたら着地させ、次の攻めへつなげる。
        enemy.FinishAirborneAssault();
    }

    ++comboCount_;
    maxComboCount_ = std::max(maxComboCount_, comboCount_);
    comboTimer_ = kComboWindowSeconds;

    float stylePoints = isCoinArea ? 25.0f : isReflect ? 60.0f : 10.0f;
    if (isJust && !isCoinArea) {
        stylePoints += 120.0f;
        ++justCount_;
        justFeedbackTimer_ = kJustFeedbackSeconds;
    }
    if (wasKilled) {
        stylePoints += 100.0f;
        if (isReflect) {
            stylePoints += 80.0f;
        }
        if (wasAirborne) {
            stylePoints += 150.0f;
        }
        if (killChainCount_ >= 2) {
            stylePoints += 60.0f * static_cast<float>(killChainCount_ - 1);
        }
    }
    AddStylePoints(stylePoints);

    DamageNumber& number = damageNumbers_[nextDamageNumberIndex_];
    nextDamageNumberIndex_ = (nextDamageNumberIndex_ + 1) % damageNumbers_.size();
    number.position = VAdd(hitPosition, VGet(0.0f, 0.55f, 0.0f));
    number.value = static_cast<int>(damage + 0.5f);
    number.timer = 0.75f;
    number.isJust = isJust;
    number.isKill = wasKilled;

    // WEAK・大ダウンは通常命中とは色を変えて大きく出す。

    // 命中方向へ火花を噴き出す。等方に散らすより、弾が貫いた向きが読める。
    VECTOR hitDirection = VSub(hitPosition, position_);
    hitDirection.y = std::abs(hitDirection.y) * 0.35f + 0.55f;
    const unsigned int sparkColor = isJust ? GetColor(255, 248, 205)
                                           : GetColor(255, 190, 90);
    const auto scaledCount = [impactScale](int count) {
        return std::max(
            1, static_cast<int>(std::lround(
                   static_cast<float>(count) *
                   std::clamp(impactScale, 0.25f, 2.0f))));
    };
    SpawnHitFlash(hitPosition, sparkColor,
                  wasKilled ? 1.05f : (isJust ? 0.90f : (isReflect ? 0.62f : 0.42f)),
                  wasKilled ? 0.16f : 0.11f,
                  wasKilled ? 10 : (isJust ? 9 : 6));
    SpawnDirectedParticles(hitPosition, sparkColor,
                           scaledCount(wasKilled ? 26 : (isReflect ? 16 : 8)),
                           wasKilled ? 8.5f : 6.0f, 0.055f,
                           ParticleKind::Streak, hitDirection, 0.85f);
    SpawnVfxParticles(hitPosition, sparkColor,
                      scaledCount(wasKilled ? 30 : (isReflect ? 14 : 7)),
                      wasKilled ? 6.0f : 3.8f, wasKilled ? 0.09f : 0.065f,
                      ParticleKind::Spark);
    if (isReflect && !wasKilled) {
        // 跳弾の命中はカメラへ向く輪で、コイン側の輪と対になる形にする。
        SpawnShockwave(hitPosition, sparkColor, isJust ? 1.45f : 0.95f,
                       isJust ? 0.34f : 0.26f, 0.0f, 0.09f, true);
        if (isJust) {
            SpawnShockwave(hitPosition, GetColor(255, 205, 95), 2.0f, 0.42f,
                           0.07f, 0.06f, true);
        }
    }
    if (wasKilled) {
        // 撃破は光の破片を上へ噴き上げ、暗い破片と二重の地面リングで締める。
        // 煙は視界を塞ぐため少量に抑え、薄く短くする。
        SpawnDirectedParticles(hitPosition, GetColor(255, 226, 150), scaledCount(18),
                               6.5f, 0.11f, ParticleKind::Shard,
                               VGet(hitDirection.x * 0.4f, 1.0f,
                                    hitDirection.z * 0.4f),
                               0.95f);
        SpawnVfxParticles(hitPosition, GetColor(255, 240, 180), scaledCount(16), 3.2f,
                          0.12f, ParticleKind::Spark);
        SpawnVfxParticles(hitPosition, GetColor(70, 62, 58),
                          scaledCount(isBoss ? 26 : 16), 5.0f, 0.09f,
                          ParticleKind::Debris);
        SpawnVfxParticles(hitPosition, GetColor(96, 90, 88), 5, 0.9f,
                          0.24f, ParticleKind::Smoke);
        const VECTOR groundPosition =
            VGet(hitPosition.x, 0.08f, hitPosition.z);
        SpawnShockwave(groundPosition, GetColor(255, 170, 80),
                       isBoss ? 3.6f : 2.4f, 0.46f, 0.0f, 0.13f, false);
        SpawnShockwave(groundPosition, GetColor(255, 240, 190),
                       isBoss ? 2.4f : 1.6f, 0.40f, 0.08f, 0.08f, false);
        SpawnShockwave(hitPosition, GetColor(255, 205, 110),
                       isBoss ? 2.2f : 1.5f, 0.36f, 0.03f, 0.09f, true);
    }
    if (becameWeak || becameDown) {
        // WEAKは水色、大ダウンは赤橙。色だけで状態の転換が分かるようにする。
        const unsigned int breakColor = becameDown
                                            ? GetColor(255, 96, 58)
                                            : GetColor(120, 240, 255);
        const VECTOR chestPosition = enemy.GetChestPosition();
        SpawnHitFlash(chestPosition, breakColor, becameDown ? 1.7f : 1.25f,
                      0.18f, 12);
        SpawnDirectedParticles(chestPosition, breakColor,
                               scaledCount(becameDown ? 30 : 22), 7.5f, 0.06f,
                               ParticleKind::Streak, VGet(0.0f, 1.0f, 0.0f),
                               1.0f);
        SpawnDirectedParticles(chestPosition, GetColor(255, 250, 235), 12,
                               5.0f, 0.10f, ParticleKind::Shard,
                               VGet(0.0f, 1.0f, 0.0f), 1.0f);
        const VECTOR groundPosition =
            VGet(chestPosition.x, 0.08f, chestPosition.z);
        SpawnShockwave(groundPosition, breakColor, becameDown ? 3.8f : 2.6f,
                       0.52f, 0.0f, 0.15f, false);
        SpawnShockwave(groundPosition, GetColor(255, 246, 220),
                       becameDown ? 2.6f : 1.8f, 0.46f, 0.09f, 0.09f, false);
        SpawnShockwave(chestPosition, breakColor, becameDown ? 2.3f : 1.7f,
                       0.40f, 0.04f, 0.10f, true);
        AddStylePoints(becameDown ? 200.0f : 100.0f);
    }

    // 強い命中ほど短く時間を止め、手応えを作る。
    // 段階を分け、上限を置いて操作が止まったように感じさせない。
    const float hitStopSeconds =
        isCoinArea ? 0.010f
        : becameDown ? 0.105f
        : wasKilled && isJust ? 0.090f
        : wasKilled ? 0.075f
        : becameWeak ? 0.070f
        : isJust ? 0.060f
        : isReflect ? 0.030f
                    : 0.016f;
    hitStopTimer_ = std::max(
        hitStopTimer_,
        std::min(0.14f,
                 hitStopSeconds * impactScale *
                     std::clamp(tuningConfig_->GetValues()
                                    .gameplay.hitStopScale,
                                0.0f, 3.0f)));
    if (camera_ != nullptr) {
        const float shakeScale = std::clamp(
            tuningConfig_->GetValues().gameplay.shakeScale, 0.0f, 3.0f);
        const float shakeAmount =
            becameDown ? 0.20f
            : wasKilled ? 0.16f
            : becameWeak ? 0.14f
            : isJust ? 0.13f
            : isReflect ? 0.09f
                        : 0.040f;
        const float shakeDuration =
            (becameDown || wasKilled) ? 0.30f
            : (becameWeak || isJust) ? 0.24f
                                     : 0.16f;
        camera_->AddShake(shakeAmount * shakeScale * impactScale,
                          shakeDuration);
        // 大ダウンは引いて規模を見せ、WEAK・撃破・ジャストは寄せて弾けさせる。
        // 通常命中では画角を動かさず、狙いを崩さない。
        if (becameDown) {
            camera_->AddFovPunch(0.045f * shakeScale * impactScale);
        } else if (becameWeak || (wasKilled && isReflect)) {
            camera_->AddFovPunch(-0.028f * shakeScale * impactScale);
        } else if (isJust) {
            camera_->AddFovPunch(-0.016f * shakeScale * impactScale);
        }
    }
}

void Player::ReleaseCoinShards(
    const VECTOR& coinPosition, bool isJust,
    const std::vector<std::unique_ptr<Enemy>>& enemies)
{
    const CoinTuning& coinTuning = tuningConfig_->GetValues().coin;
    const int shardCount = std::clamp(
        isJust ? coinTuning.shardJustCount : coinTuning.shardCount, 0, 32);
    const float radius = std::max(0.0f, coinTuning.shardRadius);
    if (shardCount <= 0 || radius <= 0.0f) {
        return;
    }
    // 破片はコインの位置から真下へ、扇状に広がって降り注ぐ。
    // 軌跡の線と粒の両方で、降る向きと届く範囲が読めるようにする。
    const unsigned int shardColor =
        isJust ? GetColor(255, 246, 195) : GetColor(255, 205, 95);
    for (int i = 0; i < shardCount; ++i) {
        const float angle = DX_PI_F * 2.0f * static_cast<float>(i) /
                                static_cast<float>(shardCount) +
                            coinPosition.x * 0.37f + coinPosition.z * 0.53f;
        // 軌跡の着地点は判定半径の内側に収める。輪の外へ線だけ
        // 伸びたり、逆に輪の内側へ線が届かなかったりしないようにする。
        const float spread = radius * (0.15f + 0.85f * RandomUnit(
                                                    spreadRandomSeed_));
        const float groundX = coinPosition.x + std::cos(angle) * spread;
        const float groundZ = coinPosition.z + std::sin(angle) * spread;
        const VECTOR groundPoint = VGet(
            groundX, Arena::GroundHeight(groundX, groundZ) + 0.05f,
            groundZ);
        AddTracer(coinPosition, groundPoint, shardColor, 0.20f, 0.030f);
    }
    // 粒の扇の開きは、コインの高さから地面へ届くまでの横移動が
    // 判定半径を越えない幅にする。高さが低いほど扇は広く見えるが、
    // 着地点は輪の内側に収まる。
    const float coinHeight = std::max(
        0.5f, coinPosition.y -
                  Arena::GroundHeight(coinPosition.x, coinPosition.z));
    const float shardSpreadRate =
        std::clamp(radius / coinHeight, 0.05f, 0.85f);
    SpawnDirectedParticles(coinPosition, shardColor, shardCount * 2, 13.0f,
                           0.075f, ParticleKind::Shard,
                           VGet(0.0f, -1.0f, 0.0f), shardSpreadRate);
    SpawnHitFlash(coinPosition, shardColor, isJust ? 0.95f : 0.70f, 0.13f,
                  isJust ? 10 : 7);
    const VECTOR groundCenter = VGet(
        coinPosition.x,
        Arena::GroundHeight(coinPosition.x, coinPosition.z) + 0.07f,
        coinPosition.z);
    SpawnShockwave(groundCenter, shardColor, radius, 0.34f, 0.0f, 0.09f,
                   false);
    if (audioManager_ != nullptr) {
        audioManager_->Play(SoundEffect::CoinShatter, 0.9f,
                            isJust ? 1.15f : 1.0f);
        audioManager_->Play(SoundEffect::CoinShardImpact, 0.75f,
                            isJust ? 1.1f : 0.95f);
    }
    // 判定は地面の輪（半径）と同じ範囲に限定する。カプセル半径を
    // 足すと、輪の外にいる敵までダメージを受けて見た目とずれる。
    float damage = std::max(0.0f, coinTuning.shardDamage);
    if (isJust) {
        damage *= std::max(0.0f, coinTuning.shardJustDamageScale);
    }
    for (const std::unique_ptr<Enemy>& enemy : enemies) {
        if (!enemy || enemy->IsDead()) {
            continue;
        }
        const VECTOR chest = enemy->GetChestPosition();
        const float deltaX = chest.x - coinPosition.x;
        const float deltaZ = chest.z - coinPosition.z;
        const float horizontalDistance =
            std::sqrt(deltaX * deltaX + deltaZ * deltaZ);
        // コインより下にいる敵だけが、降り注ぐ破片を受ける。
        if (horizontalDistance > radius ||
            chest.y > coinPosition.y + 1.0f) {
            continue;
        }
        ApplyShotHit(*enemy, chest, damage, 4.0f, false, isJust, true);
    }
    // 破片が降り注ぐ範囲に置きコインがあれば、破片が当たって誘爆する。
    // 置きコインは地面にあるため、コインより下にあるものだけが対象。
    TriggerPlacedCoinChain(coinPosition, radius, DetonationSource::Shard, 0);
}

void Player::SchedulePlacedCoinDetonation(Coin& coin,
                                          DetonationSource source,
                                          float delaySeconds, int chainDepth)
{
    if (!coin.isAlive || !coin.isPlaced || coin.isDetonationPending) {
        return;
    }
    coin.isDetonationPending = true;
    coin.detonationDelaySeconds = std::max(0.0f, delaySeconds);
    coin.detonationSource = static_cast<int>(source);
    coin.detonationChainDepth = std::max(0, chainDepth);
    // 導火線の火花で、誘爆が予約されたことが見て分かるようにする。
    SpawnHitFlash(coin.position, GetColor(255, 190, 90), 0.55f, 0.12f, 7);
    SpawnVfxParticles(coin.position, GetColor(255, 180, 80), 10, 3.0f,
                      0.05f, ParticleKind::Spark);
}

void Player::TriggerPlacedCoinChain(const VECTOR& center, float reachRadius,
                                    DetonationSource source, int chainDepth)
{
    if (reachRadius <= 0.0f) {
        return;
    }
    const float delayStep = std::clamp(
        tuningConfig_->GetValues().coin.chainDetonationDelaySeconds, 0.0f,
        1.0f);
    // 近い置きコインから順に誘爆するよう、距離順に予約する。
    std::array<Coin*, 5> targets{};
    std::array<float, 5> distances{};
    int targetCount = 0;
    for (Coin& coin : coins_) {
        if (!coin.isAlive || !coin.isPlaced || coin.isDetonationPending) {
            continue;
        }
        const float deltaX = coin.position.x - center.x;
        const float deltaZ = coin.position.z - center.z;
        const float distance = std::sqrt(deltaX * deltaX + deltaZ * deltaZ);
        if (distance > reachRadius) {
            continue;
        }
        // 破片は上から降るため、中心より上にある置きコインには当たらない。
        if (source == DetonationSource::Shard &&
            coin.position.y > center.y + 1.0f) {
            continue;
        }
        targets[static_cast<size_t>(targetCount)] = &coin;
        distances[static_cast<size_t>(targetCount)] = distance;
        ++targetCount;
    }
    for (int i = 0; i < targetCount; ++i) {
        for (int j = i + 1; j < targetCount; ++j) {
            if (distances[static_cast<size_t>(j)] <
                distances[static_cast<size_t>(i)]) {
                std::swap(distances[static_cast<size_t>(i)],
                          distances[static_cast<size_t>(j)]);
                std::swap(targets[static_cast<size_t>(i)],
                          targets[static_cast<size_t>(j)]);
            }
        }
    }
    for (int i = 0; i < targetCount; ++i) {
        SchedulePlacedCoinDetonation(
            *targets[static_cast<size_t>(i)], source,
            delayStep * static_cast<float>(i + 1), chainDepth + 1);
    }
}

void Player::DetonatePlacedCoin(
    const VECTOR& coinPosition,
    const std::vector<std::unique_ptr<Enemy>>& enemies,
    DetonationSource source, int chainDepth)
{
    const CoinTuning& coinTuning = tuningConfig_->GetValues().coin;
    const float radius = std::max(0.0f, coinTuning.placedExplosionRadius);
    const float damage = std::max(0.0f, coinTuning.placedExplosionDamage);
    const float effectScale =
        std::clamp(coinTuning.explosionEffectScale, 0.0f, 3.0f);
    const bool isChain = source != DetonationSource::Shot;
    if (effectScale > 0.01f) {
        // 閃光・火花・破片・煙・衝撃波を重ね、爆発らしく派手にする。
        // 粒は固定長バッファとVFX量設定で上限が守られるため、
        // 誘爆が同時多発しても確保や描画が際限なく増えることはない。
        const auto scaled = [effectScale](int count) {
            return static_cast<int>(count * effectScale + 0.5f);
        };
        SpawnHitFlash(coinPosition, GetColor(255, 236, 175),
                      1.55f * effectScale, 0.20f, 12);
        // 空中コインの破片ショットガンを逆さまにした形にする。
        // 地面のコインから扇状に上へ噴き上がる破片と、その軌跡の線で、
        // 起爆範囲の輪の内側から吹き上がっていることが読めるようにする。
        const int upwardShardCount =
            std::max(6, scaled(14));
        for (int i = 0; i < upwardShardCount; ++i) {
            const float angle = DX_PI_F * 2.0f *
                                    static_cast<float>(i) /
                                    static_cast<float>(upwardShardCount) +
                                coinPosition.x * 0.37f +
                                coinPosition.z * 0.53f;
            const float spread = radius * (0.25f + 0.70f * RandomUnit(
                                                        spreadRandomSeed_));
            const VECTOR tip = VGet(
                coinPosition.x + std::cos(angle) * spread,
                coinPosition.y + 2.2f + 1.3f * RandomUnit(
                                              spreadRandomSeed_),
                coinPosition.z + std::sin(angle) * spread);
            AddTracer(VAdd(coinPosition, VGet(0.0f, 0.08f, 0.0f)), tip,
                      GetColor(255, 226, 140), 0.24f, 0.035f);
        }
        SpawnDirectedParticles(coinPosition, GetColor(255, 226, 140),
                               scaled(46), 11.0f, 0.085f,
                               ParticleKind::Shard, VGet(0.0f, 1.0f, 0.0f),
                               0.55f);
        SpawnDirectedParticles(coinPosition, GetColor(255, 170, 70),
                               scaled(30), 8.5f, 0.060f,
                               ParticleKind::Streak, VGet(0.0f, 1.0f, 0.0f),
                               0.65f);
        SpawnVfxParticles(coinPosition, GetColor(255, 205, 95), scaled(30),
                          5.5f, 0.085f, ParticleKind::Spark);
        SpawnVfxParticles(
            VAdd(coinPosition, VGet(0.0f, 0.35f, 0.0f)),
            GetColor(96, 88, 84), scaled(14), 1.6f, 0.30f,
            ParticleKind::Smoke);
        SpawnVfxParticles(coinPosition, GetColor(70, 62, 58), scaled(18),
                          6.5f, 0.070f, ParticleKind::Debris);
        // 地面を走る放射状の光で、爆発の広がりを読めるようにする。
        for (int i = 0; i < 8; ++i) {
            const float angle = DX_PI_F * 2.0f * static_cast<float>(i) / 8.0f +
                                coinPosition.x * 0.41f + coinPosition.z * 0.29f;
            const VECTOR tip = VGet(
                coinPosition.x + std::cos(angle) * radius * 0.92f,
                coinPosition.y + 0.10f,
                coinPosition.z + std::sin(angle) * radius * 0.92f);
            AddTracer(VAdd(coinPosition, VGet(0.0f, 0.12f, 0.0f)), tip,
                      GetColor(255, 205, 110), 0.22f, 0.045f);
        }
        SpawnShockwave(VGet(coinPosition.x, coinPosition.y + 0.05f,
                            coinPosition.z),
                       GetColor(255, 190, 80), radius, 0.48f, 0.0f, 0.16f,
                       false);
        SpawnShockwave(VGet(coinPosition.x, coinPosition.y + 0.05f,
                            coinPosition.z),
                       GetColor(255, 150, 60), radius * 1.15f, 0.55f, 0.09f,
                       0.10f, false);
        SpawnShockwave(coinPosition, GetColor(255, 240, 190),
                       radius * 0.70f, 0.40f, 0.04f, 0.10f, true);
    }
    if (audioManager_ != nullptr) {
        audioManager_->Play(SoundEffect::CoinExplosion, 1.0f,
                            isChain ? 1.05f : 0.95f);
        if (!isChain) {
            audioManager_->PlayVoice(VoiceLine::PlacedDetonate);
        }
        if (isChain) {
            // 誘爆は連鎖が進むほど音程を上げ、つながっている感を出す。
            audioManager_->Play(
                SoundEffect::CoinChainExplosion, 0.9f,
                1.0f + 0.08f * static_cast<float>(std::min(chainDepth, 5)));
        }
    }
    if (camera_ != nullptr) {
        // 誘爆の連鎖で揺れが積み上がりすぎないよう、段数で少し弱める。
        const float chainShakeScale =
            1.0f / (1.0f + 0.35f * static_cast<float>(chainDepth));
        camera_->AddShake(
            0.14f * effectScale * chainShakeScale *
                std::clamp(tuningConfig_->GetValues().gameplay.shakeScale,
                           0.0f, 3.0f),
            0.28f);
    }
    AddStylePoints(isChain ? 60.0f : 40.0f);
    ++placedCoinDetonationCount_;
    for (const std::unique_ptr<Enemy>& enemy : enemies) {
        if (!enemy || enemy->IsDead()) {
            continue;
        }
        const VECTOR chest = enemy->GetChestPosition();
        const float deltaX = chest.x - coinPosition.x;
        const float deltaZ = chest.z - coinPosition.z;
        const float horizontalDistance =
            std::sqrt(deltaX * deltaX + deltaZ * deltaZ);
        if (horizontalDistance > radius + enemy->GetCapsuleRadius()) {
            continue;
        }
        ApplyShotHit(*enemy, chest, damage, 8.0f, false, false, true);
    }
    // 起爆範囲の円が重なる他の置きコインは、爆発を受けて誘爆する。
    // 円同士の重なりなので、中心間距離が半径2つ分以内なら届く。
    TriggerPlacedCoinChain(coinPosition, radius * 2.0f,
                           DetonationSource::Explosion, chainDepth);
}

void Player::ThrowCoins(int count)
{
    const CoinTuning& coinTuning = tuningConfig_->GetValues().coin;
    count = std::clamp(count, 0,
                       std::min(availableCoinCount_, GetMaxCoinCount()));
    if (count <= 0 || coinThrowCooldownTimer_ > 0.0f) {
        return;
    }
    // 空きスロットを数え、実際に投げられる枚数へ丸める。
    // 置きコインで枠が埋まっている場合は、古い置きコインから空けて
    // 投げ直せるようにする（起爆の選択は新しい投げを優先する）。
    int freeSlotCount = 0;
    for (const Coin& coin : coins_) {
        if (!coin.isAlive) {
            ++freeSlotCount;
        }
    }
    while (freeSlotCount < count) {
        Coin* oldestPlaced = nullptr;
        for (Coin& coin : coins_) {
            if (coin.isAlive && coin.isPlaced &&
                (oldestPlaced == nullptr ||
                 coin.ageSeconds > oldestPlaced->ageSeconds)) {
                oldestPlaced = &coin;
            }
        }
        if (oldestPlaced == nullptr) {
            break;
        }
        oldestPlaced->isAlive = false;
        oldestPlaced->isPlaced = false;
        oldestPlaced->isDetonationPending = false;
        ++freeSlotCount;
    }
    count = std::min(count, freeSlotCount);
    if (count <= 0) {
        return;
    }
    availableCoinCount_ -= count;
    coinThrowActionTimer_ = 0.45f;
    coinThrowCooldownTimer_ = GameParameters::kCoinThrowIntervalSeconds;

    const VECTOR forward = GetCameraForwardXZ();
    targetYaw_ = std::atan2(forward.x, forward.z);
    currentYaw_ = targetYaw_;

    // 左手が見つかれば手元から、無ければ従来の肩越し位置から投げる。
    const VECTOR right = VGet(forward.z, 0.0f, -forward.x);
    const TuningVector3& throwOffset = coinTuning.throwOffset;
    VECTOR basePosition;
    VECTOR handPosition;
    VECTOR handRight;
    VECTOR handUp;
    VECTOR handForward;
    if (GetHandTransform(false, handPosition, handRight, handUp,
                         handForward)) {
        basePosition = VAdd(handPosition, VScale(forward, 0.28f));
        basePosition.y += 0.10f;
    } else {
        basePosition = VAdd(position_, VGet(0.0f, throwOffset.y, 0.0f));
        basePosition = VAdd(basePosition, VScale(forward, throwOffset.z));
        basePosition = VAdd(basePosition, VScale(right, throwOffset.x));
    }

    int thrownCount = 0;
    for (Coin& coin : coins_) {
        if (coin.isAlive || thrownCount >= count) {
            continue;
        }
        // 頂点がそろうよう上向き初速は全枚そろえ、横方向だけ散らす。
        const float lateralOffset =
            (static_cast<float>(thrownCount) -
             static_cast<float>(count - 1) * 0.5f) *
            std::max(0.0f, coinTuning.throwSpreadSpeed);
        const float randomSpread =
            (RandomUnit(spreadRandomSeed_) * 2.0f - 1.0f) *
            std::max(0.0f, coinTuning.throwRandomSpreadSpeed);
        coin.isAlive = true;
        coin.isPlaced = false;
        coin.isDetonationPending = false;
        coin.isWeakMarkThrow = false;
        coin.placedTimer = 0.0f;
        coin.throwOrder = nextCoinThrowOrder_++;
        coin.reflectCandidate = nullptr;
        coin.position = VAdd(basePosition,
                             VScale(right, lateralOffset * 0.22f));
        coin.velocity = VGet(
            forward.x * std::max(0.0f, coinTuning.forwardSpeed) +
                right.x * (lateralOffset + randomSpread),
            std::max(0.5f, coinTuning.upwardSpeed),
            forward.z * std::max(0.0f, coinTuning.forwardSpeed) +
                right.z * (lateralOffset + randomSpread));
        coin.ageSeconds = 0.0f;
        coin.flipAngle = 0.0f;
        coin.spinAngle = 0.0f;
        coin.spinAxis = right;
        coin.trailPointCount = 0;
        coin.nextTrailPointIndex = 0;
        coin.trailSampleTimer = 0.0f;
        coin.sparkTimer = 0.0f;
        ++thrownCount;
    }
    if (thrownCount <= 0) {
        return;
    }
    if (audioManager_ != nullptr) {
        audioManager_->Play(SoundEffect::CoinThrow);
        audioManager_->PlayVoice(VoiceLine::CoinThrow);
    }
    if (effectManager_ != nullptr) {
        effectManager_->Play(EffectEvent::CoinThrow, basePosition,
                             currentYaw_);
    }
    // 予兆音は投げた枚数分、頂点へ向けてピッチを上げながら鳴らす。
    // 頂点までの実時間は、コイン側の時間倍率で割り戻して求める。
    const float apexSeconds =
        (std::max(0.5f, coinTuning.upwardSpeed) /
         std::max(0.5f, coinTuning.gravity)) /
        std::max(0.05f, coinTuning.timescale);
    omenSoundCount_ = thrownCount;
    omenSoundPlayedCount_ = 0;
    omenSoundInterval_ = apexSeconds / static_cast<float>(thrownCount + 1);
    omenSoundTimer_ = omenSoundInterval_;
    // テンポ同期: 予兆音をBGM（152BPM）の16分音符グリッドへ寄せる。
    // 最初の音の位相と間隔の両方を量子化し、最後の音が頂点を
    // 超えない範囲に収める。設定で切れる。
    if (audioManager_ != nullptr &&
        tuningConfig_->GetValues().audio.omenTempoSyncEnabled) {
        const float grid = audioManager_->SixteenthNoteSeconds();
        if (grid > 0.0f) {
            omenSoundInterval_ =
                std::max(grid, std::round(omenSoundInterval_ / grid) * grid);
            omenSoundTimer_ =
                audioManager_->QuantizeDelayToBeat(omenSoundInterval_);
            // 量子化で最後の音が頂点を超える場合は間隔を詰める。
            const float lastOmenSeconds =
                omenSoundTimer_ +
                omenSoundInterval_ *
                    static_cast<float>(std::max(0, thrownCount - 1));
            if (lastOmenSeconds > apexSeconds && thrownCount > 1) {
                omenSoundInterval_ = std::max(
                    grid * 0.5f,
                    (apexSeconds - omenSoundTimer_) /
                        static_cast<float>(thrownCount - 1));
            }
        }
    }
    RequestUpperAction(AnimatorState::CoinThrow);
}


Player::Coin* Player::AcquireCoinSlot()
{
    for (Coin& coin : coins_) {
        if (!coin.isAlive) {
            return &coin;
        }
    }
    Coin* oldestPlaced = nullptr;
    for (Coin& coin : coins_) {
        if (coin.isAlive && coin.isPlaced &&
            (oldestPlaced == nullptr ||
             coin.ageSeconds > oldestPlaced->ageSeconds)) {
            oldestPlaced = &coin;
        }
    }
    if (oldestPlaced != nullptr) {
        oldestPlaced->isAlive = false;
        oldestPlaced->isPlaced = false;
        oldestPlaced->isDetonationPending = false;
        oldestPlaced->isWeakMarkThrow = false;
    }
    return oldestPlaced;
}

void Player::PlaceCoin()
{
    const CoinTuning& coinTuning = tuningConfig_->GetValues().coin;
    if (availableCoinCount_ <= 0 || coinThrowCooldownTimer_ > 0.0f ||
        coinTuning.placedLifetimeSeconds <= 0.0f) {
        return;
    }
    Coin* slot = AcquireCoinSlot();
    if (slot == nullptr) {
        return;
    }
    const VECTOR forward = GetCameraForwardXZ();
    const VECTOR right = VGet(forward.z, 0.0f, -forward.x);
    // 前方の開けた地面へ置く。建築物の中へ入らないよう候補をずらして探す。
    const float baseDistance =
        std::clamp(coinTuning.placedForwardDistance, 0.5f, 8.0f);
    const float distances[] = {baseDistance, baseDistance * 0.7f,
                               baseDistance * 1.35f, 1.2f};
    const float laterals[] = {0.0f, 0.9f, -0.9f, 1.8f, -1.8f};
    VECTOR placedPosition = position_;
    bool isFound = false;
    for (float distance : distances) {
        for (float lateral : laterals) {
            VECTOR candidate = VAdd(
                position_,
                VAdd(VScale(forward, distance), VScale(right, lateral)));
            // チュートリアル練習場では境界が内側にあるため、
            // 現在のステージの広さで収める。
            const float stageLimit = Arena::ActiveHalfSize() - 1.0f;
            candidate.x = std::clamp(candidate.x, -stageLimit, stageLimit);
            candidate.z = std::clamp(candidate.z, -stageLimit, stageLimit);
            if (Arena::IsPositionBlocked(candidate.x, candidate.z, 0.45f)) {
                continue;
            }
            candidate.y =
                Arena::GroundHeight(candidate.x, candidate.z) + 0.06f;
            placedPosition = candidate;
            isFound = true;
            break;
        }
        if (isFound) {
            break;
        }
    }
    if (!isFound) {
        placedPosition.y =
            Arena::GroundHeight(placedPosition.x, placedPosition.z) + 0.06f;
    }
    --availableCoinCount_;
    coinThrowActionTimer_ = 0.45f;
    coinThrowCooldownTimer_ = GameParameters::kCoinThrowIntervalSeconds;
    targetYaw_ = std::atan2(forward.x, forward.z);
    currentYaw_ = targetYaw_;
    slot->isAlive = true;
    slot->isPlaced = true;
    slot->isDetonationPending = false;
    slot->isWeakMarkThrow = false;
    slot->placedTimer = coinTuning.placedLifetimeSeconds;
    slot->throwOrder = nextCoinThrowOrder_++;
    slot->reflectCandidate = nullptr;
    slot->position = placedPosition;
    slot->velocity = VGet(0.0f, 0.0f, 0.0f);
    slot->ageSeconds = 0.0f;
    slot->flipAngle = 0.0f;
    slot->spinAngle = 0.0f;
    slot->spinAxis = right;
    slot->trailPointCount = 0;
    slot->nextTrailPointIndex = 0;
    slot->trailSampleTimer = 0.0f;
    slot->sparkTimer = 0.0f;
    if (audioManager_ != nullptr) {
        audioManager_->Play(SoundEffect::CoinPlace);
    }
    SpawnHitFlash(placedPosition, GetColor(255, 220, 130), 0.45f, 0.10f, 6);
    SpawnShockwave(placedPosition, GetColor(255, 205, 95), 0.85f, 0.28f,
                   0.0f, 0.06f, false);
    RequestUpperAction(AnimatorState::CoinThrow);
}

void Player::ThrowWeakMarkCoin(
    const std::vector<std::unique_ptr<Enemy>>& enemies)
{
    const CoinTuning& coinTuning = tuningConfig_->GetValues().coin;
    if (availableCoinCount_ <= 0 || coinThrowCooldownTimer_ > 0.0f ||
        camera_ == nullptr) {
        return;
    }
    const VECTOR forward = GetCameraForwardXZ();
    const VECTOR right = VGet(forward.z, 0.0f, -forward.x);
    VECTOR aimDirection = camera_->GetAimDirection();
    const float aimDirectionLength = VSize(aimDirection);
    if (aimDirectionLength <= 0.001f) {
        return;
    }
    aimDirection = VScale(aimDirection, 1.0f / aimDirectionLength);
    VECTOR basePosition;
    VECTOR handPosition;
    VECTOR handRight;
    VECTOR handUp;
    VECTOR handForward;
    if (GetHandTransform(false, handPosition, handRight, handUp,
                         handForward)) {
        basePosition = VAdd(handPosition, VScale(forward, 0.28f));
        basePosition.y += 0.10f;
    } else {
        basePosition = VAdd(position_, VGet(0.0f, 1.45f, 0.0f));
        basePosition = VAdd(basePosition, VScale(forward, 0.6f));
    }
    // レティクル中心のレイが当たる点へ、手元から向けて投げる。
    // カメラ方向と平行に投げると肩越しの視差分だけずれ、特に
    // 近距離で狙った敵の横を通り過ぎてしまう。
    const VECTOR aimOrigin = camera_->GetPosition();
    const float obstacleDistance = Arena::RaycastDistance(
        aimOrigin, aimDirection, GameParameters::kShootRange);
    float targetDistance = GameParameters::kShootRange;
    if (obstacleDistance >= 0.0f) {
        targetDistance = obstacleDistance;
    }
    for (const std::unique_ptr<Enemy>& enemy : enemies) {
        if (!enemy || enemy->IsDead()) {
            continue;
        }
        const float enemyDistance =
            enemy->RaycastCapsule(aimOrigin, aimDirection);
        if (enemyDistance >= 0.0f && enemyDistance < targetDistance &&
            (obstacleDistance < 0.0f ||
             enemyDistance <= obstacleDistance + 0.2f)) {
            targetDistance = enemyDistance;
        }
    }
    const VECTOR targetPosition =
        VAdd(aimOrigin, VScale(aimDirection, targetDistance));
    VECTOR direction = VSub(targetPosition, basePosition);
    const float directionLength = VSize(direction);
    if (directionLength <= 0.001f) {
        direction = aimDirection;
    } else {
        direction = VScale(direction, 1.0f / directionLength);
    }
    Coin* slot = AcquireCoinSlot();
    if (slot == nullptr) {
        return;
    }
    --availableCoinCount_;
    coinThrowActionTimer_ = 0.45f;
    coinThrowCooldownTimer_ = GameParameters::kCoinThrowIntervalSeconds;
    targetYaw_ = std::atan2(forward.x, forward.z);
    currentYaw_ = targetYaw_;
    slot->isAlive = true;
    slot->isPlaced = false;
    slot->isDetonationPending = false;
    slot->isWeakMarkThrow = true;
    slot->placedTimer = 0.0f;
    slot->throwOrder = nextCoinThrowOrder_++;
    slot->reflectCandidate = nullptr;
    slot->position = basePosition;
    slot->velocity =
        VScale(direction, std::clamp(coinTuning.weakMarkThrowSpeed, 5.0f,
                                     60.0f));
    slot->ageSeconds = 0.0f;
    slot->flipAngle = 0.0f;
    slot->spinAngle = 0.0f;
    slot->spinAxis = right;
    slot->trailPointCount = 0;
    slot->nextTrailPointIndex = 0;
    slot->trailSampleTimer = 0.0f;
    slot->sparkTimer = 0.0f;
    if (audioManager_ != nullptr) {
        audioManager_->Play(SoundEffect::CoinThrow, 0.9f, 1.15f);
    }
    RequestUpperAction(AnimatorState::CoinThrow);
}

void Player::ToggleCoinReload()
{
    if (IsDead()) {
        return;
    }
    if (!isCoinReloadActive_) {
        if (availableCoinCount_ >= GetMaxCoinCount()) {
            return;
        }
        isCoinReloadActive_ = true;
        coinReloadBarPosition_ = 0.0f;
        coinReloadBarDirection_ = 1.0f;
        coinReloadTripCount_ = 0;
        coinReloadResultTimer_ = 0.0f;
        if (audioManager_ != nullptr) {
            audioManager_->Play(SoundEffect::ReloadStart, 0.7f);
        }
        return;
    }
    const CoinTuning& coinTuning = tuningConfig_->GetValues().coin;
    const bool isSuccess =
        std::abs(coinReloadBarPosition_ -
                 std::clamp(coinTuning.activeReloadJustCenter, 0.0f, 1.0f)) <=
        std::clamp(coinTuning.activeReloadJustHalfWidth, 0.01f, 0.5f);
    FinishCoinReload(isSuccess);
}

void Player::FinishCoinReload(bool isSuccess)
{
    isCoinReloadActive_ = false;
    coinReloadResultSuccess_ = isSuccess;
    coinReloadResultTimer_ = 0.9f;
    if (isSuccess) {
        ++coinReloadSuccessCount_;
        availableCoinCount_ = GetMaxCoinCount();
    } else {
        const int recovery = std::clamp(
            tuningConfig_->GetValues().coin.activeReloadFailRecovery, 0,
            GameParameters::kMaxCoinCount);
        availableCoinCount_ = std::min(GetMaxCoinCount(),
                                       availableCoinCount_ + recovery);
    }
    if (audioManager_ != nullptr) {
        audioManager_->Play(isSuccess ? SoundEffect::CoinReloadSuccess
                                      : SoundEffect::DryFire,
                            isSuccess ? 1.0f : 0.7f);
    }
}

void Player::Shoot(const std::vector<std::unique_ptr<Enemy>>& enemies,
                   Enemy* preferredTarget)
{
    if (camera_ == nullptr || shootCooldownTimer_ > 0.0f ||
        IsReloading() || magazineAmmo_ <= 0) {
        return;
    }
    const GunTuning& gunTuning = tuningConfig_->GetValues().gun;
    shootCooldownTimer_ = std::max(0.01f, gunTuning.fireIntervalSeconds);
    muzzleFlashTimer_ = kMuzzleFlashSeconds;
    shootActionTimer_ = 0.14f;
    --magazineAmmo_;
    reticleSpreadDegrees_ = std::min(
        12.0f, reticleSpreadDegrees_ +
                   std::max(0.0f, gunTuning.spreadBloomPerShotDegrees));
    if (camera_ != nullptr) {
        camera_->AddRecoil(0.010f * std::max(0.0f, gunTuning.recoilStrength));
    }
    if (audioManager_ != nullptr) {
        audioManager_->Play(SoundEffect::Shoot);
    }
    if (effectManager_ != nullptr) {
        effectManager_->Play(EffectEvent::Muzzle, GetMuzzlePosition(),
                             currentYaw_);
    }
    // 銃口の火花と薄い煙。Effekseer素材が無くても発射が読める。
    SpawnDirectedParticles(GetMuzzlePosition(), GetColor(255, 214, 130), 7,
                           5.5f, 0.040f, ParticleKind::Streak,
                           camera_->GetAimDirection(), 0.35f);
    SpawnVfxParticles(GetMuzzlePosition(), GetColor(150, 145, 140), 2, 0.7f,
                      0.12f, ParticleKind::Smoke);

    const VECTOR forward = GetCameraForwardXZ();
    targetYaw_ = std::atan2(forward.x, forward.z);
    RequestUpperAction(AnimatorState::Shoot);

    // 照準はカメラ中央。レティクルの拡散を実際の弾道へ反映する。
    const VECTOR origin = camera_->GetPosition();
    VECTOR direction = camera_->GetAimDirection();
    {
        const VECTOR aimRight =
            VNorm(VCross(VGet(0.0f, 1.0f, 0.0f), direction));
        const VECTOR aimUp = VNorm(VCross(direction, aimRight));
        const float spreadRadians =
            reticleSpreadDegrees_ * DX_PI_F / 180.0f;
        const float angle = RandomUnit(spreadRandomSeed_) * DX_PI_F * 2.0f;
        const float radius = std::sqrt(RandomUnit(spreadRandomSeed_)) *
                             std::tan(std::max(0.0f, spreadRadians));
        direction = VNorm(VAdd(
            direction,
            VAdd(VScale(aimRight, std::cos(angle) * radius),
                 VScale(aimUp, std::sin(angle) * radius))));
    }
    const VECTOR muzzle = GetMuzzlePosition();

    Coin* hitCoin = nullptr;
    float coinDistance = GameParameters::kShootRange;
    for (Coin& coin : coins_) {
        if (!coin.isAlive || coin.isWeakMarkThrow) {
            continue;
        }
        const float distance = RaySphereDistance(
            origin, direction, coin.position, GameParameters::kCoinHitRadius);
        if (distance >= 0.0f && distance < coinDistance) {
            coinDistance = distance;
            hitCoin = &coin;
        }
    }

    // 柱や遮蔽物に当たる場合は、そこで弾が止まる。
    const float obstacleDistance =
        Arena::RaycastDistance(origin, direction, GameParameters::kShootRange);

    Enemy* hitEnemy = nullptr;
    float enemyDistance = GameParameters::kShootRange;
    VECTOR enemyHitPosition = VGet(0.0f, 0.0f, 0.0f);
    for (const std::unique_ptr<Enemy>& enemy : enemies) {
        if (!enemy || enemy->IsDead()) {
            continue;
        }
        const float distance = enemy->RaycastCapsule(origin, direction);
        if (distance >= 0.0f && distance < enemyDistance) {
            enemyDistance = distance;
            hitEnemy = enemy.get();
            enemyHitPosition = VAdd(origin, VScale(direction, distance));
        }
    }

    // 遮蔽物の向こうにあるコインや敵へは当たらない。
    if (obstacleDistance >= 0.0f) {
        if (coinDistance > obstacleDistance + 0.2f) {
            hitCoin = nullptr;
        }
        if (enemyDistance > obstacleDistance + 0.2f) {
            hitEnemy = nullptr;
        }
    }

    // 置きコインを撃つと、その場で範囲起爆する。空中コインの連鎖とは
    // 別扱いにし、置いた場所で使う選択を残す。
    if (hitCoin != nullptr && hitCoin->isPlaced &&
        coinDistance <= enemyDistance + 2.0f) {
        const VECTOR placedPosition = hitCoin->position;
        hitCoin->isAlive = false;
        hitCoin->isPlaced = false;
        hitCoin->isDetonationPending = false;
        hitCoin->placedTimer = 0.0f;
        AddTracer(muzzle, placedPosition, GetColor(255, 225, 130), 0.10f,
                  0.05f);
        DetonatePlacedCoin(placedPosition, enemies);
        if (magazineAmmo_ <= 0) {
            StartReload();
        }
        return;
    }

    // コインが敵より少し奥にあっても、狙った反射を優先して気持ちよく当てる。
    if (hitCoin != nullptr && !hitCoin->isPlaced &&
        coinDistance <= enemyDistance + 2.0f) {
        // 狙ったコインを起点に、残りの空中コインを投げた順へ連鎖させる。
        // 全コインの頂点がそろっているときだけジャストになる。
        const bool isJust = IsJustWindow();
        std::array<Coin*, GameParameters::kMaxCoinCount> chainCoins{};
        int chainCount = 0;
        chainCoins[static_cast<size_t>(chainCount++)] = hitCoin;
        for (Coin& coin : coins_) {
            if (&coin != hitCoin && coin.isAlive && !coin.isPlaced &&
                !coin.isWeakMarkThrow) {
                chainCoins[static_cast<size_t>(chainCount++)] = &coin;
            }
        }
        // 狙ったコインを先頭に固定し、残りは投げた順へ並べる。
        std::sort(chainCoins.begin() + 1, chainCoins.begin() + chainCount,
                  [](const Coin* left, const Coin* right) {
                      return left->throwOrder < right->throwOrder;
                  });
        std::array<VECTOR, GameParameters::kMaxCoinCount> chainPositions{};
        for (int i = 0; i < chainCount; ++i) {
            chainPositions[static_cast<size_t>(i)] =
                chainCoins[static_cast<size_t>(i)]->position;
        }
        // 反射先は連鎖の最後のコインの候補を優先し、無ければ各コインの
        // 候補を後ろから探す。ガイド表示と同じ選択を使う。
        Enemy* targetEnemy = nullptr;
        VECTOR targetPosition = VGet(0.0f, 0.0f, 0.0f);
        for (int i = chainCount - 1; i >= 0; --i) {
            Coin* coin = chainCoins[static_cast<size_t>(i)];
            if (coin->reflectCandidate != nullptr &&
                !coin->reflectCandidate->IsDead()) {
                targetEnemy = coin->reflectCandidate;
                targetPosition = coin->reflectCandidatePosition;
                break;
            }
        }
        if (targetEnemy == nullptr && preferredTarget != nullptr &&
            !preferredTarget->IsDead()) {
            targetEnemy = preferredTarget;
            targetPosition = preferredTarget->GetChestPosition();
        }
        const VECTOR firstCoinPosition = chainPositions[0];
        for (Coin& coin : coins_) {
            if (!coin.isPlaced && !coin.isWeakMarkThrow) {
                coin.isAlive = false;
            }
            coin.reflectCandidate = nullptr;
        }
        // 連鎖のあと、コインは連鎖の順に1枚ずつ砕けて真下へ
        // 破片を降らせる。枚数が多いほど巻き込む範囲が増える。
        for (int i = 0; i < chainCount; ++i) {
            CoinShatter& shatter = coinShatters_[static_cast<size_t>(i)];
            shatter.isPending = true;
            shatter.position = chainPositions[static_cast<size_t>(i)];
            shatter.delaySeconds =
                std::max(0.0f, tuningConfig_->GetValues()
                                   .coin.shardDelaySeconds) *
                static_cast<float>(i);
            shatter.isJust = isJust;
        }
        omenSoundCount_ = 0;
        omenSoundPlayedCount_ = 0;
        if (isJust) {
            ++justShotCount_;
        }

        if (audioManager_ != nullptr) {
            audioManager_->Play(SoundEffect::CoinHit);
            audioManager_->Play(
                isJust ? SoundEffect::JustShot : SoundEffect::Reflect,
                1.0f,
                1.0f + 0.03f * static_cast<float>(
                                   std::min(chainCount - 1, 4)));
            audioManager_->PlayVoice(isJust ? VoiceLine::Just
                                            : VoiceLine::Ricochet);
        }
        if (effectManager_ != nullptr) {
            effectManager_->Play(EffectEvent::CoinHit, firstCoinPosition,
                                 currentYaw_);
            effectManager_->Play(isJust ? EffectEvent::JustReflect
                                        : EffectEvent::Reflect,
                                 firstCoinPosition, currentYaw_);
        }
        // プレイヤー→狙ったコイン→残りのコイン→敵へ、太い光のラインでつなぐ。
        const unsigned int chainColor =
            isJust ? GetColor(255, 246, 195) : GetColor(255, 205, 95);
        const float impactScale = std::clamp(
            tuningConfig_->GetValues().gameplay.impactFeedbackScale, 0.0f,
            3.0f);
        const float chainWidth =
            (isJust ? 0.110f : 0.075f) *
            (0.5f + 0.5f * std::min(GetVfxAmount(), 1.5f)) *
            std::clamp(impactScale, 0.5f, 1.6f);
        const float chainTracerSeconds =
            (isJust ? 0.26f : 0.20f) *
            std::clamp(impactScale, 0.6f, 1.4f);
        // 弾道は区間ごとに少しずつ現れ、目で追えるようにする。
        // ダメージとジャスト判定は即時のまま、見え方だけをずらす。
        // ジャスト時は少し短くし、爽快感を落とさない。
        const float chainStepDelay =
            std::clamp(tuningConfig_->GetValues()
                           .coin.chainTracerDelaySeconds,
                       0.0f, 0.15f) *
            (isJust ? 0.8f : 1.0f);
        const float chainTotalDelay =
            chainStepDelay * static_cast<float>(chainCount);
        AddTracer(muzzle, firstCoinPosition, GetColor(255, 225, 130),
                  chainTracerSeconds * 0.8f + chainTotalDelay, chainWidth,
                  0.0f);
        for (int i = 0; i < chainCount; ++i) {
            const VECTOR& from = chainPositions[static_cast<size_t>(i)];
            // 連鎖が進むほど閃光と輪を大きくし、勢いが増していく形にする。
            // 枚数が多くても上限を置き、コイン同士を隠さない。
            const float chainRate =
                chainCount > 1
                    ? static_cast<float>(i) / static_cast<float>(chainCount - 1)
                    : 1.0f;
            SpawnHitFlash(from, chainColor,
                          (isJust ? 0.85f : 0.60f) + 0.35f * chainRate,
                          isJust ? 0.15f : 0.11f, isJust ? 10 : 7,
                          chainStepDelay * static_cast<float>(i));
            SpawnDirectedParticles(from, GetColor(255, 226, 140),
                                   (isJust ? 16 : 10) + i * 2, 7.0f, 0.050f,
                                   ParticleKind::Streak,
                                   VGet(0.0f, 1.0f, 0.0f), 1.0f);
            SpawnVfxParticles(from, GetColor(255, 215, 90),
                              isJust ? 12 : 8, 3.5f, 0.065f,
                              ParticleKind::Spark);
            SpawnShockwave(from, chainColor,
                           (isJust ? 1.55f : 1.05f) + 0.45f * chainRate,
                           isJust ? 0.36f : 0.28f,
                           chainStepDelay * static_cast<float>(i), 0.09f,
                           true);
            if (isJust) {
                SpawnShockwave(from, GetColor(255, 246, 205),
                               1.05f + 0.35f * chainRate, 0.30f,
                               0.06f + chainStepDelay *
                                           static_cast<float>(i),
                               0.055f, true);
            }
            if (i + 1 < chainCount) {
                AddTracer(from, chainPositions[static_cast<size_t>(i + 1)],
                          chainColor,
                          chainTracerSeconds + chainTotalDelay -
                              chainStepDelay * static_cast<float>(i + 1),
                          chainWidth,
                          chainStepDelay * static_cast<float>(i + 1));
            }
        }
        const VECTOR lastCoinPosition =
            chainPositions[static_cast<size_t>(chainCount - 1)];
        if (targetEnemy != nullptr && !targetEnemy->IsDead()) {
            const float chainScale =
                1.0f + std::max(0.0f, tuningConfig_->GetValues()
                                           .coin.chainDamageScalePerCoin) *
                           static_cast<float>(chainCount - 1);
            float damage =
                std::max(0.0f, tuningConfig_->GetValues().coin.damage) *
                chainScale;
            if (isJust) {
                damage *= std::max(
                    0.0f, tuningConfig_->GetValues().coin.justDamageScale);
            }
            const float weakGain =
                (isJust ? GameParameters::kWeakGainPerJustCoin
                        : GameParameters::kWeakGainPerCoin) *
                chainScale;
            AddTracer(lastCoinPosition, targetPosition, chainColor,
                      chainTracerSeconds, chainWidth, chainTotalDelay);
            // ボスの攻撃準備中にジャストを叩き込むと大ダウンする。
            const bool isBossDownJust =
                targetEnemy->GetType() == EnemyType::Boss && isJust &&
                targetEnemy->IsAttacking();
            if (isBossDownJust) {
                targetEnemy->ApplyDown(4.0f);
                damage *= 1.5f;
                AddStylePoints(250.0f);
                // 攻撃を止めた瞬間を赤橙の大きな閃光と地面の二重リングで示す。
                // この後の命中演出（金色）と重なっても色で区別できる。
                const VECTOR bossChest = targetEnemy->GetChestPosition();
                SpawnHitFlash(bossChest, GetColor(255, 110, 64), 1.9f, 0.20f,
                              12);
                SpawnDirectedParticles(bossChest, GetColor(255, 140, 80), 30,
                                       8.0f, 0.060f, ParticleKind::Streak,
                                       VGet(0.0f, 1.0f, 0.0f), 1.0f);
                const VECTOR bossGround =
                    VGet(bossChest.x, 0.08f, bossChest.z);
                SpawnShockwave(bossGround, GetColor(255, 96, 58), 4.2f, 0.58f,
                               0.0f, 0.16f, false);
                SpawnShockwave(bossGround, GetColor(255, 246, 220), 2.9f,
                               0.50f, 0.09f, 0.09f, false);
                if (camera_ != nullptr) {
                    const float shakeScale = std::clamp(
                        tuningConfig_->GetValues().gameplay.shakeScale, 0.0f,
                        3.0f);
                    camera_->AddShake(0.22f * shakeScale * impactScale,
                                      0.34f);
                    camera_->AddFovPunch(0.050f * shakeScale *
                                         impactScale);
                }
            }
            ApplyShotHit(*targetEnemy, targetPosition, damage, weakGain, true,
                         isJust);
            if (chainCount > 1) {
                // 連鎖枚数が多いほどスタイルが伸びる。ジャスト連鎖は
                // さらに上乗せし、枚数を稼ぐ判断へ報酬を付ける。
                AddStylePoints(static_cast<float>(chainCount - 1) *
                               (isJust ? 70.0f : 40.0f));
            }
            if (isJust && chainCount > 1 && camera_ != nullptr) {
                // 連鎖ジャストは枚数に応じて少しだけ強くする。上限で暴れを防ぐ。
                const float shakeScale = std::clamp(
                    tuningConfig_->GetValues().gameplay.shakeScale, 0.0f, 3.0f);
                camera_->AddShake(
                    std::min(0.20f, 0.11f + 0.025f * chainCount) *
                        shakeScale * impactScale,
                    0.26f);
            }
        } else {
            // 反射先がいなければ、弾はカメラ前方へ抜けていく。
            const VECTOR missEnd =
                VAdd(lastCoinPosition, VScale(direction, 18.0f));
            AddTracer(lastCoinPosition, missEnd, GetColor(255, 130, 110),
                      0.12f, chainWidth, chainTotalDelay);
        }
        // 連鎖したコインの近くにある敵弾を相殺・反射する。反射した弾は
        // 連鎖の反射先（無ければ最も近い敵）へ向かい、敵へダメージを与える。
        for (const EnemyBulletSnapshot& bullet : enemyBulletSnapshot_) {
            float nearestCoinDistance = 4.0f;
            VECTOR nearestCoinPosition = lastCoinPosition;
            bool isNearChain = false;
            for (int i = 0; i < chainCount; ++i) {
                const VECTOR coinPosition =
                    chainPositions[static_cast<size_t>(i)];
                const float distance =
                    VSize(VSub(bullet.position, coinPosition));
                if (distance <= nearestCoinDistance) {
                    nearestCoinDistance = distance;
                    nearestCoinPosition = coinPosition;
                    isNearChain = true;
                }
            }
            if (!isNearChain) {
                continue;
            }
            Enemy* bulletTarget = targetEnemy;
            if (bulletTarget == nullptr || bulletTarget->IsDead()) {
                float bestDistance = 1.0e9f;
                for (const std::unique_ptr<Enemy>& enemy : enemies) {
                    if (!enemy || enemy->IsDead()) {
                        continue;
                    }
                    const float distance = VSize(
                        VSub(enemy->GetChestPosition(), bullet.position));
                    if (distance < bestDistance) {
                        bestDistance = distance;
                        bulletTarget = enemy.get();
                    }
                }
            }
            if (bulletTarget == nullptr) {
                continue;
            }
            const VECTOR bulletTargetPosition =
                bulletTarget->GetChestPosition();
            VECTOR bulletDirection =
                VSub(bulletTargetPosition, bullet.position);
            const float bulletLength = VSize(bulletDirection);
            if (bulletLength <= 0.001f) {
                continue;
            }
            bulletDirection = VScale(bulletDirection, 1.0f / bulletLength);
            ReflectedBullet reflected;
            reflected.sourceIndex = bullet.sourceIndex;
            reflected.position = bullet.position;
            reflected.velocity = VScale(bulletDirection, 24.0f);
            reflected.damage = std::max(bullet.damage * 2.0f, 30.0f);
            reflectedBullets_.push_back(reflected);
            AddTracer(nearestCoinPosition, bullet.position,
                      GetColor(140, 240, 255), 0.16f, chainWidth);
            AddTracer(bullet.position, bulletTargetPosition,
                      GetColor(140, 240, 255), 0.16f, chainWidth);
            SpawnHitFlash(bullet.position, GetColor(140, 240, 255), 0.70f,
                          0.12f, 8);
            SpawnDirectedParticles(bullet.position, GetColor(140, 240, 255),
                                   14, 6.0f, 0.050f, ParticleKind::Streak,
                                   bulletDirection, 0.9f);
            SpawnShockwave(bullet.position, GetColor(140, 240, 255), 1.0f,
                           0.28f, 0.0f, 0.07f, true);
            AddStylePoints(60.0f);
            if (audioManager_ != nullptr) {
                audioManager_->Play(SoundEffect::Reflect, 0.8f);
            }
        }
        if (magazineAmmo_ <= 0) {
            StartReload();
        }
        return;
    }

    if (hitEnemy != nullptr) {
        AddTracer(muzzle, enemyHitPosition, GetColor(255, 225, 130), 0.08f);
        if (hitEnemy->IsShieldBlocking(muzzle) &&
            !hitEnemy->IsWeakMarked()) {
            // 盾の正面への通常射撃は無効化され、自分へ跳ね返る。
            // 背後からの射撃、弱点マーク、コイン連鎖跳弾で崩せる。
            const VECTOR playerChest =
                VAdd(position_, VGet(0.0f, 1.2f, 0.0f));
            AddTracer(enemyHitPosition, playerChest, GetColor(255, 90, 70),
                      0.14f, 0.05f);
            SpawnHitFlash(enemyHitPosition, GetColor(190, 245, 255), 0.65f,
                          0.12f, 8);
            SpawnDirectedParticles(enemyHitPosition, GetColor(255, 220, 130),
                                   16, 6.5f, 0.050f, ParticleKind::Streak,
                                   VSub(playerChest, enemyHitPosition), 0.75f);
            SpawnShockwave(enemyHitPosition, GetColor(255, 210, 90), 0.95f,
                           0.26f, 0.0f, 0.08f, true);
            if (audioManager_ != nullptr) {
                // 金属へ弾かれる音と被弾音を重ね、自傷跳弾と分かるようにする。
                audioManager_->Play(SoundEffect::EnemyHit);
                {
                    const VECTOR forward = camera_ != nullptr
                                               ? camera_->GetForwardXZ()
                                               : VGet(0.0f, 0.0f, 1.0f);
                    const VECTOR enemyPosition = hitEnemy->GetPosition();
                    audioManager_->PlayVoiceAt(
                        VoiceLine::ShieldBlock, enemyPosition.x,
                        enemyPosition.z, position_.x, position_.z,
                        forward.x, forward.z);
                }
            }
            TakeDamage(gunTuning.damage * 0.5f);
            if (camera_ != nullptr) {
                camera_->AddShake(
                    0.12f * std::clamp(tuningConfig_->GetValues()
                                           .gameplay.shakeScale,
                                       0.0f, 3.0f),
                    0.22f);
            }
        } else {
            // 弱点マーク中の敵への銃撃はクリティカルになる。
            const bool isCritical = hitEnemy->IsWeakMarked();
            const float damage =
                gunTuning.damage *
                (isCritical
                     ? std::max(1.0f, tuningConfig_->GetValues()
                                          .coin.weakMarkCriticalScale)
                     : 1.0f);
            if (isCritical) {
                SpawnHitFlash(enemyHitPosition, GetColor(255, 220, 110),
                              0.80f, 0.13f, 9);
                AddStylePoints(20.0f);
            }
            ApplyShotHit(*hitEnemy, enemyHitPosition, damage,
                         GameParameters::kWeakGainPerShot, false, false,
                         false, isCritical);
        }
        if (magazineAmmo_ <= 0) {
            StartReload();
        }
        return;
    }

    const float missDistance = obstacleDistance >= 0.0f
                                   ? obstacleDistance
                                   : GameParameters::kShootRange;
    const VECTOR missEnd = VAdd(origin, VScale(direction, missDistance));
    AddTracer(muzzle, missEnd, GetColor(215, 205, 190), 0.06f);
    if (obstacleDistance >= 0.0f) {
        SpawnHitFlash(missEnd, GetColor(255, 205, 130), 0.38f, 0.09f, 6);
        SpawnDirectedParticles(missEnd, GetColor(255, 190, 110), 10, 4.5f,
                               0.045f, ParticleKind::Streak,
                               VScale(direction, -1.0f), 0.9f);
        SpawnVfxParticles(missEnd, GetColor(110, 104, 100), 3, 0.8f, 0.14f,
                          ParticleKind::Smoke);
    }
    if (camera_ != nullptr) {
        camera_->AddShake(0.035f * std::clamp(tuningConfig_->GetValues()
                                                  .gameplay.shakeScale,
                                              0.0f, 3.0f));
    }
    if (magazineAmmo_ <= 0) {
        StartReload();
    }
}

void Player::UpdateCombat(float rawDeltaTime,
                          const InputState& input,
                          const std::vector<std::unique_ptr<Enemy>>& enemies,
                          Enemy* preferredTarget)
{
    shootCooldownTimer_ = std::max(0.0f, shootCooldownTimer_ - rawDeltaTime);
    shootBufferTimer_ = std::max(0.0f, shootBufferTimer_ - rawDeltaTime);
    coinThrowCooldownTimer_ =
        std::max(0.0f, coinThrowCooldownTimer_ - rawDeltaTime);
    muzzleFlashTimer_ = std::max(0.0f, muzzleFlashTimer_ - rawDeltaTime);
    // ヒットストップ中は演出もほぼ止め、閃光と火花を一瞬焼き付ける。
    // 解除後に一気に散ることで、止めた分だけ気持ちよさが増す。
    // スローモーション中も演出を落とし、コインの軌跡を読みやすくする。
    const float vfxTimeScale = hitStopTimer_ > 0.0f
                                   ? 0.16f
                                   : (IsCoinSlowMotionActive() ? 0.55f : 1.0f);
    const float vfxDeltaTime = rawDeltaTime * vfxTimeScale;
    hitStopTimer_ = std::max(0.0f, hitStopTimer_ - rawDeltaTime);
    justFeedbackTimer_ = std::max(0.0f, justFeedbackTimer_ - rawDeltaTime);
    shootActionTimer_ = std::max(0.0f, shootActionTimer_ - rawDeltaTime);
    coinThrowActionTimer_ =
        std::max(0.0f, coinThrowActionTimer_ - rawDeltaTime);
    magazineAmmo_ = std::clamp(magazineAmmo_, 0, GetMagazineCapacity());
    if (reloadTimer_ > 0.0f) {
        reloadTimer_ -= rawDeltaTime;
        if (reloadTimer_ <= 0.0f) {
            reloadTimer_ = 0.0f;
            magazineAmmo_ = GetMagazineCapacity();
            if (audioManager_ != nullptr) {
                audioManager_->Play(SoundEffect::ReloadComplete);
            }
        }
    }
    {
        // 構えると収束し、移動と腰撃ちでは開く。静止時は速く収束する。
        const GunTuning& gunTuning = tuningConfig_->GetValues().gun;
        const float speed = VSize(horizontalVelocity_);
        const float speedRate = std::clamp(
            speed / std::max(0.1f, tuningConfig_->GetValues().player.moveSpeed),
            0.0f, 1.5f);
        const float baseSpread =
            gunTuning.hipSpreadDegrees +
            (gunTuning.aimMinimumSpreadDegrees -
             gunTuning.hipSpreadDegrees) *
                aimBlend_;
        const float targetSpread =
            baseSpread + speedRate * gunTuning.moveSpreadDegrees *
                             (1.0f - 0.55f * aimBlend_) +
            (isOnGround_ ? 0.0f : 0.8f);
        const float convergence =
            std::max(0.0f, gunTuning.spreadConvergencePerSecond) *
            (speed < 0.5f ? 1.6f : 0.65f);
        const float rate = 1.0f - std::exp(-convergence * rawDeltaTime);
        reticleSpreadDegrees_ +=
            (targetSpread - reticleSpreadDegrees_) * rate;
        reticleSpreadDegrees_ =
            std::clamp(reticleSpreadDegrees_, 0.0f, 12.0f);
    }
    if (comboTimer_ > 0.0f) {
        comboTimer_ -= rawDeltaTime;
        if (comboTimer_ <= 0.0f) {
            comboCount_ = 0;
        }
    }
    if (killChainTimer_ > 0.0f) {
        killChainTimer_ -= rawDeltaTime;
        if (killChainTimer_ <= 0.0f) {
            killChainCount_ = 0;
        }
    }
    coinKillFeedbackTimer_ =
        std::max(0.0f, coinKillFeedbackTimer_ - rawDeltaTime);
    if (styleDecayTimer_ > 0.0f) {
        styleDecayTimer_ -= rawDeltaTime;
    } else if (stylePoints_ > 0.0f) {
        stylePoints_ = std::max(0.0f, stylePoints_ -
                                          kStyleDecayPerSecond * rawDeltaTime);
    }

    // コインストックは1枚ずつ自動回復する。アクティブリロード成功の
    // 全回復はそのまま残し、自動回復は投げ切ったときの保険にする。
    {
        const float interval =
            tuningConfig_->GetValues().coin.autoRecoverySeconds;
        if (availableCoinCount_ >= GetMaxCoinCount() ||
            interval <= 0.0f) {
            coinAutoRecoveryTimer_ = std::max(0.0f, interval);
        } else {
            if (coinAutoRecoveryTimer_ <= 0.0f ||
                coinAutoRecoveryTimer_ > interval) {
                coinAutoRecoveryTimer_ = interval;
            }
            coinAutoRecoveryTimer_ -= rawDeltaTime;
            if (coinAutoRecoveryTimer_ <= 0.0f) {
                ++availableCoinCount_;
                coinAutoRecoveryTimer_ = interval;
            }
        }
    }
    coinReloadResultTimer_ =
        std::max(0.0f, coinReloadResultTimer_ - rawDeltaTime);
    if (isCoinReloadActive_) {
        const float tripSeconds = std::max(
            0.05f, tuningConfig_->GetValues().coin.activeReloadSeconds);
        coinReloadBarPosition_ +=
            coinReloadBarDirection_ * rawDeltaTime / tripSeconds;
        if (coinReloadBarPosition_ >= 1.0f ||
            coinReloadBarPosition_ <= 0.0f) {
            coinReloadBarPosition_ =
                std::clamp(coinReloadBarPosition_, 0.0f, 1.0f);
            coinReloadBarDirection_ = -coinReloadBarDirection_;
            ++coinReloadTripCount_;
            // 往復し切ったら自動で失敗扱いにする。
            if (coinReloadTripCount_ >= 2) {
                FinishCoinReload(false);
            }
        }
    }
    // 予兆音を頂点へ向けて順に鳴らす。
    if (omenSoundPlayedCount_ < omenSoundCount_) {
        omenSoundTimer_ -= rawDeltaTime;
        if (omenSoundTimer_ <= 0.0f) {
            if (audioManager_ != nullptr && HasCoinInAir()) {
                const SoundEffect omen = static_cast<SoundEffect>(
                    static_cast<int>(SoundEffect::CoinOmen1) +
                    std::min(omenSoundPlayedCount_, 4));
                audioManager_->Play(omen);
            }
            ++omenSoundPlayedCount_;
            omenSoundTimer_ += omenSoundInterval_;
        }
    }

    for (Tracer& tracer : tracers_) {
        if (tracer.delaySeconds > 0.0f) {
            tracer.delaySeconds =
                std::max(0.0f, tracer.delaySeconds - vfxDeltaTime);
            continue;
        }
        tracer.timer = std::max(0.0f, tracer.timer - vfxDeltaTime);
    }
    for (HitFlash& flash : hitFlashes_) {
        if (flash.delaySeconds > 0.0f) {
            flash.delaySeconds =
                std::max(0.0f, flash.delaySeconds - vfxDeltaTime);
            continue;
        }
        flash.timer = std::max(0.0f, flash.timer - vfxDeltaTime);
    }
    for (Particle& particle : particles_) {
        if (particle.timer <= 0.0f) {
            continue;
        }
        particle.timer -= vfxDeltaTime;
        // 煙は浮き、塵はほぼ漂い、火花と破片は落ちる。
        // 伸びる火花は重力を弱くし、直線の勢いを保つ。
        const float gravity =
            particle.kind == ParticleKind::Smoke ? -0.7f
            : particle.kind == ParticleKind::Dust ? 0.05f
            : particle.kind == ParticleKind::Streak ? 3.5f
            : particle.kind == ParticleKind::Debris ||
                      particle.kind == ParticleKind::Shard
                ? 11.0f
                : 9.0f;
        particle.velocity.y -= gravity * vfxDeltaTime;
        const float drag = particle.kind == ParticleKind::Spark ||
                                   particle.kind == ParticleKind::Streak
                               ? 1.6f
                               : 0.7f;
        particle.velocity =
            VScale(particle.velocity, std::exp(-drag * vfxDeltaTime));
        particle.position =
            VAdd(particle.position, VScale(particle.velocity, vfxDeltaTime));
        if (particle.position.y < 0.03f &&
            particle.kind != ParticleKind::Dust) {
            particle.position.y = 0.03f;
            particle.velocity.y = std::abs(particle.velocity.y) * 0.35f;
        }
    }
    for (ShockwaveRing& ring : shockwaves_) {
        if (ring.delaySeconds > 0.0f) {
            ring.delaySeconds =
                std::max(0.0f, ring.delaySeconds - vfxDeltaTime);
            continue;
        }
        ring.timer = std::max(0.0f, ring.timer - vfxDeltaTime);
    }
    // 環境の塵。プレイヤー周囲だけに少量出し、空気感を作る。
    ambientDustTimer_ -= rawDeltaTime;
    if (ambientDustTimer_ <= 0.0f) {
        ambientDustTimer_ = 0.22f;
        static unsigned int dustSeed = 987654321u;
        const VECTOR dustPosition = VAdd(
            position_,
            VGet((RandomUnit(dustSeed) - 0.5f) * 22.0f,
                 0.4f + RandomUnit(dustSeed) * 3.2f,
                 (RandomUnit(dustSeed) - 0.5f) * 22.0f));
        SpawnVfxParticles(dustPosition, GetColor(200, 180, 160), 2, 0.18f,
                          0.035f, ParticleKind::Dust);
    }
    for (DamageNumber& number : damageNumbers_) {
        if (number.timer > 0.0f) {
            number.timer -= rawDeltaTime;
            number.position.y += 1.1f * rawDeltaTime;
        }
    }

    if (IsDead()) {
        ClearCoins();
        return;
    }

    // 連鎖後に予約された破片を、連鎖の順に時間差で降らせる。
    for (CoinShatter& shatter : coinShatters_) {
        if (!shatter.isPending) {
            continue;
        }
        shatter.delaySeconds -= rawDeltaTime;
        if (shatter.delaySeconds <= 0.0f) {
            shatter.isPending = false;
            ReleaseCoinShards(shatter.position, shatter.isJust, enemies);
        }
    }

    if (input.isReloadPressed) {
        StartReload();
    }
    if (input.isCoinReloadPressed) {
        ToggleCoinReload();
    }
    // コインの使い分けは操作で決める。
    // 連打: 空中コイン（跳弾用）。長押し: 置きコイン。
    // 構えながら押す: 照準方向への弱点狙い投げ。
    if (input.isCoinThrowPressed &&
        coinThrowCooldownTimer_ <= 0.0f) {
        coinThrowHoldSeconds_ = 0.0f;
        if (input.isAimHeld) {
            // 構え中は連打受付へ入れず、その場で1枚だけ真っ直ぐ投げる。
            pendingCoinThrowCount_ = 0;
            pendingCoinThrowTimer_ = 0.0f;
            CancelReload();
            ThrowWeakMarkCoin(enemies);
        } else {
            // 連打した枚数を数え、受付が終わったらまとめて投げる。
            // 受付は押すたびに延び、ストック上限で頭打ちになる。
            const int maxPending =
                std::min(availableCoinCount_, GetMaxCoinCount());
            if (pendingCoinThrowCount_ < maxPending) {
                ++pendingCoinThrowCount_;
                pendingCoinThrowTimer_ = std::max(
                    0.05f,
                    tuningConfig_->GetValues().coin.throwInputWindowSeconds);
                // コイン投げで銃のリロードをキャンセルできる。
                CancelReload();
            }
        }
    }
    if (input.isCoinThrowHeld && !input.isAimHeld &&
        pendingCoinThrowCount_ == 1) {
        // 1枚目を押し続けたら、空中へ投げずに置きコインにする。
        coinThrowHoldSeconds_ += rawDeltaTime;
        if (coinThrowHoldSeconds_ >=
            std::clamp(
                tuningConfig_->GetValues().coin.placedHoldSeconds, 0.1f,
                2.0f)) {
            pendingCoinThrowCount_ = 0;
            pendingCoinThrowTimer_ = 0.0f;
            coinThrowHoldSeconds_ = 0.0f;
            PlaceCoin();
        }
    } else if (!input.isCoinThrowHeld) {
        coinThrowHoldSeconds_ = 0.0f;
    }
    if (pendingCoinThrowCount_ > 0 && !input.isCoinThrowHeld) {
        // 押している間は受付を止め、長押し判定と競合させない。
        pendingCoinThrowTimer_ -= rawDeltaTime;
        if (pendingCoinThrowTimer_ <= 0.0f) {
            const int throwCount = pendingCoinThrowCount_;
            pendingCoinThrowCount_ = 0;
            pendingCoinThrowTimer_ = 0.0f;
            ThrowCoins(throwCount);
        }
    }

    // コインだけは専用倍率で進める。世界側の倍率と二重に掛けない。
    // 構えスロー中はさらに落下を遅くし、狙う余裕を作る。
    const CoinTuning& coinPhysics = tuningConfig_->GetValues().coin;
    float coinTimescale = std::max(0.05f, coinPhysics.timescale);
    if (IsCoinSlowMotionActive()) {
        coinTimescale *=
            std::clamp(coinPhysics.aimSlowTimescaleScale, 0.05f, 1.0f);
    }
    const float coinDeltaTime = rawDeltaTime * coinTimescale;
    for (Coin& coin : coins_) {
        if (!coin.isAlive) {
            continue;
        }
        if (coin.isPlaced) {
            // 置きコインはその場で光り続け、時間切れで消える。
            coin.ageSeconds += rawDeltaTime;
            if (coin.isDetonationPending) {
                // 誘爆の予約が来たら、その場で起爆する。時間切れより優先。
                coin.detonationDelaySeconds -= rawDeltaTime;
                if (coin.detonationDelaySeconds <= 0.0f) {
                    const VECTOR detonationPosition = coin.position;
                    const DetonationSource source =
                        static_cast<DetonationSource>(coin.detonationSource);
                    const int chainDepth = coin.detonationChainDepth;
                    coin.isAlive = false;
                    coin.isPlaced = false;
                    coin.isDetonationPending = false;
                    coin.placedTimer = 0.0f;
                    DetonatePlacedCoin(detonationPosition, enemies, source,
                                       chainDepth);
                }
                continue;
            }
            coin.placedTimer -= rawDeltaTime;
            if (coin.placedTimer <= 0.0f) {
                coin.isAlive = false;
                coin.isPlaced = false;
                SpawnHitFlash(coin.position, GetColor(255, 220, 130),
                              0.40f, 0.10f, 6);
            }
            continue;
        }
        if (!coin.isWeakMarkThrow) {
            coin.velocity.y -=
                std::max(0.5f, coinPhysics.gravity) * coinDeltaTime;
        }
        const VECTOR previousCoinPosition = coin.position;
        coin.position = VAdd(coin.position, VScale(coin.velocity, coinDeltaTime));
        // 回転と年齢はコインの時間倍率に合わせ、軌道と見た目をずらさない。
        coin.ageSeconds += coinDeltaTime;
        coin.flipAngle += kCoinFlipSpeed * coinDeltaTime;
        coin.spinAngle += kCoinSpinSpeed * coinDeltaTime;

        // 残像用に短い間隔で位置と回転を残す。固定長なので確保は増えない。
        coin.trailSampleTimer -= rawDeltaTime;
        if (coin.trailSampleTimer <= 0.0f) {
            coin.trailSampleTimer = kCoinTrailSampleSeconds;
            Coin::TrailPoint& trailPoint =
                coin.trailPoints[static_cast<size_t>(coin.nextTrailPointIndex)];
            trailPoint.position = coin.position;
            trailPoint.flipAngle = coin.flipAngle;
            trailPoint.spinAngle = coin.spinAngle;
            coin.nextTrailPointIndex =
                (coin.nextTrailPointIndex + 1) %
                static_cast<int>(coin.trailPoints.size());
            coin.trailPointCount = std::min(
                coin.trailPointCount + 1,
                static_cast<int>(coin.trailPoints.size()));
        }

        // 縁から小さな火花を散らし、金属のきらめきを出す。
        coin.sparkTimer -= rawDeltaTime;
        if (coin.sparkTimer <= 0.0f && coin.position.y > 0.0f) {
            coin.sparkTimer = kCoinSparkIntervalSeconds;
            const bool isJustCoin =
                std::abs(coin.velocity.y) <=
                std::max(0.05f, coinPhysics.justVerticalSpeedThreshold);
            // VFX量と品質で間引く。ジャスト中は白熱した粒を少し増やす。
            SpawnVfxParticles(coin.position,
                              isJustCoin ? GetColor(255, 250, 215)
                                         : GetColor(255, 205, 95),
                              isJustCoin ? 3 : 1, isJustCoin ? 1.3f : 0.8f,
                              0.035f, ParticleKind::Spark);
        }
        const float groundHeight =
            Arena::GroundHeight(coin.position.x, coin.position.z);
        if (coin.isWeakMarkThrow &&
            (coin.ageSeconds > 1.5f ||
             coin.position.y <= groundHeight + 0.05f)) {
            // 弱点狙いは外れたらその場で消える。置きコインにはならない。
            coin.isAlive = false;
            coin.isWeakMarkThrow = false;
            coin.reflectCandidate = nullptr;
            SpawnHitFlash(coin.position, GetColor(255, 220, 130), 0.35f,
                          0.08f, 5);
            continue;
        }
        if (coin.position.y <= groundHeight + 0.05f &&
            coin.velocity.y <= 0.0f) {
            // 地面に落ちたコインは置きコインになり、撃つと起爆する。
            coin.position.y = groundHeight + 0.06f;
            coin.velocity = VGet(0.0f, 0.0f, 0.0f);
            coin.reflectCandidate = nullptr;
            coin.trailPointCount = 0;
            coin.nextTrailPointIndex = 0;
            if (coinPhysics.placedLifetimeSeconds > 0.0f) {
                coin.isPlaced = true;
                coin.isDetonationPending = false;
                coin.placedTimer = coinPhysics.placedLifetimeSeconds;
                if (audioManager_ != nullptr) {
                    audioManager_->Play(SoundEffect::CoinPlace, 0.8f, 0.95f);
                }
            } else {
                coin.isAlive = false;
            }
            SpawnHitFlash(coin.position, GetColor(255, 220, 130), 0.45f,
                          0.10f, 6);
            SpawnVfxParticles(coin.position, GetColor(255, 210, 90), 8, 2.4f,
                              0.05f, ParticleKind::Spark);
            SpawnShockwave(VGet(coin.position.x, groundHeight + 0.06f,
                                coin.position.z),
                           GetColor(255, 205, 95), 0.85f, 0.28f, 0.0f, 0.06f,
                           false);
            continue;
        }
        // 飛行中コインが敵弾に当たると、その弾を跳ね返して反撃する。
        bool isCoinConsumed = false;
        for (const EnemyBulletSnapshot& bullet : enemyBulletSnapshot_) {
            if (VSize(VSub(bullet.position, coin.position)) >
                std::max(0.0f, coinPhysics.bulletReflectRadius)) {
                continue;
            }
            bool isAlreadyReflected = false;
            for (const ReflectedBullet& reflected : reflectedBullets_) {
                if (reflected.sourceIndex == bullet.sourceIndex) {
                    isAlreadyReflected = true;
                    break;
                }
            }
            if (isAlreadyReflected) {
                continue;
            }
            Enemy* bulletTarget = nullptr;
            float bestDistance = 1.0e9f;
            for (const std::unique_ptr<Enemy>& enemy : enemies) {
                if (!enemy || enemy->IsDead()) {
                    continue;
                }
                const float distance = VSize(
                    VSub(enemy->GetChestPosition(), bullet.position));
                if (distance < bestDistance) {
                    bestDistance = distance;
                    bulletTarget = enemy.get();
                }
            }
            if (bulletTarget == nullptr) {
                continue;
            }
            const VECTOR bulletTargetPosition =
                bulletTarget->GetChestPosition();
            VECTOR bulletDirection =
                VSub(bulletTargetPosition, bullet.position);
            const float bulletLength = VSize(bulletDirection);
            if (bulletLength <= 0.001f) {
                continue;
            }
            bulletDirection = VScale(bulletDirection, 1.0f / bulletLength);
            ReflectedBullet reflected;
            reflected.sourceIndex = bullet.sourceIndex;
            reflected.position = bullet.position;
            reflected.velocity = VScale(bulletDirection, 24.0f);
            reflected.damage = std::max(bullet.damage * 2.0f, 30.0f);
            reflectedBullets_.push_back(reflected);
            AddTracer(coin.position, bullet.position,
                      GetColor(140, 240, 255), 0.16f, 0.05f);
            AddTracer(bullet.position, bulletTargetPosition,
                      GetColor(140, 240, 255), 0.16f, 0.05f);
            SpawnHitFlash(bullet.position, GetColor(140, 240, 255), 0.70f,
                          0.12f, 8);
            AddStylePoints(60.0f);
            ++bulletReflectCount_;
            if (audioManager_ != nullptr) {
                audioManager_->Play(SoundEffect::BulletReflect, 0.95f);
                audioManager_->PlayVoice(VoiceLine::BulletReflect);
            }
            coin.isAlive = false;
            coin.reflectCandidate = nullptr;
            isCoinConsumed = true;
            break;
        }
        if (isCoinConsumed) {
            continue;
        }
        // 飛行中コインが敵に直接当たると弱点マークが付く。
        // 空中コインは投げた直後の手元判定を避けるため少し経ってから
        // 見る。弱点狙いはレティクル方向へ真っ直ぐ飛ぶため、近距離の
        // 敵にも当たるよう最初から移動区間で判定する。
        if (coin.isWeakMarkThrow || coin.ageSeconds > 0.08f) {
            for (const std::unique_ptr<Enemy>& enemy : enemies) {
                if (!enemy || enemy->IsDead()) {
                    continue;
                }
                const VECTOR capsuleBottom = enemy->GetCapsuleBottom();
                const VECTOR capsuleAxis =
                    VSub(enemy->GetCapsuleTop(), capsuleBottom);
                const float axisLengthSquared = VDot(capsuleAxis, capsuleAxis);
                const float axisRate =
                    axisLengthSquared > 0.0f
                        ? std::clamp(
                              VDot(VSub(coin.position, capsuleBottom),
                                   capsuleAxis) /
                                  axisLengthSquared,
                              0.0f, 1.0f)
                        : 0.0f;
                const VECTOR closestPoint =
                    VAdd(capsuleBottom, VScale(capsuleAxis, axisRate));
                const float hitDistance =
                    coin.isWeakMarkThrow
                        ? SegmentSegmentDistance(previousCoinPosition,
                                                 coin.position, capsuleBottom,
                                                 enemy->GetCapsuleTop())
                        : VSize(VSub(coin.position, closestPoint));
                if (hitDistance >
                    enemy->GetCapsuleRadius() +
                        std::max(0.05f, coinPhysics.radius)) {
                    continue;
                }
                enemy->ApplyWeakMark(
                    std::max(0.0f, coinPhysics.weakMarkDurationSeconds));
                if (coin.isWeakMarkThrow) {
                    // 弱点狙いで付けた瞬間に数える（チュートリアル判定用）。
                    ++weakMarkCount_;
                }
                SpawnHitFlash(coin.position, GetColor(255, 220, 110), 0.85f,
                              0.14f, 9);
                SpawnDirectedParticles(coin.position,
                                       GetColor(255, 226, 140), 16, 6.0f,
                                       0.055f, ParticleKind::Streak,
                                       VGet(0.0f, 1.0f, 0.0f), 1.0f);
                SpawnShockwave(coin.position, GetColor(255, 205, 95), 1.1f,
                               0.30f, 0.0f, 0.08f, true);
                AddStylePoints(40.0f);
                if (audioManager_ != nullptr) {
                    audioManager_->Play(SoundEffect::WeakMark, 0.95f, 1.05f);
                    audioManager_->PlayVoice(VoiceLine::WeakMark);
                }
                coin.isAlive = false;
                coin.isWeakMarkThrow = false;
                coin.reflectCandidate = nullptr;
                isCoinConsumed = true;
                break;
            }
            if (isCoinConsumed) {
                continue;
            }
        }
        coin.reflectCandidate =
            coin.isWeakMarkThrow
                ? nullptr
                : SelectReflectCandidate(coin.position,
                                         GetCameraForwardXZ(), enemies,
                                         preferredTarget,
                                         coin.reflectCandidatePosition);
    }

    // スローモーションは「空中コイン＋構え」で判定するため、
    // ここでタイマーは進めない（IsCoinSlowMotionActive参照）。

    UpdateReticleTarget(enemies);
    // 1回のクリックで1回だけ撃つ。長押しでは連射せず、押し直しが要る。
    // 射撃間隔中に押した分は短時間だけ先行入力として保持し、
    // 最速の連打でも間隔を守って次の1発へつなげる。
    if (input.isShootPressed) {
        shootBufferTimer_ = 0.15f;
    }
    if (shootBufferTimer_ > 0.0f &&
        shootCooldownTimer_ <= 0.0f) {
        shootBufferTimer_ = 0.0f;
        if (IsReloading()) {
            if (audioManager_ != nullptr) {
                audioManager_->Play(SoundEffect::DryFire);
            }
        } else if (magazineAmmo_ <= 0) {
            if (audioManager_ != nullptr) {
                audioManager_->Play(SoundEffect::DryFire);
            }
            shootCooldownTimer_ = 0.22f;
            StartReload();
        } else {
            Shoot(enemies, preferredTarget);
        }
    }
}
