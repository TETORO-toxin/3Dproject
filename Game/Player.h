/// @file Player.h
/// @brief プレイヤーの移動・射撃・コイン反射・アニメーションを表す。

#pragma once

#include <array>
#include <memory>
#include <string>
#include <vector>

#include "AnimationAttach.h"
#include "Animator.h"
#include "DxLib.h"
#include "ModelBounds.h"
#include "SpringBone.h"

class AssetManager;
class AudioManager;
class CameraRig;
class EffectManager;
class Enemy;
class TuningConfig;
struct InputState;

/// @brief プレイヤーのアニメーション種別。
enum class PlayerAnimation {
    Idle,
    Move,
    Jump,
    Dodge,
    Aim,
    Shoot,
    CoinThrow,
    Reload,
    Dash,
    Count,
};

/// @brief アニメーションを適用する体の部位。
enum class AnimationLayer {
    Lower, ///< 下半身（移動・待機）。
    Upper, ///< 上半身（コインを構える動作）。
    Full,  ///< 全身。上半身レイヤーを解除してから再生する。
};

/// @brief プレイヤー1体。
/// @details 銃の通常射撃と、空中へ投げたコインを撃って跳弾させる
///          反射攻撃を持つ。近接攻撃は持たない。
///          ベースモデルとアニメーションモデルは AssetManager のキャッシュを
///          借りるため、本クラスでは解放しない。カメラと反射候補の敵も
///          借用ポインタであり、所有者より長生きしない前提で使う。
class Player {
public:
    /// @param assetManager モデルキャッシュの所有者。
    /// @param tuningConfig 外部設定。所有者はSceneManagerで、数値は実行中に更新される。
    Player(AssetManager& assetManager, const TuningConfig& tuningConfig);
    ~Player();

    Player(const Player&) = delete;
    Player& operator=(const Player&) = delete;

    /// @brief 戦闘開始時の状態へ戻す。モデルとアニメーションは再利用する。
    void ResetForBattle();

    /// @brief WIPEOUT演出用に構えを解除し、照準方向への追従を止める。
    /// @details 演出カメラが回り込んでも、プレイヤーの向きと上半身が
    ///          照準方向へ引かれないよう固定する。上半身ポーズ自体は
    ///          決めポーズとして残し、ねじり補正だけを止める。
    void ReleaseAimForWipeout();

    /// @brief WIPEOUT演出の固定を解き、通常の構え処理へ戻す。
    void EndWipeoutPose();

    /// @brief 移動・ジャンプ・ダッシュを更新する。
    /// @param deltaTime プレイヤー側の時間倍率を適用した経過秒。
    /// @param input このフレームの入力状態。
    void UpdateLogic(float deltaTime, const InputState& input);

    /// @brief 射撃、コイン投げ、反射判定、戦闘演出を更新する。
    /// @details コインは世界側のスローモーションとは別倍率で動くため、
    ///          ここには実時間の経過秒を渡し、内部で一度だけ倍率を適用する。
    /// @param rawDeltaTime 実時間の経過秒。
    /// @param input このフレームの入力状態。
    /// @param enemies 射撃と反射の対象になる敵一覧。
    /// @param preferredTarget ロックオン中の敵。反射候補として優先する。
    void UpdateCombat(float rawDeltaTime,
                      const InputState& input,
                      const std::vector<std::unique_ptr<Enemy>>& enemies,
                      Enemy* preferredTarget);

    /// @brief 敵弾のスナップショット1件。コイン連鎖での反射判定に使う。
    struct EnemyBulletSnapshot {
        int sourceIndex = -1; ///< SceneManager側の弾一覧での位置。
        VECTOR position = VGet(0.0f, 0.0f, 0.0f);
        float damage = 0.0f;
    };
    /// @brief コイン連鎖で反射した敵弾1件。SceneManagerが引き取る。
    struct ReflectedBullet {
        int sourceIndex = -1; ///< 元の敵弾を消すための位置。
        VECTOR position = VGet(0.0f, 0.0f, 0.0f);
        VECTOR velocity = VGet(0.0f, 0.0f, 0.0f);
        float damage = 0.0f;
    };
    /// @brief 現在の敵弾一覧を渡す。UpdateCombatの前に毎フレーム呼ぶ。
    void SetEnemyBulletSnapshot(
        const std::vector<EnemyBulletSnapshot>& bullets)
    {
        enemyBulletSnapshot_ = bullets;
    }
    /// @brief 反射した敵弾を取り出す。取り出すと空になる。
    std::vector<ReflectedBullet> ConsumeReflectedBullets()
    {
        std::vector<ReflectedBullet> reflected;
        reflected.swap(reflectedBullets_);
        return reflected;
    }

    /// @brief ダメージを受ける。無敵中や死亡時は無効。
    /// @return 実際にダメージを受けた場合はtrue。
    bool TakeDamage(float damage);

    /// @brief プレイヤーモデルを描画する。カメラが近すぎる場合はフェードする。
    /// @param isMonochrome WIPEOUT演出中など、白黒映画のようなモノクロで描くか。
    void Draw(bool isMonochrome = false) const;

    /// @brief 飛行中のコインと反射ガイドを描画する。
    void DrawCoins() const;
    /// @brief 空中コインの画面マーカー。画面外は端へ寄せて方向を示す。
    void DrawCoinMarkers() const;

    /// @brief 銃、弾道、マズルフラッシュ、破片、ダメージ表示を描画する。
    /// @param isMonochrome 銃モデルもプレイヤー側としてモノクロで描くか。
    void DrawCombatEffects(bool isMonochrome = false) const;

    /// @brief 移動方向の基準になるカメラを借用する。
    void SetCamera(CameraRig* camera) { camera_ = camera; }

    /// @brief 効果音の再生先を借用する。所有者はSceneManager。
    void SetAudioManager(AudioManager* audioManager) { audioManager_ = audioManager; }

    /// @brief Effekseerエフェクトの再生先を借用する。所有者はSceneManager。
    void SetEffectManager(EffectManager* effectManager)
    {
        effectManager_ = effectManager;
    }

    /// @brief プレビュー用にアニメーションを切り替える（0=Idle〜8=Dash）。
    void PreviewPlayAnimation(int animationIndex);

    /// @brief プレビュー用にアニメーションだけを進める。
    void UpdatePreviewAnimation(float deltaTime);

    /// @brief ブレンド確認用に2ステートを指定率で混ぜて表示する。
    /// @details エディタのスライダーで率を変えながら、遷移の途中の
    ///          ポーズをモデルで確認するためのもの。
    void SetAnimationBlendPreview(AnimatorState fromState,
                                  AnimatorState toState, float blendRate);

    /// @brief ブレンド確認を解除し、通常の遷移へ戻す。
    void ClearAnimationBlendPreview();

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
        bool isAiming = false;
        const char* upperStateName = "Aim";
        float aimBlend = 0.0f;
        float reticleSpreadDegrees = 0.0f;
        int magazineAmmo = 0;
        int magazineCapacity = 0;
        bool isReloading = false;
        bool isLooping = true;
        bool hasAnimation = false; ///< 現在ステートにアニメーションが付いているか。
        int matchedBoneCount = 0;  ///< 名前が一致した主要ボーン数。
        int totalBoneCount = 0;    ///< アニメーション側の主要ボーン数。
        bool isBoneMatchUsable = true; ///< ボーン名が合って動くか。
        bool isRootMotionEnabled = false; ///< 現在ステートで有効か。
        bool isRootMotionVertical = false; ///< 上下動も位置へ反映するか。
        float rootMotionScale = 1.0f;      ///< ルート移動量の倍率。
        VECTOR rootMotionDelta = VGet(0.0f, 0.0f, 0.0f); ///< 今フレーム分。
        VECTOR rootMotionTotal = VGet(0.0f, 0.0f, 0.0f); ///< ステート累計。
    };

    /// @brief 現在のアニメーター状態をプレビュー表示用に返す。
    AnimationPreviewInfo GetAnimationPreviewInfo() const;

    /// @brief プレビュー用に位置と向きを設定する。
    void SetPreviewPose(const VECTOR& position, float yawRadians)
    {
        position_ = position;
        currentYaw_ = yawRadians;
        targetYaw_ = yawRadians;
    }

    VECTOR GetPosition() const { return position_; }
    /// @brief 当たり判定カプセルの半径。モデル実寸から自動決定する。
    float GetCapsuleRadius() const;
    /// @brief 当たり判定カプセルの全高。モデル実寸から自動決定する。
    float GetCapsuleHeight() const;
    /// @brief 足元からモデル頭頂までの高さ。
    float GetModelTopOffset() const;
    float GetCurrentYaw() const { return currentYaw_; }
    float GetHitPoints() const { return hitPoints_; }
    float GetMaxHitPoints() const { return maxHitPoints_; }
    bool IsDead() const { return hitPoints_ <= 0.0f; }
    /// @brief HPを全回復する。チュートリアルの区切りで使う。
    void RestoreHitPoints() { hitPoints_ = maxHitPoints_; }
    /// @brief 所持コインを指定枚数だけ減らす。チュートリアルの準備用。
    void ConsumeCoins(int count)
    {
        availableCoinCount_ =
            availableCoinCount_ > count ? availableCoinCount_ - count : 0;
    }
    /// @brief ダッシュ中か。回避の無敵は無く、被弾無敵だけが残る。
    bool IsDashing() const { return isDashing_; }
    /// @brief ダッシュの入り具合（0〜1）。FOVとモーションブラーに使う。
    float GetDashBlend() const { return dashBlend_; }
    bool IsInvulnerable() const { return hurtInvulnerableTimer_ > 0.0f; }
    /// @brief 空中にコインがあるか。照準カメラと移動速度の判定に使う。
    bool HasCoinInAir() const;
    /// @brief 地面に置かれたコインがあるか。チュートリアルの案内切替に使う。
    bool HasPlacedCoin() const;
    /// @brief コインが空中にあるときに構えている間のスローモーション中か。
    bool IsCoinSlowMotionActive() const
    {
        return isAimHeld_ && HasCoinInAir();
    }
    /// @brief 命中時のヒットストップ中か。敵側の時間を止める判定に使う。
    bool IsHitStopActive() const { return hitStopTimer_ > 0.0f; }

    /// @brief 空中の全コインが頂点付近にあり、ジャスト判定になるか。
    bool IsJustWindow() const;

    /// @brief 直近に投げた飛行中コインの位置。無ければプレイヤー位置。
    VECTOR GetCoinPosition() const;
    /// @brief 空中の全コインの位置を書き出し、枚数を返す。
    /// @details デバッグ表示用。確保を増やさないよう呼び出し側の配列へ書く。
    int GetAirCoinPositions(VECTOR* positions, int maxCount) const;
    bool HasReflectCandidate() const;
    /// @brief 構えの入り具合（0=腰撃ち、1=肩越し構え）。
    float GetAimBlend() const { return aimBlend_; }
    bool IsAiming() const { return isAimHeld_; }
    /// @brief 現在のレティクル拡散（度）。実際の弾道にも反映する。
    float GetReticleSpreadDegrees() const { return reticleSpreadDegrees_; }
    int GetMagazineAmmo() const { return magazineAmmo_; }
    int GetMagazineCapacity() const;
    bool IsReloading() const { return reloadTimer_ > 0.0f; }
    float GetReloadRate() const;
    /// @brief レティクル中心が捉えている対象。
    enum class ReticleTarget { None, Enemy, Coin };
    ReticleTarget GetReticleTarget() const { return reticleTarget_; }
    /// @brief 肩越しカメラの注視アンカーと横オフセット。
    /// @details 頭・肩ボーンから身長と肩幅を推定し、モデルを
    ///          差し替えても構図が崩れないようにする。
    VECTOR GetAimAnchor() const;
    float GetAimSideOffset() const;
    VECTOR GetReflectCandidatePosition() const;
    bool IsJustFeedbackActive() const { return justFeedbackTimer_ > 0.0f; }
    int GetComboCount() const { return comboCount_; }
    /// @brief 短時間に続けて倒した数。2以上で連続撃破表示に使う。
    int GetKillChainCount() const { return killChainCount_; }
    /// @brief 連続撃破で得た追加スコアの累計。
    int GetKillChainBonusScore() const { return killChainBonusScore_; }
    /// @brief コインで倒して得た追加スコアの累計。
    int GetCoinKillBonusScore() const { return coinKillBonusScore_; }
    /// @brief コイン撃破の返し表示中か。直近の追加スコアも返す。
    bool IsCoinKillFeedbackActive(int& bonusScore) const
    {
        bonusScore = lastCoinKillBonusScore_;
        return coinKillFeedbackTimer_ > 0.0f;
    }
    /// @brief 反射した敵弾で敵を倒したことを記録する。
    /// @details 敵弾の更新はSceneManager側のため、撃破の返しだけを
    ///          ここへ集約し、連続撃破とコイン撃破ボーナスを数える。
    void RegisterReflectedBulletKill(const VECTOR& hitPosition);
    int GetMaxComboCount() const { return maxComboCount_; }
    int GetJustCount() const { return justCount_; }
    /// @brief 跳弾が敵へ当たった累計回数。チュートリアルの達成判定に使う。
    int GetRicochetHitCount() const { return ricochetHitCount_; }
    /// @brief ジャストのタイミングでコインを撃った累計回数（命中は問わない）。
    int GetJustShotCount() const { return justShotCount_; }
    /// @brief 置きコインが起爆した累計回数。チュートリアルの達成判定に使う。
    int GetPlacedCoinDetonationCount() const
    {
        return placedCoinDetonationCount_;
    }
    /// @brief 飛行中コインで敵弾を跳ね返した累計回数。チュートリアルの達成判定に使う。
    int GetBulletReflectCount() const { return bulletReflectCount_; }
    /// @brief 弱点狙いコインで弱点マークを付けた累計回数。チュートリアルの達成判定に使う。
    int GetWeakMarkCount() const { return weakMarkCount_; }
    /// @brief コインリロードをジャストで成功させた累計回数。チュートリアルの達成判定に使う。
    int GetCoinReloadSuccessCount() const
    {
        return coinReloadSuccessCount_;
    }

    /// @brief 現在所持しているコインの枚数。
    int GetAvailableCoinCount() const { return availableCoinCount_; }
    /// @brief コインストックの上限枚数。
    int GetMaxCoinCount() const;
    /// @brief ストックを指定枚数まで補充する（減らすことはしない）。
    void TopUpCoinsTo(int count);
    /// @brief 連打受付中で、まとめて投げる予定の枚数（0なら受付なし）。
    int GetPendingCoinThrowCount() const { return pendingCoinThrowCount_; }
    /// @brief 連打受付の残り時間の割合（1.0で受付直後、0.0で投げる瞬間）。
    float GetPendingCoinThrowTimeRate() const;
    /// @brief コイン専用アクティブリロードのバーが動いているか。
    bool IsCoinReloadActive() const { return isCoinReloadActive_; }
    /// @brief アクティブリロードのバー位置（0.0〜1.0）。
    float GetCoinReloadBarPosition() const { return coinReloadBarPosition_; }
    /// @brief アクティブリロードの結果表示中か。成功ならtrueを返す。
    bool IsCoinReloadResultActive(bool& isSuccess) const
    {
        isSuccess = coinReloadResultSuccess_;
        return coinReloadResultTimer_ > 0.0f;
    }
    /// @brief 次の1枚が自動回復するまでの進み具合（0.0〜1.0）。
    float GetCoinRechargeRate() const;
    /// @brief 空中コインの広がり（0.0〜1.0）。構えカメラの自動調整に使う。
    float GetCoinZoomRate() const;
    /// @brief スタイルポイント。時間経過で減っていく。
    float GetStylePoints() const { return stylePoints_; }
    float GetStyleScoreMultiplier() const;
    /// @brief 戦闘中に到達した最大スタイルポイント。
    float GetMaxStylePoints() const { return maxStylePoints_; }
    /// @brief スタイルポイントに応じたランク文字（D〜S）。
    const char* GetStyleRank() const;

private:
    /// @brief アニメーション1本分の読み込み結果。
    struct AnimationClip {
        int modelHandle = -1; ///< AssetManager所有。解放しない。
        float durationSeconds = 1.0f; ///< 見た目の再生速度に合わせた長さ。
        std::string path; ///< ログ表示用のアニメーションパス。
        AnimationBoneMatch boneMatch; ///< 本体とのボーン名照合結果。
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
        bool isBlendRateManual = false; ///< ブレンド確認中は率を固定する。
        float blendDurationSeconds = 0.139f; ///< 遷移ブレンド時間。
        float playbackSpeed = 1.0f;          ///< 現在の再生速度倍率。
        float previousPlaybackSpeed = 1.0f;  ///< 直前の再生速度倍率。
    };

    void LoadModelAndAnimations(AssetManager& assetManager);
    /// @brief 下半身アニメーションの単位違いを打ち消す描画倍率。
    /// @details 敵と同じく、装着前後で大きさが変わらないように
    ///          する。通常の組み合わせでは1。
    float AnimationScaleCorrection() const;
    void PlayAnimation(PlayerAnimation animation, bool isLooping,
                       AnimationLayer layer, float blendSeconds = 0.139f,
                       float playbackSpeed = 1.0f);
    void AttachAnimation(AnimationLayerState& layerState,
                         PlayerAnimation animation,
                         bool isLooping,
                         bool isUpperLayer,
                         float blendSeconds,
                         float playbackSpeed);
    /// @brief アニメーターを評価し、結果をレイヤーへ反映する。
    void UpdateAnimator(float deltaTime,
                        const AnimatorParameters& parameters);
    /// @brief 上半身アクションをアニメーター経由で再生する。
    /// @brief 未設定スロットを代用アニメーションへ写す（Dash→Move）。
    PlayerAnimation ResolvePlayableAnimation(
        PlayerAnimation animation) const;
    /// @brief 移動・ダッシュの再生速度を実速度へ合わせる倍率。
    float LocomotionPlaybackScale(AnimatorState state, float speed) const;
    void RequestUpperAction(AnimatorState state);
    void RequestAimAnimation();
    void StartReload();
    void CancelReload();
    void UpdateReticleTarget(
        const std::vector<std::unique_ptr<Enemy>>& enemies);
    void ClearUpperAnimation();
    /// @brief 上半身マスクの対象フレームと重み。
    struct UpperMaskFrame {
        int frameIndex = -1;
        float weight = 1.0f; ///< 胸で弱く、腕で最大になる段階的な重み。
        float twistShare = 0.0f; ///< 照準方向への上半身補正の分担率。
        bool isArmRoot = false; ///< 共通アームスペースを効かせる腕の付け根か。
    };
    /// @brief 上半身ポーズを胸から上のボーンだけへ重ねる。
    /// @details DxLibのアタッチブレンドは全身単位のため、上半身
    /// アニメーションは複製モデルで評価し、対象ボーンのローカル
    /// 行列だけを回転補間して本体へ写す。下半身は移動側のまま。
    void ApplyUpperBodyMask();
    /// @brief 上半身マスクで上書きしたフレームを元へ戻す。
    void ResetUpperBodyMask();
    void UpdateAnimation(float deltaTime);
    void UpdateAnimationLayer(AnimationLayerState& layerState, float deltaTime, bool isUpperLayer);
    /// @brief 飛行中のコイン1枚。
    struct Coin {
        /// @brief 残像1点分。位置と、その時点の回転を残す。
        struct TrailPoint {
            VECTOR position = VGet(0.0f, 0.0f, 0.0f);
            float flipAngle = 0.0f;
            float spinAngle = 0.0f;
        };

        bool isAlive = false;
        /// @brief 地面に落ちて置きコインになっているか。撃つと起爆する。
        bool isPlaced = false;
        /// @brief 構えながら投げた弱点狙いのコインか。
        /// @details 空中コイン（跳弾用）と違い、スローや連鎖の対象にしない。
        bool isWeakMarkThrow = false;
        float placedTimer = 0.0f; ///< 置きコインの残り秒数。
        /// @brief 誘爆が予約されているか。予約中は導火線のように明滅する。
        bool isDetonationPending = false;
        float detonationDelaySeconds = 0.0f; ///< 誘爆までの残り秒数。
        int detonationSource = 0; ///< 誘爆のきっかけ（DetonationSource）。
        int detonationChainDepth = 0; ///< 誘爆の連鎖段数。音程と演出に使う。
        int throwOrder = 0; ///< まとめて投げたときの順番（連鎖の順序）。
        VECTOR position = VGet(0.0f, 0.0f, 0.0f);
        VECTOR velocity = VGet(0.0f, 0.0f, 0.0f);
        Enemy* reflectCandidate = nullptr; ///< 借用。毎フレーム選び直す。
        VECTOR reflectCandidatePosition = VGet(0.0f, 0.0f, 0.0f);

        // 見た目用の状態。判定には使わない。
        float ageSeconds = 0.0f; ///< 投げてからの経過秒。発光の脈動に使う。
        float flipAngle = 0.0f;  ///< 投げた方向へ倒れ込む回転角（ラジアン）。
        float spinAngle = 0.0f;  ///< コイン面の中での模様の回転角（ラジアン）。
        /// @brief 回転軸。投げた瞬間の右方向を固定し、途中で軸をぶらさない。
        VECTOR spinAxis = VGet(1.0f, 0.0f, 0.0f);
        /// @brief 残像の履歴。固定長のリングバッファで、確保を増やさない。
        std::array<TrailPoint, 22> trailPoints{};
        int trailPointCount = 0;      ///< 有効な履歴の数。
        int nextTrailPointIndex = 0;  ///< 次に上書きする履歴の位置。
        float trailSampleTimer = 0.0f; ///< 次の履歴を残すまでの時間。
        float sparkTimer = 0.0f;       ///< 次の火花を出すまでの時間。
    };

    /// @brief 弾道トレーサー1本。
    struct Tracer {
        VECTOR from = VGet(0.0f, 0.0f, 0.0f);
        VECTOR to = VGet(0.0f, 0.0f, 0.0f);
        unsigned int color = 0;
        float timer = 0.0f;
        float duration = 0.1f;
        float width = 0.0f; ///< 0なら細線、正なら太い光の帯として描く。
        float delaySeconds = 0.0f; ///< 表示を始めるまでの待ち時間。
    };

    /// @brief 自前VFXの粒の種類。描画と物理を分ける。
    enum class ParticleKind {
        Spark,  ///< 火花。加算で小さく速い。
        Streak, ///< 伸びる火花。速度方向へ尾を引く帯で描く。
        Shard,  ///< 光る破片。回転する細長い菱形で描く。
        Smoke,  ///< 煙。半透明で膨らみながら漂う。
        Debris, ///< 破片。重力で落ちる暗い粒。
        Dust,   ///< 環境の塵。ゆっくり漂う淡い粒。
    };

    /// @brief 破片や光の粒1つ。
    struct Particle {
        VECTOR position = VGet(0.0f, 0.0f, 0.0f);
        VECTOR velocity = VGet(0.0f, 0.0f, 0.0f);
        unsigned int color = 0;
        float timer = 0.0f;
        float duration = 0.4f;
        float size = 0.06f;
        float seed = 0.0f; ///< 破片の回転など、見た目のばらつき用。
        ParticleKind kind = ParticleKind::Spark;
    };

    /// @brief 衝撃波リング1つ。コイン連鎖と撃破で広がる。
    struct ShockwaveRing {
        VECTOR position = VGet(0.0f, 0.0f, 0.0f);
        unsigned int color = 0;
        float timer = 0.0f;
        float duration = 0.35f;
        float maxRadius = 1.6f;
        float delaySeconds = 0.0f; ///< 二重リングの後発分を遅らせる。
        float thickness = 0.07f;   ///< 輪の帯の太さ（m）。
        bool isFacingCamera = false; ///< 水平ではなくカメラへ向けて広がるか。
    };

    /// @brief 命中点の閃光1つ。中心の光と放射状の棘で一瞬だけ弾ける。
    /// @details 長く残すと敵とコインを隠すため、寿命は短く保つ。
    struct HitFlash {
        VECTOR position = VGet(0.0f, 0.0f, 0.0f);
        unsigned int color = 0;
        float timer = 0.0f;
        float duration = 0.12f;
        float radius = 0.6f;
        float seed = 0.0f; ///< 棘の向きを決める種。
        int spikeCount = 6;
        float delaySeconds = 0.0f; ///< 表示を始めるまでの待ち時間。
    };

    /// @brief 敵の頭上へ出すダメージ表示1つ。
    struct DamageNumber {
        VECTOR position = VGet(0.0f, 0.0f, 0.0f);
        int value = 0;
        float timer = 0.0f;
        bool isJust = false;
        bool isKill = false;
    };

    void ClearCoins();
    /// @brief 連打で数えた枚数をまとめて投げる。
    void ThrowCoins(int count);
    /// @brief 長押しで足元前方へ置きコインを1枚置く。
    void PlaceCoin();
    /// @brief 構えながらレティクルが指す点へ弱点狙いのコインを1枚投げる。
    /// @param enemies レティクルのレイが当たる敵の判定に使う敵一覧。
    void ThrowWeakMarkCoin(
        const std::vector<std::unique_ptr<Enemy>>& enemies);
    /// @brief 空きコイン枠を1つ確保する。埋まっていれば古い置きコインを空ける。
    Coin* AcquireCoinSlot();
    /// @brief コイン専用アクティブリロードを開始／判定する。
    void ToggleCoinReload();
    /// @brief アクティブリロードを終了し、成否に応じてストックを回復する。
    void FinishCoinReload(bool isSuccess);
    void Shoot(const std::vector<std::unique_ptr<Enemy>>& enemies,
               Enemy* preferredTarget);
    void ApplyShotHit(Enemy& enemy, const VECTOR& hitPosition, float damage,
                      float weakGain, bool isReflect, bool isJust,
                      bool isCoinArea = false, bool isCoinAssisted = false);
    /// @brief 撃破を数え、コイン撃破なら返し（スコア・回復・表示）を付ける。
    void OnEnemyKilled(bool isCoinKill, const VECTOR& hitPosition);
    /// @brief 連鎖後に砕けるコイン1枚分の予約。
    struct CoinShatter {
        bool isPending = false;
        VECTOR position = VGet(0.0f, 0.0f, 0.0f);
        float delaySeconds = 0.0f;
        bool isJust = false;
    };
    /// @brief 砕けたコインの破片を真下へ扇状に降らせ、範囲内の敵へ当てる。
    void ReleaseCoinShards(const VECTOR& coinPosition, bool isJust,
                           const std::vector<std::unique_ptr<Enemy>>& enemies);
    /// @brief 置きコイン起爆のきっかけ。演出とSEの出し分けに使う。
    enum class DetonationSource {
        Shot,      ///< 銃撃で直接起爆した。
        Shard,     ///< 跳弾コインの破片が当たって誘爆した。
        Explosion, ///< 隣の置きコインの爆発で誘爆した。
    };
    /// @brief 置きコインを起爆し、範囲内の敵へダメージを与える。
    /// @details 起爆範囲の円が重なる他の置きコインは、少し時間差で
    ///          誘爆するよう予約する。予約済み・起爆済みは対象にしない
    ///          ため、誘爆が無限に連鎖することはない。
    void DetonatePlacedCoin(const VECTOR& coinPosition,
                            const std::vector<std::unique_ptr<Enemy>>& enemies,
                            DetonationSource source = DetonationSource::Shot,
                            int chainDepth = 0);
    /// @brief 置きコイン1枚の誘爆を予約する。既に予約済みなら何もしない。
    void SchedulePlacedCoinDetonation(Coin& coin, DetonationSource source,
                                      float delaySeconds, int chainDepth);
    /// @brief 中心から届く範囲の置きコインを、近い順に時間差で誘爆させる。
    /// @param reachRadius 中心から置きコイン中心までの誘爆距離（m）。
    void TriggerPlacedCoinChain(const VECTOR& center, float reachRadius,
                                DetonationSource source, int chainDepth);
    void AddStylePoints(float points);
    void SpawnParticles(const VECTOR& position, unsigned int color, int count,
                        float speed, float size,
                        ParticleKind kind = ParticleKind::Spark);
    /// @brief VFX量設定を掛けた個数で粒を出す。0なら出さない。
    void SpawnVfxParticles(const VECTOR& position, unsigned int color,
                           int count, float speed, float size,
                           ParticleKind kind);
    /// @brief 向きを持った火花・破片を出す。命中方向へ散らすときに使う。
    /// @param direction 散らす中心方向（正規化しなくてよい）。
    /// @param spreadRate 0で一直線、1でほぼ全方向へ散る。
    void SpawnDirectedParticles(const VECTOR& position, unsigned int color,
                                int count, float speed, float size,
                                ParticleKind kind, const VECTOR& direction,
                                float spreadRate);
    void SpawnShockwave(const VECTOR& position, unsigned int color,
                        float maxRadius, float duration,
                        float delaySeconds = 0.0f, float thickness = 0.07f,
                        bool isFacingCamera = false);
    /// @brief 命中点へ短い閃光を出す。VFX量が0なら出さない。
    void SpawnHitFlash(const VECTOR& position, unsigned int color,
                       float radius, float duration, int spikeCount = 6,
                       float delaySeconds = 0.0f);
    float GetVfxAmount() const;
    void AddTracer(const VECTOR& from, const VECTOR& to, unsigned int color,
                   float duration, float width = 0.0f,
                   float delaySeconds = 0.0f);
    VECTOR GetMuzzlePosition() const;
    VECTOR GetCameraForwardXZ() const;
    /// @brief 銃の原点と軸。右手ボーンがあれば手へ追従する。
    struct GunTransform {
        VECTOR origin = VGet(0.0f, 0.0f, 0.0f); ///< グリップ基準点。
        VECTOR right = VGet(1.0f, 0.0f, 0.0f);
        VECTOR up = VGet(0.0f, 1.0f, 0.0f);
        VECTOR forward = VGet(0.0f, 0.0f, 1.0f); ///< 銃口・照準方向。
        // モデル各軸がワールドで向く方向。銃口軸補正済み。
        VECTOR modelAxisX = VGet(1.0f, 0.0f, 0.0f);
        VECTOR modelAxisY = VGet(0.0f, 1.0f, 0.0f);
        VECTOR modelAxisZ = VGet(0.0f, 0.0f, 1.0f);
        VECTOR modelAnchor = VGet(0.0f, 0.0f, 0.0f); ///< モデル空間のグリップ点。
        float scale = 1.0f;              ///< 実際に使う表示スケール。
        float muzzleForwardDistance = 0.18f; ///< 基準点から銃口までの前距離。
        float muzzleUpDistance = 0.03f;      ///< 基準点から銃口までの上距離。
        bool hasHand = false;
    };
    GunTransform GetGunTransform() const;
    VECTOR GetModelDrawPosition() const;
    int FindHandFrame(bool isRightHand) const;
    bool GetHandTransform(bool isRightHand, VECTOR& position,
                          VECTOR& right, VECTOR& up, VECTOR& forward) const;
    float EstimateModelHeight() const;

    const TuningConfig* tuningConfig_ = nullptr; ///< 借用。所有者はSceneManager。
    CameraRig* camera_ = nullptr; ///< 借用。所有者はSceneManager。
    AudioManager* audioManager_ = nullptr; ///< 借用。所有者はSceneManager。
    EffectManager* effectManager_ = nullptr; ///< 借用。所有者はSceneManager。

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
    bool isDashing_ = false;
    float dashBlend_ = 0.0f;
    float hurtInvulnerableTimer_ = 0.0f;

    int baseModelHandle_ = -1; ///< AssetManager所有。解放しない。
    int upperPoseModelHandle_ = -1; ///< 上半身ポーズ評価用の複製。所有する。
    ModelBounds::Bounds modelBounds_; ///< 実寸計測の結果。
    SpringBoneSystem springBones_; ///< 髪やスカート等の揺れもの。
    int gunModelHandle_ = -1; ///< AssetManager所有。空設定や失敗時は-1。
    ModelBounds::Bounds gunBounds_; ///< 銃モデルの実寸計測の結果。
    mutable int rightHandFrameIndex_ = -2; ///< -2は未探索、-1は見つからない。
    mutable int leftHandFrameIndex_ = -2;
    mutable int rightFingerFrameIndex_ = -2; ///< 指先方向の基準にする指ボーン。
    mutable int headFrameIndex_ = -2;
    mutable int rightShoulderFrameIndex_ = -2;
    mutable std::string cachedHandBoneName_;
    std::array<AnimationClip, static_cast<size_t>(PlayerAnimation::Count)> animationClips_{};
    AnimationLayerState lowerAnimation_;
    AnimationLayerState upperAnimation_;
    std::vector<UpperMaskFrame> upperMaskFrames_; ///< 上半身マスク対象。
    bool isUpperMaskBuilt_ = false;
    bool isUpperMaskApplied_ = false;
    float upperWeight_ = 0.0f;       ///< 上半身ポーズの現在の重み。
    float upperWeightTarget_ = 0.0f; ///< フェードの到達目標。
    float upperFadeSeconds_ = 0.14f; ///< 上半身の入り／抜け時間。
    bool isUpperPreviewManual_ = false; ///< ブレンド確認で重みを固定中か。
    float upperPreviewWeight_ = 0.0f;   ///< ブレンド確認の固定重み。
    float shootArmWeight_ = 0.0f; ///< 射撃用腕補正への移行割合。跳ね防止に平滑化する。
    BehaviorTreeAnimator animator_; ///< ステート選択はツリー評価に任せる。
    AnimatorParameters lastAnimatorParameters_{}; ///< プレビュー表示用。
    AnimatorState previousAnimatorState_ = AnimatorState::Idle;
    VECTOR rootMotionCorrection_ = VGet(0.0f, 0.0f, 0.0f); ///< 腰移動の補正量。
    RootMotionTracker rootMotionTracker_; ///< ルート移動量の差分抽出。
    bool isRootMotionEnabled_ = false;   ///< 現在ステートの設定。
    bool isRootMotionVertical_ = false;
    float rootMotionScale_ = 1.0f;

    std::array<Coin, 5> coins_{};
    std::array<CoinShatter, 5> coinShatters_{}; ///< 連鎖後の破片の予約。
    int availableCoinCount_ = 5;
    float coinThrowCooldownTimer_ = 0.0f;
    int pendingCoinThrowCount_ = 0;   ///< 連打受付中の予定枚数。
    int nextCoinThrowOrder_ = 0;      ///< 連鎖順序を決める通し番号。
    float pendingCoinThrowTimer_ = 0.0f; ///< 受付終了までの残り秒。
    float coinThrowHoldSeconds_ = 0.0f;  ///< コイン投げを押し続けている秒数。
    bool isCoinReloadActive_ = false;
    float coinReloadBarPosition_ = 0.0f; ///< 往復バーの位置（0.0〜1.0）。
    float coinReloadBarDirection_ = 1.0f;
    int coinReloadTripCount_ = 0; ///< バーが端まで進んだ回数。
    float coinReloadResultTimer_ = 0.0f;
    float coinAutoRecoveryTimer_ = 0.0f; ///< 次の1枚までの残り秒。
    bool coinReloadResultSuccess_ = false;
    int omenSoundCount_ = 0;      ///< 予兆音を鳴らす総数（投げた枚数）。
    int omenSoundPlayedCount_ = 0;
    float omenSoundTimer_ = 0.0f; ///< 次の予兆音までの残り秒。
    float omenSoundInterval_ = 0.0f;
    std::vector<EnemyBulletSnapshot> enemyBulletSnapshot_; ///< 敵弾の写し。
    std::vector<ReflectedBullet> reflectedBullets_; ///< 反射済み敵弾。
    float shootCooldownTimer_ = 0.0f;
    float shootBufferTimer_ = 0.0f; ///< 押し直しを射撃間隔まで保持する先行入力。
    bool isAimHeld_ = false;
    bool wasAimHeld_ = false;
    float aimBlend_ = 0.0f;
    bool isAimDirectionFrozen_ = false; ///< WIPEOUT演出中は照準追従を止める。
    float reticleSpreadDegrees_ = 3.2f;
    ReticleTarget reticleTarget_ = ReticleTarget::None;
    int magazineAmmo_ = 6;
    float reloadTimer_ = 0.0f;
    float reloadDurationSeconds_ = 1.35f;
    float shootActionTimer_ = 0.0f;
    float coinThrowActionTimer_ = 0.0f;
    unsigned int spreadRandomSeed_ = 2463534242u;
    float muzzleFlashTimer_ = 0.0f;
    float hitStopTimer_ = 0.0f;
    float justFeedbackTimer_ = 0.0f;

    std::array<Tracer, 24> tracers_{};
    size_t nextTracerIndex_ = 0;
    std::array<Particle, 448> particles_{};
    size_t nextParticleIndex_ = 0;
    std::array<ShockwaveRing, 20> shockwaves_{};
    size_t nextShockwaveIndex_ = 0;
    std::array<HitFlash, 20> hitFlashes_{};
    size_t nextHitFlashIndex_ = 0;
    float ambientDustTimer_ = 0.0f; ///< 環境の塵を出す間隔。
    std::array<DamageNumber, 16> damageNumbers_{};
    size_t nextDamageNumberIndex_ = 0;

    int comboCount_ = 0;
    int maxComboCount_ = 0;
    int justCount_ = 0;
    int ricochetHitCount_ = 0; ///< 跳弾が敵へ当たった累計回数。
    int justShotCount_ = 0;    ///< ジャストでコインを撃った累計回数。
    int placedCoinDetonationCount_ = 0; ///< 置きコイン起爆の累計回数。
    int bulletReflectCount_ = 0;        ///< 敵弾を跳ね返した累計回数。
    int weakMarkCount_ = 0;             ///< 弱点マークを付けた累計回数。
    int coinReloadSuccessCount_ = 0;    ///< コインリロード成功の累計回数。
    float comboTimer_ = 0.0f;
    int killChainCount_ = 0;      ///< 連続撃破の現在の数。
    float killChainTimer_ = 0.0f; ///< 連続撃破の受付残り時間。
    int killChainBonusScore_ = 0; ///< 連続撃破の追加スコア累計。
    int coinKillBonusScore_ = 0;  ///< コイン撃破の追加スコア累計。
    int lastCoinKillBonusScore_ = 0; ///< 直近のコイン撃破の追加スコア。
    float coinKillFeedbackTimer_ = 0.0f; ///< コイン撃破表示の残り時間。
    float stylePoints_ = 0.0f;
    float maxStylePoints_ = 0.0f;
    float styleDecayTimer_ = 0.0f;
};
