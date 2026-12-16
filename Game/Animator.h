/// @file Animator.h
/// @brief ビヘイビアツリー式アニメーターのステート評価。

#pragma once

#include "../Sys/TuningConfig.h"

/// @brief アニメーターが選ぶステート。
/// @details プレイヤーは Idle〜Dash、敵は Idle／Move／Attack に加え
///          Hit／Down／Death を使う。評価の仕組みは共通。
enum class AnimatorState {
    Idle,
    Move,
    Jump,
    Dodge,
    Aim,
    Attack,
    Shoot,
    CoinThrow,
    Reload,
    Dash,
    Hit,   ///< 被弾リアクション（敵）。
    Down,  ///< WEAK・大ダウン（敵）。
    Death, ///< 死亡（敵）。
    Count,
};

/// @brief ステート名（表示・ログ用）。
const char* AnimatorStateName(AnimatorState state);

/// @brief アニメーターへ渡す1フレーム分のパラメータ。
/// @details 本編とプレビューで同じ評価コードを使うため、入力の供給側
///          （移動・戦闘・AI・プレビュー操作）だけがこの値を組み立てる。
struct AnimatorParameters {
    float speed = 0.0f;      ///< 水平速度（m/s）。表示と将来の条件用。
    float moveInput = 0.0f;  ///< 移動入力の大きさ（0〜1程度）。
    bool isGrounded = true;  ///< 接地しているか。
    bool isAiming = false;   ///< 照準・射撃中か。
    bool isUpperAimActive = false; ///< 上半身の構えが再生中か。
    bool aimTrigger = false;    ///< 構え開始の瞬間。
    bool shootTrigger = false;  ///< 射撃の瞬間。
    bool coinThrowTrigger = false; ///< コイン投げの瞬間。
    bool reloadTrigger = false; ///< リロード開始の瞬間。
    bool isReloading = false;   ///< リロード中か。
    bool jumpTrigger = false;   ///< ジャンプ開始の瞬間。
    bool dodgeTrigger = false;  ///< 回避開始の瞬間。
    bool isDodging = false;     ///< 回避中か。
    bool attackTrigger = false; ///< 攻撃開始の瞬間。
    bool isAttacking = false;   ///< 攻撃の予備動作中か。
    bool isDashing = false;     ///< ダッシュ中か。
    bool hitTrigger = false;    ///< 被弾した瞬間（敵）。
    bool isHitReacting = false; ///< 被弾リアクション中か（敵）。
    bool isDown = false;        ///< ダウン中か（敵）。
    bool isDead = false;        ///< 死亡しているか（敵）。
};

/// @brief アニメーターの評価結果。
struct AnimatorDecision {
    AnimatorState state = AnimatorState::Idle;
    AnimatorState previousState = AnimatorState::Idle;
    bool isStateChanged = false; ///< ステート遷移または再トリガー。
    float blendSeconds = 0.0f;   ///< 遷移ブレンド時間。
    float playbackSpeed = 1.0f;  ///< 再生速度倍率。
    bool isLooping = true;       ///< ループ再生するか。
    bool isRootMotionEnabled = false; ///< ルートモーションを使うか。
    float rootMotionScale = 1.0f;     ///< ルート移動量の倍率。
    bool isRootMotionVertical = false; ///< 上下動も位置へ反映するか。
    float stateTimeSeconds = 0.0f; ///< 現在ステートに入ってからの時間。
    /// @brief 上半身の構え（Aim）を再生し直すか。
    bool isAimRestart = false;
    float aimBlendSeconds = 0.0f;
    float aimPlaybackSpeed = 1.0f;
    bool isAimLooping = false;
    /// @brief 上半身アクション（Aim／Shoot／CoinThrow／Reload）。
    AnimatorState upperState = AnimatorState::Aim;
    bool isUpperRestart = false;
    float upperBlendSeconds = 0.0f;
    float upperPlaybackSpeed = 1.0f;
    bool isUpperLooping = false;
};

/// @brief セレクタ／シーケンス／条件ノードでステートを選ぶアニメーター。
/// @details ツリーは固定ノード配列で持ち、毎フレームの確保はしない。
///          優先順位は上から順に
///          死亡 ＞ ダウン ＞ 被弾 ＞ 回避 ＞ ジャンプ ＞ 攻撃 ＞
///          空中保持 ＞ ダッシュ ＞ 移動 ＞ 待機。
///          照準（Aim）は上半身レイヤーとして並行に評価する。
///          遷移条件のしきい値・有効無効・ブレンド・再生速度・ループは
///          設定（CharacterAnimatorTuning）で変えられ、実行中に反映される。
class BehaviorTreeAnimator {
public:
    BehaviorTreeAnimator() = default;

    /// @brief 現在ステートを指定して初期化する。
    void Reset(AnimatorState state = AnimatorState::Idle);

    /// @brief ツリーを評価し、ステートと再生設定を決める。
    /// @param deltaTime 経過秒。ステート滞在時間の加算に使う。
    /// @param parameters このフレームのパラメータ。
    /// @param tuning 遷移条件とステートごとの再生設定。
    AnimatorDecision Update(float deltaTime,
                            const AnimatorParameters& parameters,
                            const CharacterAnimatorTuning& tuning);

    /// @brief 上半身の照準・射撃・コイン投げ・リロードだけを評価する。
    /// @details 優先順位はリロード＞コイン投げ＞射撃＞構え。
    ///          全身の再評価を挟まないため、プレビューで選んだ
    ///          アニメーションを上書きしない。
    AnimatorDecision EvaluateAim(const AnimatorParameters& parameters,
                                 const CharacterAnimatorTuning& tuning) const;

    AnimatorState GetState() const { return currentState_; }
    float GetStateTimeSeconds() const { return stateTimeSeconds_; }

private:
    AnimatorState currentState_ = AnimatorState::Idle;
    float stateTimeSeconds_ = 0.0f;
    bool hasState_ = false;
};
