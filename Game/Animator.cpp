/// @file Animator.cpp
/// @brief ビヘイビアツリー式アニメーターの評価。

#include "Animator.h"

#include <algorithm>
#include <array>

namespace {

/// @brief ツリーノードの種類。
enum class NodeType {
    Selector,  ///< 子を上から評価し、最初に成功したものを採用する。
    Sequence,  ///< 子がすべて成功したときだけ成功する。
    Condition, ///< パラメータ条件。成功／失敗だけを返す。
    Action,    ///< ステートを選んで成功する葉。
};

/// @brief 条件ノードの判定内容。
enum class Condition {
    Death,        ///< 死亡している。
    Down,         ///< ダウン中。
    Hit,          ///< 被弾トリガー、または被弾リアクション中。
    Dodge,        ///< 回避トリガー、または回避中・空中で回避ステート保持。
    Jump,         ///< ジャンプトリガー、または空中でジャンプステート保持。
    Attack,       ///< 攻撃トリガー、または攻撃の予備動作中。
    AirborneHold, ///< 空中では現在のステートを保持する。
    Dash,         ///< 接地していてダッシュ中で移動入力がある。
    Moving,       ///< 接地していて移動入力がしきい値を超えている。
    Always,       ///< 常に成功する（待機へのフォールバック）。
};

/// @brief ツリーノード1つ分。子は配列内の連続範囲で表す。
struct Node {
    NodeType type;
    Condition condition;
    AnimatorState state; ///< Actionのとき選ぶステート。
    int firstChild;
    int childCount;
};

/// @brief 全身ステートのツリー。優先順位は子の並び順そのもの。
/// @details セレクタ配下の各シーケンスが「条件 → ステート」を表す。
///          AirborneHold の Action は現在のステートをそのまま返すため、
///          state には Idle を置き、評価時に現在ステートへ読み替える。
constexpr std::array<Node, 31> kTree = {{
    // 0: ルートのセレクタ（死亡＞ダウン＞被弾＞回避＞ジャンプ＞攻撃＞
    //    空中保持＞ダッシュ＞移動＞待機）。
    {NodeType::Selector, Condition::Always, AnimatorState::Idle, 1, 10},
    // 1〜10: 各シーケンス。子は条件とアクションの2つ。
    {NodeType::Sequence, Condition::Always, AnimatorState::Death, 11, 2},
    {NodeType::Sequence, Condition::Always, AnimatorState::Down, 13, 2},
    {NodeType::Sequence, Condition::Always, AnimatorState::Hit, 15, 2},
    {NodeType::Sequence, Condition::Always, AnimatorState::Dodge, 17, 2},
    {NodeType::Sequence, Condition::Always, AnimatorState::Jump, 19, 2},
    {NodeType::Sequence, Condition::Always, AnimatorState::Attack, 21, 2},
    {NodeType::Sequence, Condition::Always, AnimatorState::Idle, 23, 2},
    {NodeType::Sequence, Condition::Always, AnimatorState::Dash, 25, 2},
    {NodeType::Sequence, Condition::Always, AnimatorState::Move, 27, 2},
    {NodeType::Sequence, Condition::Always, AnimatorState::Idle, 29, 2},
    // 11〜30: 条件とアクションの組。
    {NodeType::Condition, Condition::Death, AnimatorState::Idle, 0, 0},
    {NodeType::Action, Condition::Always, AnimatorState::Death, 0, 0},
    {NodeType::Condition, Condition::Down, AnimatorState::Idle, 0, 0},
    {NodeType::Action, Condition::Always, AnimatorState::Down, 0, 0},
    {NodeType::Condition, Condition::Hit, AnimatorState::Idle, 0, 0},
    {NodeType::Action, Condition::Always, AnimatorState::Hit, 0, 0},
    {NodeType::Condition, Condition::Dodge, AnimatorState::Idle, 0, 0},
    {NodeType::Action, Condition::Always, AnimatorState::Dodge, 0, 0},
    {NodeType::Condition, Condition::Jump, AnimatorState::Idle, 0, 0},
    {NodeType::Action, Condition::Always, AnimatorState::Jump, 0, 0},
    {NodeType::Condition, Condition::Attack, AnimatorState::Idle, 0, 0},
    {NodeType::Action, Condition::Always, AnimatorState::Attack, 0, 0},
    {NodeType::Condition, Condition::AirborneHold, AnimatorState::Idle, 0, 0},
    {NodeType::Action, Condition::AirborneHold, AnimatorState::Idle, 0, 0},
    {NodeType::Condition, Condition::Dash, AnimatorState::Idle, 0, 0},
    {NodeType::Action, Condition::Always, AnimatorState::Dash, 0, 0},
    {NodeType::Condition, Condition::Moving, AnimatorState::Idle, 0, 0},
    {NodeType::Action, Condition::Always, AnimatorState::Move, 0, 0},
    {NodeType::Condition, Condition::Always, AnimatorState::Idle, 0, 0},
    {NodeType::Action, Condition::Always, AnimatorState::Idle, 0, 0},
}};

/// @brief 条件ノードを評価する。
bool EvaluateCondition(Condition condition,
                       const AnimatorParameters& parameters,
                       const CharacterAnimatorTuning& tuning,
                       AnimatorState currentState)
{
    switch (condition) {
    case Condition::Death:
        return tuning.isDeathEnabled && parameters.isDead;
    case Condition::Down:
        return tuning.isDownEnabled && parameters.isDown;
    case Condition::Hit:
        return tuning.isHitEnabled &&
               (parameters.hitTrigger || parameters.isHitReacting);
    case Condition::Dodge:
        // 回避が終わっても空中では回避ステートを保ち、着地で次へ移る。
        // 従来の「着地するまで下半身を切り替えない」挙動と一致させる。
        return tuning.isDodgeEnabled &&
               (parameters.dodgeTrigger ||
                (currentState == AnimatorState::Dodge &&
                 (parameters.isDodging || !parameters.isGrounded)));
    case Condition::Jump:
        return tuning.isJumpEnabled &&
               (parameters.jumpTrigger ||
                (currentState == AnimatorState::Jump &&
                 !parameters.isGrounded));
    case Condition::Attack:
        return tuning.isAttackEnabled &&
               (parameters.attackTrigger || parameters.isAttacking);
    case Condition::AirborneHold:
        return !parameters.isGrounded;
    case Condition::Dash:
        return tuning.isDashEnabled && parameters.isGrounded &&
               parameters.isDashing &&
               parameters.moveInput > tuning.moveInputThreshold;
    case Condition::Moving:
        return tuning.isMoveEnabled && parameters.isGrounded &&
               parameters.moveInput > tuning.moveInputThreshold;
    case Condition::Always:
    default:
        return true;
    }
}

/// @brief ノードを再帰評価する。成功したら選んだステートを返す。
bool EvaluateNode(int nodeIndex,
                  const AnimatorParameters& parameters,
                  const CharacterAnimatorTuning& tuning,
                  AnimatorState currentState,
                  AnimatorState& selectedState)
{
    const Node& node = kTree[static_cast<size_t>(nodeIndex)];
    switch (node.type) {
    case NodeType::Selector:
        for (int i = 0; i < node.childCount; ++i) {
            if (EvaluateNode(node.firstChild + i, parameters, tuning,
                             currentState, selectedState)) {
                return true;
            }
        }
        return false;
    case NodeType::Sequence:
        for (int i = 0; i < node.childCount; ++i) {
            if (!EvaluateNode(node.firstChild + i, parameters, tuning,
                              currentState, selectedState)) {
                return false;
            }
        }
        return true;
    case NodeType::Condition:
        return EvaluateCondition(node.condition, parameters, tuning,
                                 currentState);
    case NodeType::Action:
    default:
        // 空中保持だけは現在のステートをそのまま選ぶ。
        selectedState = node.condition == Condition::AirborneHold
                            ? currentState
                            : node.state;
        return true;
    }
}

/// @brief ステートごとの再生設定を選ぶ。
const AnimatorStateTuning& StateTuningFor(
    const CharacterAnimatorTuning& tuning, AnimatorState state)
{
    switch (state) {
    case AnimatorState::Move:
        return tuning.move;
    case AnimatorState::Jump:
        return tuning.jump;
    case AnimatorState::Dodge:
        return tuning.dodge;
    case AnimatorState::Aim:
        return tuning.aim;
    case AnimatorState::Attack:
        return tuning.attack;
    case AnimatorState::Shoot:
        return tuning.shoot;
    case AnimatorState::CoinThrow:
        return tuning.coinThrow;
    case AnimatorState::Reload:
        return tuning.reload;
    case AnimatorState::Dash:
        return tuning.dash;
    case AnimatorState::Hit:
        return tuning.hit;
    case AnimatorState::Down:
        return tuning.down;
    case AnimatorState::Death:
        return tuning.death;
    case AnimatorState::Idle:
    case AnimatorState::Count:
    default:
        return tuning.idle;
    }
}

} // namespace

const char* AnimatorStateName(AnimatorState state)
{
    switch (state) {
    case AnimatorState::Move:
        return "Move";
    case AnimatorState::Jump:
        return "Jump";
    case AnimatorState::Dodge:
        return "Dodge";
    case AnimatorState::Aim:
        return "Aim";
    case AnimatorState::Attack:
        return "Attack";
    case AnimatorState::Shoot:
        return "Shoot";
    case AnimatorState::CoinThrow:
        return "CoinThrow";
    case AnimatorState::Reload:
        return "Reload";
    case AnimatorState::Dash:
        return "Dash";
    case AnimatorState::Hit:
        return "Hit";
    case AnimatorState::Down:
        return "Down";
    case AnimatorState::Death:
        return "Death";
    case AnimatorState::Idle:
    case AnimatorState::Count:
    default:
        return "Idle";
    }
}

void BehaviorTreeAnimator::Reset(AnimatorState state)
{
    currentState_ = state;
    stateTimeSeconds_ = 0.0f;
    hasState_ = true;
}

AnimatorDecision BehaviorTreeAnimator::Update(
    float deltaTime, const AnimatorParameters& parameters,
    const CharacterAnimatorTuning& tuning)
{
    if (!hasState_) {
        Reset();
    }
    AnimatorState selectedState = AnimatorState::Idle;
    EvaluateNode(0, parameters, tuning, currentState_, selectedState);

    // 同じステートでもトリガーが来たら再生し直す（連続回避・連続攻撃）。
    const bool isRetrigger =
        (selectedState == AnimatorState::Dodge && parameters.dodgeTrigger) ||
        (selectedState == AnimatorState::Jump && parameters.jumpTrigger) ||
        (selectedState == AnimatorState::Attack && parameters.attackTrigger) ||
        (selectedState == AnimatorState::Hit && parameters.hitTrigger);

    AnimatorDecision decision;
    decision.previousState = currentState_;
    decision.state = selectedState;
    decision.isStateChanged =
        selectedState != currentState_ || isRetrigger;
    if (decision.isStateChanged) {
        currentState_ = selectedState;
        stateTimeSeconds_ = 0.0f;
    } else {
        stateTimeSeconds_ += std::max(0.0f, deltaTime);
    }
    decision.stateTimeSeconds = stateTimeSeconds_;

    const AnimatorStateTuning& stateTuning =
        StateTuningFor(tuning, selectedState);
    decision.blendSeconds = std::max(0.0f, stateTuning.blendSeconds);
    decision.playbackSpeed =
        std::clamp(stateTuning.playbackSpeed, 0.01f, 10.0f);
    decision.isLooping = stateTuning.isLooping;
    decision.isRootMotionEnabled = stateTuning.isRootMotionEnabled;
    decision.rootMotionScale =
        std::clamp(stateTuning.rootMotionScale, 0.0f, 5.0f);
    decision.isRootMotionVertical = stateTuning.isRootMotionVertical;

    const AnimatorDecision aimDecision = EvaluateAim(parameters, tuning);
    decision.isAimRestart = aimDecision.isAimRestart;
    decision.aimBlendSeconds = aimDecision.aimBlendSeconds;
    decision.aimPlaybackSpeed = aimDecision.aimPlaybackSpeed;
    decision.isAimLooping = aimDecision.isAimLooping;
    decision.upperState = aimDecision.upperState;
    decision.isUpperRestart = aimDecision.isUpperRestart;
    decision.upperBlendSeconds = aimDecision.upperBlendSeconds;
    decision.upperPlaybackSpeed = aimDecision.upperPlaybackSpeed;
    decision.isUpperLooping = aimDecision.isUpperLooping;
    return decision;
}

AnimatorDecision BehaviorTreeAnimator::EvaluateAim(
    const AnimatorParameters& parameters,
    const CharacterAnimatorTuning& tuning) const
{
    // 上半身は全身と並行に評価する。リロード、コイン投げ、射撃は
    // 構えより優先し、どれも無ければ構えを維持する。
    AnimatorDecision decision;
    decision.state = currentState_;
    decision.previousState = currentState_;
    decision.stateTimeSeconds = stateTimeSeconds_;
    AnimatorState upperState = AnimatorState::Aim;
    bool isRestart = false;
    if (parameters.reloadTrigger || parameters.isReloading) {
        upperState = AnimatorState::Reload;
        isRestart = parameters.reloadTrigger;
    } else if (parameters.coinThrowTrigger) {
        upperState = AnimatorState::CoinThrow;
        isRestart = true;
    } else if (parameters.shootTrigger) {
        upperState = AnimatorState::Shoot;
        isRestart = true;
    } else {
        isRestart = parameters.aimTrigger ||
                    (parameters.isAiming && !parameters.isUpperAimActive);
    }
    const AnimatorStateTuning& upperTuning =
        StateTuningFor(tuning, upperState);
    decision.upperState = upperState;
    decision.isUpperRestart = tuning.isAimEnabled && isRestart;
    decision.upperBlendSeconds = std::max(0.0f, upperTuning.blendSeconds);
    decision.upperPlaybackSpeed =
        std::clamp(upperTuning.playbackSpeed, 0.01f, 10.0f);
    decision.isUpperLooping = upperTuning.isLooping;
    // 従来の照準用フィールドも同じ内容で埋める。
    decision.isAimRestart = decision.isUpperRestart;
    decision.aimBlendSeconds = decision.upperBlendSeconds;
    decision.aimPlaybackSpeed = decision.upperPlaybackSpeed;
    decision.isAimLooping = decision.isUpperLooping;
    return decision;
}
