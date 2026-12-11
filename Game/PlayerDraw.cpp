/// @file PlayerDraw.cpp
/// @brief プレイヤーモデル、銃、コイン、弾道と命中演出の描画。

#include "Player.h"

#include <algorithm>
#include <cmath>

#include "CameraRig.h"
#include "GameParameters.h"

namespace {

constexpr float kModelScale = 0.04f;

/// @brief カメラとの距離からモデルの不透明度を求める。
/// @details カメラがモデル内部へ入り込むと画面が塞がるため、
///          近距離ではフェードして視界を確保する。
int CalculateDrawAlpha(const VECTOR& playerPosition, const CameraRig* camera)
{
    if (camera == nullptr) {
        return 255;
    }
    const VECTOR cameraPosition = camera->GetPosition();
    const float offsetX = cameraPosition.x - playerPosition.x;
    const float offsetY = cameraPosition.y - playerPosition.y;
    const float offsetZ = cameraPosition.z - playerPosition.z;

    constexpr float kHalfWidth = 0.6f * kModelScale;
    constexpr float kHeight = 1.6f * kModelScale;
    const bool isInsideModel = std::abs(offsetX) <= kHalfWidth * 0.9f &&
                               std::abs(offsetZ) <= kHalfWidth * 0.9f &&
                               offsetY >= 0.0f && offsetY <= kHeight * 1.05f;
    if (isInsideModel) {
        return 0;
    }

    const float distance = VSize(VSub(cameraPosition, playerPosition));
    constexpr float kFadeStartDistance = 2.0f;
    constexpr float kFadeEndDistance = 0.6f;
    if (distance >= kFadeStartDistance) {
        return 255;
    }
    const float ratio = std::clamp(
        (distance - kFadeEndDistance) / (kFadeStartDistance - kFadeEndDistance),
        0.0f, 1.0f);
    return static_cast<int>(255.0f * ratio + 0.5f);
}

/// @brief モデルが無い場合の代替表示として箱を描く。
void DrawPlaceholder(const VECTOR& position)
{
    constexpr float kHalfWidth = 0.6f * kModelScale;
    constexpr float kHeight = 1.6f * kModelScale;
    VECTOR corners[8];
    corners[0] = VAdd(position, VGet(-kHalfWidth, 0.0f, -kHalfWidth));
    corners[1] = VAdd(position, VGet(kHalfWidth, 0.0f, -kHalfWidth));
    corners[2] = VAdd(position, VGet(kHalfWidth, 0.0f, kHalfWidth));
    corners[3] = VAdd(position, VGet(-kHalfWidth, 0.0f, kHalfWidth));
    corners[4] = VAdd(position, VGet(-kHalfWidth, kHeight, -kHalfWidth));
    corners[5] = VAdd(position, VGet(kHalfWidth, kHeight, -kHalfWidth));
    corners[6] = VAdd(position, VGet(kHalfWidth, kHeight, kHalfWidth));
    corners[7] = VAdd(position, VGet(-kHalfWidth, kHeight, kHalfWidth));

    VECTOR screenCorners[8];
    for (int i = 0; i < 8; ++i) {
        screenCorners[i] = ConvWorldPosToScreenPos(corners[i]);
    }
    constexpr int kEdges[12][2] = {{0, 1}, {1, 2}, {2, 3}, {3, 0},
                                   {4, 5}, {5, 6}, {6, 7}, {7, 4},
                                   {0, 4}, {1, 5}, {2, 6}, {3, 7}};
    const unsigned int color = GetColor(255, 255, 255);
    for (const auto& edge : kEdges) {
        const VECTOR& from = screenCorners[edge[0]];
        const VECTOR& to = screenCorners[edge[1]];
        if (from.z > 0.0f && to.z > 0.0f) {
            DrawLine(static_cast<int>(from.x), static_cast<int>(from.y),
                     static_cast<int>(to.x), static_cast<int>(to.y), color);
        }
    }
}

} // namespace

void Player::Draw() const
{
    SetDrawBlendMode(DX_BLENDMODE_ALPHA, CalculateDrawAlpha(position_, camera_));
    if (baseModelHandle_ != -1) {
        MV1SetPosition(baseModelHandle_, position_);
        MV1SetScale(baseModelHandle_, VGet(kModelScale, kModelScale, kModelScale));
        // モデルの正面がヨー角と180度ずれているためπを足す。
        MV1SetRotationXYZ(baseModelHandle_, VGet(0.0f, currentYaw_ + DX_PI_F, 0.0f));
        MV1DrawModel(baseModelHandle_);
    } else {
        DrawPlaceholder(position_);
    }
    SetDrawBlendMode(DX_BLENDMODE_NOBLEND, 0);
}

void Player::DrawCoins() const
{
    for (const Coin& coin : coins_) {
        if (!coin.isAlive) {
            continue;
        }
        const bool isJust =
            std::abs(coin.velocity.y) <=
                GameParameters::kJustCoinVerticalSpeedThreshold;
        if (coin.reflectCandidate != nullptr) {
            // 撃つと反射する相手を線で示す。ジャスト中は色で知らせる。
            const unsigned int guideColor =
                isJust ? GetColor(0, 255, 255) : GetColor(255, 220, 90);
            DrawLine3D(coin.position, coin.reflectCandidatePosition, guideColor);
            DrawSphere3D(coin.reflectCandidatePosition, 0.32f, 12, guideColor,
                         guideColor, FALSE);
        }
        if (isJust) {
            DrawSphere3D(coin.position, 0.38f, 16, GetColor(180, 255, 255),
                         GetColor(0, 220, 255), TRUE);
            DrawSphere3D(coin.position, 0.55f, 16, GetColor(0, 255, 255),
                         GetColor(0, 180, 255), FALSE);
        } else {
            DrawSphere3D(coin.position, 0.25f, 16, GetColor(255, 210, 80),
                         GetColor(255, 180, 20), TRUE);
            DrawSphere3D(coin.position, 0.34f, 16, GetColor(255, 230, 140),
                         GetColor(255, 200, 60), FALSE);
        }
    }
}

void Player::DrawCombatEffects() const
{
    // 銃はモデルが無いため、肩から前方へ伸びる簡易形状で表す。
    const VECTOR forward = VGet(std::sin(currentYaw_), 0.0f, std::cos(currentYaw_));
    const VECTOR right = VGet(forward.z, 0.0f, -forward.x);
    VECTOR grip = VAdd(position_, VGet(0.0f, 1.38f, 0.0f));
    grip = VAdd(grip, VScale(forward, 0.35f));
    grip = VAdd(grip, VScale(right, 0.38f));
    const VECTOR muzzle = GetMuzzlePosition();
    const unsigned int gunColor = GetColor(45, 50, 62);
    const unsigned int gunAccent = GetColor(255, 190, 70);
    DrawLine3D(grip, muzzle, gunColor);
    DrawLine3D(VAdd(grip, VGet(0.0f, 0.07f, 0.0f)),
               VAdd(muzzle, VGet(0.0f, 0.07f, 0.0f)), gunColor);
    DrawLine3D(grip, VAdd(grip, VGet(0.0f, -0.22f, 0.0f)), gunColor);
    DrawSphere3D(muzzle, 0.055f, 8, gunAccent, gunAccent, TRUE);

    if (muzzleFlashTimer_ > 0.0f) {
        // 発射直後だけ星形に光らせ、連射のリズムを見せる。
        SetDrawBlendMode(DX_BLENDMODE_ADD, 220);
        DrawSphere3D(muzzle, 0.20f, 10, GetColor(255, 240, 180),
                     GetColor(255, 180, 60), TRUE);
        const VECTOR flashTip = VAdd(muzzle, VScale(forward, 0.45f));
        DrawLine3D(muzzle, flashTip, GetColor(255, 230, 150));
        DrawLine3D(VAdd(muzzle, VScale(right, -0.22f)),
                   VAdd(muzzle, VScale(right, 0.22f)), GetColor(255, 210, 110));
        DrawLine3D(VAdd(muzzle, VGet(0.0f, -0.22f, 0.0f)),
                   VAdd(muzzle, VGet(0.0f, 0.22f, 0.0f)), GetColor(255, 210, 110));
        SetDrawBlendMode(DX_BLENDMODE_NOBLEND, 0);
    }

    for (const Tracer& tracer : tracers_) {
        if (tracer.timer <= 0.0f) {
            continue;
        }
        const float rate = tracer.duration > 0.0f
                               ? tracer.timer / tracer.duration
                               : 0.0f;
        SetDrawBlendMode(DX_BLENDMODE_ADD,
                         static_cast<int>(230.0f * rate));
        DrawLine3D(tracer.from, tracer.to, tracer.color);
        DrawSphere3D(tracer.to, 0.10f, 8, tracer.color, tracer.color, TRUE);
        SetDrawBlendMode(DX_BLENDMODE_NOBLEND, 0);
    }

    for (const Particle& particle : particles_) {
        if (particle.timer <= 0.0f) {
            continue;
        }
        const float rate = particle.duration > 0.0f
                               ? particle.timer / particle.duration
                               : 0.0f;
        SetDrawBlendMode(DX_BLENDMODE_ADD, static_cast<int>(220.0f * rate));
        DrawSphere3D(particle.position, particle.size, 6, particle.color,
                     particle.color, TRUE);
        SetDrawBlendMode(DX_BLENDMODE_NOBLEND, 0);
    }

    for (const DamageNumber& number : damageNumbers_) {
        if (number.timer <= 0.0f) {
            continue;
        }
        const VECTOR screen = ConvWorldPosToScreenPos(number.position);
        if (screen.z <= 0.01f || std::abs(screen.x) > 10000.0f ||
            std::abs(screen.y) > 10000.0f) {
            continue;
        }
        const unsigned int color = number.isKill ? GetColor(255, 120, 90)
                                   : number.isJust ? GetColor(120, 255, 255)
                                                   : GetColor(255, 235, 170);
        DrawFormatString(static_cast<int>(screen.x) - 12,
                         static_cast<int>(screen.y) - 10, color, "%d",
                         number.value);
    }
}
