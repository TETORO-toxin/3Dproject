/// @file Enemy.h
/// @brief 敵1体の状態・追跡AI・被弾処理を表す。

#pragma once

#include <algorithm>
#include <array>
#include <memory>
#include <string>
#include <vector>

#include "AnimationAttach.h"
#include "Animator.h"
#include "ModelBounds.h"
#include "DxLib.h"
#include "SpringBone.h"

class AssetManager;
class NavMesh;
class TuningConfig;
struct CharacterAnimatorTuning;
struct EnemyTypeTuning;

/// @brief 敵の役割。近接、射撃、大型で行動と数値が変わる。
enum class EnemyType {
    Melee,
    Shooter,
    Heavy,
    Shield, ///< 正面の通常射撃を跳ね返す盾持ち。コイン跳弾が有効。
    Boss,   ///< 大型の発展形。攻撃準備中のジャストで大ダウンする。
};

/// @brief 敵のアニメーション種別。文字列キーではなく列挙型で扱う。
enum class EnemyAnimation {
    Idle,
    Move,
    Attack,
    Hit,   ///< 被弾リアクション。
    Down,  ///< WEAK・大ダウン中。
    Death, ///< 死亡。
    Count,
};

namespace EnemyDetail {

/// @brief 敵タイプごとの数値。役割の違いはここへ集約する。
struct Stats {
    float hitPoints;
    float moveSpeed;
    float modelScale;
    float stopDistance;
    float attackRange;
    float attackWindupSeconds;
    float attackCooldownSeconds;
    float attackDamage;
    float launchVelocity;
    float weakGainScale;
    float capsuleRadius;
    float capsuleHeight;
    /// @brief 移動・押し出しに使う半径。被弾カプセルとは分ける。
    /// @details ボスは翼などを含む実寸カプセルが太くなり、そのまま
    ///          移動判定に使うと初期位置や入口で引っ掛かるため、
    ///          移動側だけ上限を設ける。見た目と被弾判定は変えない。
    float moveRadius = 0.45f;
};

} // namespace EnemyDetail

/// @brief 敵1体。
/// @details モデル本体は複製ハンドルを所有し、アニメーションモデルは
///          AssetManager のキャッシュを借りる。NavMesh も借用であり、
///          所有者（SceneManager）より長生きしてはならない。
class Enemy {
public:
    /// @param assetManager モデルキャッシュの所有者。
    /// @param position 初期位置。
    /// @param type 敵の役割。
    /// @param tuningConfig 外部設定。所有者はSceneManager。
    Enemy(AssetManager& assetManager, const VECTOR& position,
          EnemyType type, const TuningConfig& tuningConfig);
    ~Enemy();

    /// @brief 全種類のモデル・アニメーションを事前に読み込み、検証を済ませる。
    /// @details 出現のたびにボーン照合・姿勢検証・テクスチャ読み込みを
    ///          繰り返すと、ウェーブ開始やチュートリアルのステップ切替で
    ///          ゲームが固まる。ロード中に種類ごとに1体だけ仮生成して
    ///          キャッシュを温め、出現時は複製と状態初期化だけにする。
    static void PreloadAllTypes(AssetManager& assetManager,
                                const TuningConfig& tuningConfig);

    Enemy(const Enemy&) = delete;
    Enemy& operator=(const Enemy&) = delete;

    /// @brief 追跡・攻撃・空中状態を更新する。
    /// @param deltaTime 世界時間でスケール済みの経過秒。
    /// @param neighbors 敵同士の分離に使う全敵（自分を含む）。
    /// @param playerPosition プレイヤーの現在位置。
    void Update(float deltaTime,
                const std::vector<std::unique_ptr<Enemy>>& neighbors,
                const VECTOR& playerPosition,
                float playerCapsuleRadius = 0.45f);

    /// @brief モデルを描画する。読み込み失敗時はワイヤーフレームで代替する。
    /// @param isMonochrome WIPEOUT演出中など、白黒映画のようなモノクロで描くか。
    void Draw(bool isMonochrome = false) const;

    /// @brief プレビュー用にアニメーションを切り替えて進める。
    /// @param animationIndex EnemyAnimationの並び。-1なら現在のまま進める。
    void UpdatePreviewAnimation(int animationIndex, float deltaTime);

    /// @brief ブレンド確認用に2ステートを指定率で混ぜて表示する。
    void SetAnimationBlendPreview(AnimatorState fromState,
                                  AnimatorState toState, float blendRate);

    /// @brief ブレンド確認を解除し、通常の遷移へ戻す。
    void ClearAnimationBlendPreview();

    /// @brief アニメーションプレビュー用に操作パラメータで更新する。
    /// @details 移動入力で位置と向きを進め、攻撃トリガーで攻撃する。
    ///          ステート選択は本編と同じアニメーター評価を使う。
    void UpdateAnimatorPreview(const AnimatorParameters& parameters,
                               float deltaTime);

    /// @brief アニメーションプレビュー表示用の状態。
    struct AnimationPreviewInfo {
        const char* stateName = "Idle";
        const char* previousStateName = "Idle";
        float stateTimeSeconds = 0.0f;
        float clipTimeSeconds = 0.0f;
        float clipDurationSeconds = 0.0f;
        float blendRate = 1.0f;
        float speed = 0.0f;
        float moveInput = 0.0f;
        bool isGrounded = true;
        bool isAttacking = false;
        bool isLooping = true;
        bool hasAnimation = false;
        int matchedBoneCount = 0;
        int totalBoneCount = 0;
        bool isBoneMatchUsable = true;
        bool isRootMotionEnabled = false;
        bool isRootMotionVertical = false;
        float rootMotionScale = 1.0f;
        VECTOR rootMotionDelta = VGet(0.0f, 0.0f, 0.0f);
        VECTOR rootMotionTotal = VGet(0.0f, 0.0f, 0.0f);
    };

    /// @brief 現在のアニメーター状態をプレビュー表示用に返す。
    AnimationPreviewInfo GetAnimationPreviewInfo() const;

    /// @brief プレビュー用に位置と向きを設定する。
    void SetPreviewPose(const VECTOR& position, float yawRadians)
    {
        position_ = position;
        yaw_ = yawRadians;
    }

    VECTOR GetPosition() const { return position_; }
    float GetHitPoints() const { return hitPoints_; }
    float GetMaxHitPoints() const { return maxHitPoints_; }
    float GetWeakGauge() const { return weakGauge_; }
    bool IsDead() const { return isDead_; }
    /// @brief 死亡アニメーションを再生し終えたか（未設定なら即座にtrue）。
    /// @details 撃破の数え上げは死亡時点で済ませ、モデルだけ少し残す。
    bool IsDeathAnimationFinished() const
    {
        return !isDead_ || deathTimer_ <= 0.0f;
    }
    /// @brief 撃破数を数え済みか。死亡表示中も二重に数えないため。
    bool IsDefeatCounted() const { return isDefeatCounted_; }
    void MarkDefeatCounted() { isDefeatCounted_ = true; }
    bool IsWeak() const { return isWeak_; }
    /// @brief コインの弱点マークが付いているか。銃撃がクリティカルになる。
    bool IsWeakMarked() const { return weakMarkTimer_ > 0.0f && !isDead_; }
    /// @brief 弱点マークの残り秒数。頭上表示に使う。
    float GetWeakMarkTimer() const { return weakMarkTimer_; }
    /// @brief 弱点マークを付ける（コインを直接当てたとき）。
    void ApplyWeakMark(float durationSeconds)
    {
        if (!isDead_) {
            weakMarkTimer_ = std::max(weakMarkTimer_, durationSeconds);
        }
    }
    bool IsAirborne() const { return isAirborne_; }
    /// @brief 攻撃の予備動作中か。頭上の警告表示に使う。
    bool IsAttacking() const { return attackWindupTimer_ > 0.0f; }
    /// @brief 攻撃モーション再生中か。予備動作から振り終わりまで含む。
    bool IsAttackMotionPlaying() const
    {
        return attackAnimationTimer_ > 0.0f;
    }
    /// @brief 盾持ちが指定位置からの通常射撃を正面で受け止めるか。
    /// @details WEAK・ダウン中は盾を構えられないため無効になる。
    bool IsShieldBlocking(const VECTOR& fromPosition) const;
    /// @brief ボスの大ダウン中か。無防備で被ダメージが増える。
    bool IsDown() const { return downTimer_ > 0.0f; }
    /// @brief 大ダウンの残り時間。頭上表示に使う。
    float GetDownTimer() const { return downTimer_; }
    /// @brief 大ダウン残り時間の割合（1→0）。残りゲージに使う。
    float GetDownRemainingRate() const
    {
        return downDuration_ > 0.0f
                   ? std::clamp(downTimer_ / downDuration_, 0.0f, 1.0f)
                   : 0.0f;
    }
    /// @brief 攻撃予兆・ダウン表示の強さ（エディタ設定）。
    float GetTelegraphStrength() const;
    /// @brief ボスを大ダウンさせる。攻撃の予備動作も中断する。
    void ApplyDown(float durationSeconds);
    EnemyType GetType() const { return type_; }
    /// @brief 近接攻撃のダメージ。射撃型は弾側で扱う。
    float GetAttackDamage() const;
    /// @brief 近接攻撃が届く距離。デバッグ表示の攻撃判定リングに使う。
    float GetAttackRange() const;
    /// @brief 判定発生時に実際に当たる距離。表示と判定で共用する。
    float GetAttackHitRange() const;
    /// @brief 近接攻撃が当たる正面の半角（ラジアン）。
    /// @details 大型・ボスは全周（π）。予兆の扇も同じ角度を使う。
    float GetAttackHalfAngleRadians() const;
    /// @brief プレイヤーが近接攻撃の判定範囲（距離・高さ・正面角度）に
    ///        入っているか。
    bool IsPlayerInAttackHitArea(const VECTOR& playerPosition) const;
    /// @brief 判定発生の瞬間かどうか。デバッグ表示でリングを光らせる。
    /// @details 判定そのものは一瞬だけ発生し、この表示用タイマーは
    ///          発生直後の短い間だけ残る。
    bool IsAttackHitMoment() const { return attackHitFlashTimer_ > 0.0f; }
    /// @brief 予備動作の進み具合（0〜1）。警告表示の強さに使う。
    float GetAttackWindupProgress() const
    {
        return attackWindupDuration_ > 0.0f
                   ? 1.0f - attackWindupTimer_ / attackWindupDuration_
                   : 0.0f;
    }
    /// @brief 現在の向き（ラジアン）。デバッグ表示に使う。
    float GetYaw() const { return yaw_; }
    /// @brief 被弾カプセルの半径。モデル実寸から自動決定する。
    float GetCapsuleRadius() const;
    /// @brief 移動・押し出し・分離に使う半径。被弾カプセルとは別。
    float GetMoveRadius() const;
    /// @brief 被弾カプセルの全高。モデル実寸から自動決定する。
    float GetHeight() const;
    /// @brief 足元からモデル頭頂までの高さ。頭上表示の基準に使う。
    float GetModelTopOffset() const;
    /// @brief 頭上表示の基準位置。モデルの中心と頭頂へ合わせる。
    VECTOR GetOverheadPosition() const;
    /// @brief 被弾カプセルの中心線の下端（足元側の球中心）。
    VECTOR GetCapsuleBottom() const;
    /// @brief 被弾カプセルの中心線の上端（頭側の球中心）。
    VECTOR GetCapsuleTop() const;
    /// @brief レイと被弾カプセルの交差距離。交わらなければ負の値。
    /// @param origin レイの起点。 @param direction 正規化済みの方向。
    float RaycastCapsule(const VECTOR& origin,
                         const VECTOR& direction) const;
    /// @brief 胸の位置。射撃と反射の狙点に使う。
    VECTOR GetChestPosition() const;
    /// @brief 体の中心（被弾カプセルの中心）。ロックオンの注視点に使う。
    VECTOR GetBodyCenterPosition() const;

    /// @brief 弾の発生位置（射撃型）。
    /// @details 既定は胸の位置。種類別設定で手ボーン基準に切り替え
    ///          でき、左右・上下・前後のずれ（shotOriginOffset）を
    ///          敵の向きに合わせて加える。手ボーンが取れない場合は
    ///          胸の位置へ戻る。予兆の帯もこの位置から引く。
    VECTOR GetShotOriginPosition() const;

    /// @brief 攻撃の命中判定タイミングが来ていればtrueを返し、状態を消費する。
    bool ConsumeAttackHit();

    /// @brief 射撃型の発射タイミングが来ていればtrueを返し、状態を消費する。
    bool ConsumeShotRequest();
    /// @brief 攻撃の予備動作を始めた瞬間を1回だけ返す。ボイス用。
    bool ConsumeAttackStart();
    /// @brief 大ダウンから復帰した瞬間を1回だけ返す。ボイス用。
    bool ConsumeDownRecover();

    /// @brief 射撃またはコイン反射の命中を適用する。
    /// @param damage 与えるダメージ。
    /// @param weakGain WEAKゲージの増加量。
    /// @return この命中で倒れた場合はtrue。
    bool ApplyHit(float damage, float weakGain);

    /// @brief 命中方向へ吹き飛ばす。重い種類ほど動きにくい。
    /// @param direction 吹き飛ぶ向き（水平、長さは問わない）。
    /// @param speed 初速（m/s）。種類別の重さで減衰する。
    void ApplyKnockback(const VECTOR& direction, float speed);

    /// @brief 被弾フラッシュの残り時間。描画の強調表示に使う。
    float GetHitFlashTimer() const { return hitFlashTimer_; }

    /// @brief 空中の敵への追撃を終え、地上へ戻す。
    void FinishAirborneAssault();

    /// @brief 追跡目標を設定する。
    void SetTargetPosition(const VECTOR& targetPosition) { targetPosition_ = targetPosition; }

    /// @brief 経路探索に使うNavMeshを借用する。
    void SetNavMesh(const NavMesh* navMesh) { navMesh_ = navMesh; }

    /// @brief チュートリアル用の止まった的として扱うかを設定する。
    /// @details 移動も攻撃もせず、その場で待機モーションだけを再生する。
    ///          盾持ちが正面を向けるよう、向きだけはプレイヤーへ合わせる。
    void SetStationaryTarget(bool isStationary)
    {
        isStationaryTarget_ = isStationary;
    }

private:
    /// @brief アニメーション1本分の読み込み結果。
    struct AnimationClip {
        int modelHandle = -1; ///< AssetManager所有。解放しない。
        float playbackSpeed = 1.0f;
        std::string path; ///< ログ表示用のアニメーションパス。
        AnimationBoneMatch boneMatch; ///< 本体とのボーン名照合結果。
    };

    void LoadAnimations(AssetManager& assetManager);
    /// @brief 自分の種類の設定（盾・ボスも独立した項目を持つ）。
    const EnemyTypeTuning& TypeTuning() const;
    /// @brief 自分の種類のアニメーター設定。
    const CharacterAnimatorTuning& AnimatorTuning() const;
    /// @brief 実際に使うモデルの正面ずれ補正（度）。
    /// @details 種類別モデルがあれば種類別、無ければ敵共通の値。
    float ModelYawOffsetDegrees() const;
    /// @brief 実際に使うモデルの前後倒れ補正（度）。
    float ModelPitchOffsetDegrees() const;
    /// @brief 実際に使うモデルの左右倒れ補正（度）。
    float ModelRollOffsetDegrees() const;
    /// @brief 現在のアニメーションの単位違いを打ち消す描画倍率。
    /// @details アニメーション未装着時は1。ブレンド中は遷移元と
    ///          遷移先の補正を混ぜ、大きさが跳ねないようにする。
    float AnimationScaleCorrection() const;
    void PlayAnimation(EnemyAnimation animation, bool isLooping,
                       float blendSeconds = 0.0f,
                       float playbackSpeedScale = 1.0f,
                       bool isForceRestart = false);
    /// @brief アニメーターを評価し、結果を反映する。
    void UpdateAnimator(float deltaTime,
                        const AnimatorParameters& parameters);
    void UpdateAnimation(float deltaTime);
    void RequestPathTo(const VECTOR& goal);
    bool HasLineOfSight(const VECTOR& from, const VECTOR& to) const;
    /// @brief 崖やスロープ側面を切らずに直進できるか。
    bool HasWalkableLine(const VECTOR& from, const VECTOR& to) const;
    void AddWeakGauge(float weakGain);
    void Launch();
    /// @brief 表示中モデルのメッシュ範囲を測って保持する。
    void EnsureModelBounds() const;
    /// @brief モデル実寸を反映した現在の数値を返す。
    EnemyDetail::Stats CurrentStats() const;
    /// @brief クリップを最後まで再生するのにかかる秒数。未設定なら0。
    float ClipDurationSeconds(EnemyAnimation animation) const;
    /// @brief 死亡モーション中に描画位置へ足す接地補正（メートル）。
    /// @details 立ち姿勢向けの上下オフセットのまま倒れると浮いて
    ///          見えるため、種類別の補正値を死亡アニメーションの進行に
    ///          合わせて滑らかに効かせる。生存中は0。
    float DeathGroundOffsetY() const;
    /// @brief ダウン中に描画位置へ足す接地補正（メートル）。
    /// @details 死亡時と同じく種類別の補正値を、ダウンの入りと
    ///          終わりに滑らかに効かせる。ダウン中以外は0。
    float DownGroundOffsetY() const;
    /// @brief 攻撃の軌跡1点分。内側（手元）と外側（先端）の組。
    struct AttackTrailSample {
        VECTOR inner{}; ///< 手元側の位置。
        VECTOR outer{}; ///< 先端側の位置（武器の先／指先の先）。
        float timeSeconds = 0.0f; ///< 記録した時刻（軌跡用時計）。
        float intensity = 0.0f;   ///< 振りの速さによる濃さ（0〜1）。
    };
    /// @brief 攻撃の軌跡を記録して描く。モデル描画後に呼ぶ。
    /// @details 手ボーン（武器持ちなら武器フレームがあればそちら）の
    ///          現在位置を毎フレーム記録し、帯状の軌跡として描く。
    ///          予備動作では薄く、振りが速い区間ほど濃くなる。
    ///          WIPEOUT中と死亡時は記録も描画もしない。
    void DrawAttackTrail(int modelHandle, bool isMonochrome) const;

    const TuningConfig* tuningConfig_ = nullptr; ///< 借用。所有者はSceneManager。
    EnemyType type_ = EnemyType::Melee;
    int modelHandle_ = -1; ///< 複製ハンドル。本オブジェクトが所有する。
    int baseModelHandle_ = -1; ///< 複製元（AssetManager所有）。検証キャッシュのキー。
    mutable ModelBounds::Bounds modelBounds_; ///< 実寸計測の結果。
    mutable int boundsModelHandle_ = -2; ///< 計測済みモデル。
    SpringBoneSystem springBones_; ///< 髪やスカート等の揺れもの。
    VECTOR position_{};
    float yaw_ = 0.0f;

    std::array<AnimationClip, static_cast<size_t>(EnemyAnimation::Count)> animationClips_{};
    EnemyAnimation currentAnimation_ = EnemyAnimation::Idle;
    int attachedAnimationIndex_ = -1;
    int previousAttachedAnimationIndex_ = -1; ///< ブレンド用に残す直前分。
    float previousAttachedAnimationTotalTime_ = 0.0f;
    float previousAnimationTime_ = 0.0f;
    bool isPreviousAnimationLooping_ = true;
    float previousPlaybackSpeed_ = 1.0f;
    float blendRate_ = 1.0f;
    bool isBlendRateManual_ = false; ///< ブレンド確認中は率を固定する。
    EnemyAnimation previousAnimation_ = EnemyAnimation::Idle;
    float blendDurationSeconds_ = 0.0f;
    float playbackSpeedScale_ = 1.0f; ///< アニメーター設定の再生速度倍率。
    int directAnimationModelHandle_ = -1; ///< アタッチ失敗時の代替描画用（借用）。
    float attachedAnimationTotalTime_ = 0.0f;
    float animationTime_ = 0.0f;
    bool isAnimationLooping_ = true;
    BehaviorTreeAnimator animator_; ///< ステート選択はツリー評価に任せる。
    AnimatorParameters lastAnimatorParameters_{}; ///< プレビュー表示用。
    AnimatorState previousAnimatorState_ = AnimatorState::Idle;
    bool hasAttemptedCurrentAnimation_ = false; ///< 再アタッチの繰り返し防止。
    VECTOR rootMotionCorrection_ = VGet(0.0f, 0.0f, 0.0f); ///< 腰移動の補正量。
    RootMotionTracker rootMotionTracker_; ///< ルート移動量の差分抽出。
    bool isRootMotionEnabled_ = false;   ///< 現在ステートの設定。
    bool isRootMotionVertical_ = false;
    float rootMotionScale_ = 1.0f;

    const NavMesh* navMesh_ = nullptr;
    VECTOR targetPosition_{};
    std::vector<VECTOR> path_;
    size_t currentPathIndex_ = 0;
    float pathRecalculationTimer_ = 0.0f;
    VECTOR lastPathGoal_{};      ///< 前回経路探索した目標位置。
    bool hasLastPathGoal_ = false;
    VECTOR lastPosition_{};      ///< 詰まり検出用の前回位置。
    float stuckCheckTimer_ = 0.0f;
    float detourTimer_ = 0.0f;   ///< 経路が無い／詰まったときの回り込み時間。
    float detourDirection_ = 1.0f;
    VECTOR previousPlayerPosition_{}; ///< プレイヤー速度推定用。
    VECTOR playerVelocity_{};         ///< 平滑化したプレイヤー速度。
    bool hasPreviousPlayerPosition_ = false;
    float backoffTimer_ = 0.0f;       ///< 詰まったとき一度下がる時間。
    VECTOR backoffDirection_{};       ///< 下がる方向。
    int stuckLevel_ = 0;              ///< 詰まりの段階。進めば戻る。
    float waypointTimer_ = 0.0f;      ///< 同じ経路点へ向かい続けた時間。
    size_t lastWaypointIndex_ = 0;    ///< 経路点の停滞検出用。
    VECTOR lastDesiredDirection_{};   ///< 詰まったとき下がる向きの基準。
    float lastTargetDistance_ = -1.0f; ///< 目標への接近が止まったかの判定用。

    float hitPoints_ = 100.0f;
    float maxHitPoints_ = 100.0f;
    bool isDead_ = false;
    bool isStationaryTarget_ = false; ///< チュートリアルの止まった的か。
    float attackCooldownTimer_ = 1.2f;
    float attackWindupTimer_ = 0.0f;
    float attackWindupDuration_ = 0.0f; ///< 今回の予備動作の全長。
    float attackHitFlashTimer_ = 0.0f;  ///< 判定発生直後の表示用。
    float attackAnimationTimer_ = 0.0f; ///< 攻撃モーション全体の残り時間。
    float downTimer_ = 0.0f; ///< ボスの大ダウン残り時間。
    float weakMarkTimer_ = 0.0f; ///< コイン弱点マークの残り時間。
    float downDuration_ = 0.0f; ///< 今回の大ダウンの全長。
    bool isAttackHitPending_ = false;
    bool isShotPending_ = false;
    bool isAttackStartPending_ = false;
    bool isDownRecoverPending_ = false;
    float strafeDirection_ = 1.0f;
    float strafeFlipTimer_ = 0.0f; ///< 横移動の反転を繰り返さないための間隔。

    float hitFlashTimer_ = 0.0f;
    float hitReactionTimer_ = 0.0f; ///< 被弾リアクションの残り時間。
    bool isHitTriggerPending_ = false; ///< 次の更新で被弾をアニメーターへ渡す。
    float deathTimer_ = 0.0f; ///< 死亡アニメーション表示の残り時間。
    float deathDuration_ = 0.0f; ///< 死亡アニメーション表示の全時間。
    bool isDefeatCounted_ = false;
    float weakGauge_ = 0.0f; ///< 0〜100。満タンでWEAK状態になる。
    bool isWeak_ = false;
    bool isAirborne_ = false;
    float verticalVelocity_ = 0.0f;
    VECTOR knockbackVelocity_ = VGet(0.0f, 0.0f, 0.0f); ///< 吹き飛び速度。
    // 攻撃の軌跡。描画時に記録するため mutable にする。
    mutable std::vector<AttackTrailSample> attackTrailSamples_;
    mutable float attackTrailClockSeconds_ = 0.0f; ///< 軌跡の経過時計。
    mutable bool wasAttackMotionPlaying_ = false;   ///< 攻撃開始の検出用。
    mutable int trailRightHandFrameIndex_ = -2;   ///< 右手ボーンの番号。
    mutable int trailLeftHandFrameIndex_ = -2;    ///< 左手ボーンの番号。
    mutable int trailRightFingerFrameIndex_ = -2; ///< 右手指ボーンの番号。
    mutable int trailLeftFingerFrameIndex_ = -2;  ///< 左手指ボーンの番号。
    mutable std::string trailHandSelection_; ///< 前回の手の選択。
    mutable int trailWeaponFrameIndex_ = -2;  ///< 武器フレームの番号。
    mutable int trailRightFootFrameIndex_ = -2; ///< 右足ボーンの番号。
    mutable int trailLeftFootFrameIndex_ = -2;  ///< 左足ボーンの番号。
    mutable int trailRightToeFrameIndex_ = -2;  ///< 右つま先の番号。
    mutable int trailLeftToeFrameIndex_ = -2;   ///< 左つま先の番号。
    mutable int trailFrameModelHandle_ = -1;  ///< フレーム番号の対象モデル。
    // 弾の発生位置を手ボーン基準にするときの手フレーム番号。
    mutable int shotRightHandFrameIndex_ = -2; ///< 右手ボーンの番号。
    mutable int shotLeftHandFrameIndex_ = -2;  ///< 左手ボーンの番号。
    mutable int shotFrameModelHandle_ = -1;    ///< フレーム番号の対象モデル。
};
