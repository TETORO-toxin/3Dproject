/// @file TimescaleManager.cpp
/// @brief 時間倍率の遷移処理。

#include "TimescaleManager.h"

#include <algorithm>

#include "GameParameters.h"

namespace {

/// @brief 倍率が極端な値にならないよう安全な範囲へ収める。
float ClampTimescale(float timescale)
{
    return std::clamp(timescale, 0.05f, 2.0f);
}

} // namespace

void TimescaleManager::SetTargetTimescale(float targetTimescale)
{
    targetTimescale_ = ClampTimescale(targetTimescale);
}

void TimescaleManager::SetTimescaleImmediately(float timescale)
{
    targetTimescale_ = ClampTimescale(timescale);
    currentTimescale_ = targetTimescale_;
}

void TimescaleManager::Update(float deltaTime)
{
    const float maxStep = GameParameters::kSlowMotionTransitionSpeed * deltaTime;
    if (currentTimescale_ < targetTimescale_) {
        currentTimescale_ = std::min(currentTimescale_ + maxStep, targetTimescale_);
    } else if (currentTimescale_ > targetTimescale_) {
        currentTimescale_ = std::max(currentTimescale_ - maxStep, targetTimescale_);
    }
}
