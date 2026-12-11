/// @file Player.h
/// @brief プレイヤーの移動・コイン反射攻撃・アニメーションを表す。

#pragma once

#include <array>
#include <memory>
#include <vector>

#include "DxLib.h"

class AssetManager;
class CameraRig;
class Enemy;
struct InputState;

/// @brief プレイヤーのアニメーション種別。
enum class PlayerAnimation {
    Idle,
    Move,
    Jump,
    Dodge,
    Aim,
    Count,
};

/// @brief アニメーションを適用する体の部位。
enum class AnimationLayer {
    Lower, ///< 下半身（移動・待機）。
    Upper, ///< 上半身（コインを構える動作）。
    Full,  ///< 全身。上半身レイヤーを解除してから再生する。
};

/// @brief プレイヤーの行動状態。
enum class PlayerState {
    Normal,
    ThrowCharging, ///< コインを投げ、スローモーション中に反射を待っている。
};

/// @brief プレイヤー1体。
/// @details 基本攻撃はコインを投げて跳弾させる方式であり、近接攻撃は持たない。
///          ベースモデルとアニメーションモデルは AssetManager のキャッシュを
///          借りるため、本クラスでは解放しない。カメラと反射候補の敵も
///          借用ポインタであり、所有者より長生きしない前提で使う。
class Player {
public:
    /// @param assetManager モデルキャッシュの所有者。
    explicit Player(AssetManager& assetManager);
    ~Player();

    Player(const Player&) = delete;
    Player& operator=(const Player&) = delete;

    /// @brief 戦闘開始時の状態へ戻す。モデルとアニメーションは再利用する。
    void ResetForBattle();

    /// @brief 移動・ジャンプ・回避を更新する。
    /// @param deltaTime プレイヤー側の時間倍率を適用した経過秒。
    /// @param input このフレームの入力状態。
    void UpdateLogic(float deltaTime, const InputState& input);

    /// @brief コイン投げと反射判定を更新する。
    /// @details コインは世界側のスローモーションとは別倍率で動くため、
    ///          ここには実時間の経過秒を渡し、内部で一度だけ倍率を適用する。
    /// @param rawDeltaTime 実時間の経過秒。
    /// @param input このフレームの入力状態。
    /// @param enemies 反射候補になる敵一覧。
    /// @param preferredTarget ロックオン中の敵。候補として優先する。
    void UpdateCoinThrow(float rawDeltaTime,
                         const InputState& input,
                         const std::vector<std::unique_ptr<Enemy>>& enemies,
                         Enemy* preferredTarget);

    /// @brief ダメージを受ける。無敵中や死亡時は無効。
    /// @return 実際にダメージを受けた場合はtrue。
    bool TakeDamage(float damage);

    /// @brief プレイヤーモデルを描画する。カメラが近すぎる場合はフェードする。
    void Draw() const;

    /// @brief 飛行中のコインと反射ガイドを描画する。
    void DrawCoinThrow() const;

    /// @brief 反射直後の弾道を短時間描画する。
    void DrawReflectTrajectory() const;

    /// @brief 移動方向の基準になるカメラを借用する。
    void SetCamera(CameraRig* camera) { camera_ = camera; }

    VECTOR GetPosition() const { return position_; }
    float GetCurrentYaw() const { return currentYaw_; }
    float GetHitPoints() const { return hitPoints_; }
    float GetMaxHitPoints() const { return maxHitPoints_; }
    bool IsDead() const { return hitPoints_ <= 0.0f; }
    bool IsDodging() const { return dodgeTimer_ > 0.0f; }
    bool IsInvulnerable() const { return IsDodging() || hurtInvulnerableTimer_ > 0.0f; }
    bool IsThrowCharging() const { return state_ == PlayerState::ThrowCharging; }

    /// @brief コインが頂点付近にあり、ジャスト入力を受け付けるか。
    bool IsJustWindow() const;

    VECTOR GetCoinPosition() const { return coinPosition_; }
    bool HasReflectCandidate() const { return reflectCandidate_ != nullptr; }
    VECTOR GetReflectCandidatePosition() const { return reflectCandidatePosition_; }
    bool IsJustFeedbackActive() const { return justFeedbackTimer_ > 0.0f; }
    int GetComboCount() const { return comboCount_; }
    int GetMaxComboCount() const { return maxComboCount_; }
    int GetJustCount() const { return justCount_; }

private:
    /// @brief アニメーション1本分の読み込み結果。
    struct AnimationClip {
        int modelHandle = -1; ///< AssetManager所有。解放しない。
        float durationSeconds = 1.0f; ///< 見た目の再生速度に合わせた長さ。
    };

    /// @brief 下半身／上半身レイヤーごとの再生状態。
    /// @details 切り替え時は直前のアニメーションを残し、ブレンド率で混ぜる。
    struct AnimationLayerState {
        PlayerAnimation currentAnimation = PlayerAnimation::Idle;
        PlayerAnimation previousAnimation = PlayerAnimation::Idle;
        bool hasCurrentAnimation = false;
        bool hasPreviousAnimation = false;
        int currentAttachIndex = -1;
        int previousAttachIndex = -1;
        float currentTotalTime = 0.0f;
        float previousTotalTime = 0.0f;
        float currentTimeSeconds = 0.0f;
        float previousTimeSeconds = 0.0f;
        bool isCurrentLooping = true;
        bool isPreviousLooping = true;
        float blendRate = 1.0f;
    };

    void LoadModelAndAnimations(AssetManager& assetManager);
    void PlayAnimation(PlayerAnimation animation, bool isLooping, AnimationLayer layer);
    void AttachAnimation(AnimationLayerState& layerState,
                         PlayerAnimation animation,
                         bool isLooping,
                         bool isUpperLayer);
    void ClearUpperAnimation();
    void UpdateAnimation(float deltaTime);
    void UpdateAnimationLayer(AnimationLayerState& layerState, float deltaTime, bool isUpperLayer);
    void CancelCoinThrow();
    VECTOR GetCameraForwardXZ() const;

    CameraRig* camera_ = nullptr; ///< 借用。所有者はSceneManager。

    VECTOR position_ = VGet(0.0f, 0.0f, 0.0f);
    VECTOR horizontalVelocity_ = VGet(0.0f, 0.0f, 0.0f);
    float verticalVelocity_ = 0.0f;
    bool isOnGround_ = true;
    float coyoteTimer_ = 0.0f;
    float jumpBufferTimer_ = 0.0f;
    float currentYaw_ = 0.0f;
    float targetYaw_ = 0.0f;

    float hitPoints_ = 100.0f;
    float maxHitPoints_ = 100.0f;
    float dodgeTimer_ = 0.0f;
    float dodgeCooldownTimer_ = 0.0f;
    float hurtInvulnerableTimer_ = 0.0f;
    VECTOR dodgeDirection_ = VGet(0.0f, 0.0f, 1.0f);

    int baseModelHandle_ = -1; ///< AssetManager所有。解放しない。
    std::array<AnimationClip, static_cast<size_t>(PlayerAnimation::Count)> animationClips_{};
    AnimationLayerState lowerAnimation_;
    AnimationLayerState upperAnimation_;

    PlayerState state_ = PlayerState::Normal;
    bool isCoinAlive_ = false;
    VECTOR coinPosition_ = VGet(0.0f, 0.0f, 0.0f);
    VECTOR coinVelocity_ = VGet(0.0f, 0.0f, 0.0f);
    Enemy* reflectCandidate_ = nullptr; ///< 借用。毎フレーム選び直す。
    VECTOR reflectCandidatePosition_ = VGet(0.0f, 0.0f, 0.0f);
    VECTOR reflectTargetPosition_ = VGet(0.0f, 0.0f, 0.0f);
    bool isReflectShotVisible_ = false;
    bool didReflectHit_ = false;
    bool wasLastHitJust_ = false;
    float reflectDrawTimer_ = 0.0f;
    float justFeedbackTimer_ = 0.0f;

    int comboCount_ = 0;
    int maxComboCount_ = 0;
    int justCount_ = 0;
    float comboTimer_ = 0.0f;
};
