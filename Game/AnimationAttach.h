/// @file AnimationAttach.h
/// @brief アニメーションのボーン照合とルート移動の正規化。

#pragma once

#include <string>
#include <vector>

#include "DxLib.h"

/// @brief 腕フレームの対応付け（正規化した名前で結んだ組）。
/// @details 名前照合アタッチでも番号順アタッチでも腕だけ駆動
///          されないクリップでは、この対応表でアニメーション側の
///          腕フレーム行列を本体側へ直接写して腕を動かす。
struct ArmFrameMapping {
    int baseFrameIndex = -1;      ///< 本体側の腕フレーム番号。
    int animationFrameIndex = -1; ///< アニメーション側の腕フレーム番号。
    MATRIX baseRestLocalMatrix{}; ///< 本体側の静止ローカル行列。
};

/// @brief 本体モデルとアニメーションモデルのボーン名照合結果。
struct AnimationBoneMatch {
    int matchedCount = 0; ///< 名前が一致した主要ボーン数。
    int totalCount = 0;   ///< アニメーション側で見つかった主要ボーン数。
    /// @brief 動きとして使えるか。
    /// @details 主要ボーンが十分見つかり、半数未満しか一致しない場合は
    ///          別リグのアニメーションとみなして使わない。既知の名前が
    ///          見つからないモデルは判定できないため、従来どおり使う。
    bool isUsable = true;
    int baseFrameCount = 0;      ///< 本体モデルのフレーム数。
    int animationFrameCount = 0; ///< アニメーション側のフレーム数。
    /// @brief 正規化した関節分類での一致数／対象数。
    /// @details 大容量モデルではリグ名の表記（CC_Base、Bip001、
    ///          DEF-等）が候補名と合わず、完全一致の照合だけでは
    ///          半数未満になって検証前に無効化されることがある。
    ///          接頭辞や区切りを除いた関節分類でも数え、ログで
    ///          完全一致との差を追えるようにする。
    int normalizedMatchedCount = 0;
    int normalizedTotalCount = 0;
    bool isLowNameMatch = false; ///< 完全一致が半数未満か。
    int baseHipsFrameIndex = -1; ///< 本体側の腰フレーム番号。
    VECTOR baseHipsRestPosition = VGet(0.0f, 0.0f, 0.0f); ///< 本体の腰の静止位置。
    float hipsHeightRatio = 1.0f; ///< 本体の腰高さ／アニメーションの腰高さ。
    /// @brief アニメーション装着時の描画スケール補正。
    /// @details アニメーション側スケルトンの単位（cmとm、ルート
    ///          フレームに焼き込まれたスケール等）が本体モデルと
    ///          大きく違う場合、アタッチしただけで見た目の大きさが
    ///          変わってしまう。その分を打ち消し、装着前と同じ大きさ
    ///          で描くための倍率。通常の体格差の範囲では1のまま。
    float animationScaleCorrection = 1.0f;
    /// @brief 単位比の測定に使えた骨の区間数。
    /// @details 0の場合は測定できず補正していない。debug_log.txtで
    ///          種類・スロットごとに追えるよう、測定値も残す。
    int measuredSegmentCount = 0;
    float baseSkeletonSize = 0.0f;      ///< 本体側の骨区間の中央値。
    float animationSkeletonSize = 0.0f; ///< アニメーション側の骨区間の中央値。
    float skeletonSizeRatio = 1.0f;     ///< 本体／アニメーションの大きさ比。
    VECTOR animationHipsRestPosition =
        VGet(0.0f, 0.0f, 0.0f); ///< アニメーション側の腰の静止位置。
    /// @brief 装着後の姿勢検証（ValidateAnimationPose）で測れたか。
    /// @details ボーン名が合っていても、ルートフレームの単位や
    ///          位置の取り違いで装着した瞬間にモデルが遠方・地下・
    ///          極小へ飛んで見えなくなることがある。読み込み時に
    ///          一時アタッチして実測し、異常なら isUsable を落として
    ///          静止ポーズ（Tポーズ）表示へ倒す。
    bool isPoseChecked = false;
    bool isPoseValid = true; ///< 装着後の姿勢が正常範囲か。
    VECTOR restHipsModelPosition =
        VGet(0.0f, 0.0f, 0.0f); ///< 静止ポーズの腰位置（モデル空間）。
    VECTOR attachedHipsModelPosition =
        VGet(0.0f, 0.0f, 0.0f); ///< 装着後の腰位置（モデル空間）。
    float restBoneSpread = 0.0f;     ///< 静止ポーズの骨の広がり。
    float attachedBoneSpread = 0.0f; ///< 装着後の骨の広がり。
    float boneSpreadRatio = 1.0f;    ///< 補正込みの装着後／静止の広がり比。
    float hipsOffsetRate = 0.0f;     ///< 腰のずれ／静止の広がり。
    float frameScaleRatio = 1.0f;    ///< 補正込みの骨行列スケール比。
    /// @brief 装着で骨が実際に拡大した倍率（補正なしの広がり比）。
    /// @details 骨区間の単位比が100倍でも、装着後の広がりが静止
    ///          ポーズと同じクリップがある（大型Idle）。その場合は
    ///          単位補正を掛けると逆に極小化するため、補正の要否は
    ///          この実測値で決める。見た目の身長計算にも使う。
    float attachedBoneExpansion = 1.0f;
    bool isExpansionMeasured = false; ///< 拡大倍率を実測できたか。
    /// @brief 検証した各時刻の補正なし広がり比（開始・中間）。
    /// @details 開始時刻だけ静止ポーズと同一で中間時刻に拡大する
    ///          クリップでは、開始側の値だけで補正要否を決めると
    ///          誤判定する。debug_log.txtで両時刻を追えるよう残す。
    float rawSpreadRatioAtStart = 1.0f;
    float rawSpreadRatioAtMiddle = 1.0f;
    float rawFrameScaleRatioAtStart = 1.0f;
    float rawFrameScaleRatioAtMiddle = 1.0f;
    /// @brief 再生時に名前照合でアタッチするか。
    /// @details フレーム名の接頭辞などが本体とアニメーションで
    ///          違うと、名前照合アタッチは成功しても骨が一切
    ///          駆動されず静止ポーズのままになる。検証でその
    ///          状態を検出したら、フレーム番号順アタッチで
    ///          姿勢が付くことを確認したうえで false に切り替える。
    bool attachWithNameCheck = true;
    float animationTotalTime = 0.0f; ///< クリップ総時間（検証時実測）。
    int animationCount = 0;          ///< アニメーション数。
    /// @brief 検証時刻での骨位置の最大変化量／静止の広がり。
    /// @details 0に近い場合はアタッチしても姿勢が変化していない。
    float poseChangeRate = 0.0f;
    bool isPoseStatic = false; ///< 検証時刻で姿勢が変化しないか。
    std::string baseHipsFrameName;      ///< 本体側の腰フレーム名。
    std::string animationHipsFrameName; ///< アニメーション側の腰フレーム名。
    /// @brief 上腕・前腕の向きの最大変化量（度）。
    /// @details 体が動いても腕がTポーズのままのクリップを検出する。
    ///          位置の変化量では胸の動きに引っ張られて見落とすため、
    ///          骨の向きの角度で測る。
    float armAngleChangeDegrees = 0.0f;
    /// @brief 腕フレームを対応表で直接駆動する必要があるか。
    bool needsArmDrive = false;
    std::vector<ArmFrameMapping> armFrameMappings; ///< 腕の対応表。
    /// @brief 対応が付かなかった腕まわりフレーム名（ログ用）。
    std::string unmatchedBaseArmFrames;
    std::string unmatchedAnimationArmFrames;
};

/// @brief ボーン名を照合し、腰の高さ比を求める。
/// @param baseModelHandle 本体モデルのハンドル。
/// @param animationModelHandle アニメーションモデルのハンドル。
AnimationBoneMatch EvaluateAnimationBoneMatch(int baseModelHandle,
                                              int animationModelHandle);

/// @brief アニメーションを一時アタッチし、装着後の姿勢を検証する。
/// @details 装着前（静止ポーズ）と装着後（開始時刻と中間時刻）で
///          腰位置・骨の広がり・骨行列のスケールを比べ、遠方・
///          地下・極小・巨大・NaNへ飛ぶ場合は match.isUsable を
///          false にして静止ポーズ表示へ倒す。見えなくなるより
///          Tポーズで見える方がよいため。測定できないモデル
///          （主要関節が少ない等）は従来どおり使う。
/// @param baseModelHandle 本体モデルのハンドル（検証後に外す）。
/// @param animationModelHandle アニメーションモデルのハンドル。
/// @param nameCheck アタッチ時の名前照合（再生時と同じ値）。
/// @param match 照合結果。検証結果を書き込む。
/// @return 姿勢が正常範囲なら true。
bool ValidateAnimationPose(int baseModelHandle,
                           int animationModelHandle, bool nameCheck,
                           AnimationBoneMatch& match);

/// @brief 対応表で腕フレームを直接駆動する。
/// @details アニメーション側モデルに自身のモーションを付けて
///          再生時刻の腕行列を読み、本体側の対応フレームへ
///          ユーザーローカル行列として写す。平行移動は本体の
///          静止位置を保ち、回転だけを写すため単位違いで腕が
///          飛ばない。needsArmDrive のクリップでのみ呼ぶ。
void ApplyArmFrameDrive(int baseModelHandle, int animationModelHandle,
                        const AnimationBoneMatch& match,
                        float animationTime, float blendRate);

/// @brief 腕フレームの直接駆動を解除し、通常のアタッチへ戻す。
void ResetArmFrameDrive(int baseModelHandle,
                        const AnimationBoneMatch& match);

/// @brief ブレンド中の描画スケール補正を求める。
/// @details 骨の平行移動はブレンド率で線形に混ざるため、混ざった
///          スケルトンの大きさは補正の逆数を線形に混ぜたものになる。
///          補正そのものを幾何補間すると、単位違いの大きい遷移
///          （例: 補正1から101）で途中だけ数倍に膨らんで見えなく
///          なる。逆数を混ぜてから戻すことで、遷移の途中でも
///          大きさが一定に保たれる。
/// @param previousCorrection 遷移元アニメーションの補正。
/// @param currentCorrection 遷移先アニメーションの補正。
/// @param easedBlendRate 姿勢ブレンドと同じ滑らかさの遷移率
///                       （0で遷移元、1で遷移先）。
/// @brief アニメーション単位補正を安全な値へ整える。
/// @details 0・負数・NaN・無限大は「補正なし」の1として扱う。
///          異常値を下限へ丸めると描画倍率が極小化してモデルが
///          見えなくなるため、異常時は従来表示（補正なし）へ倒す。
float SanitizeAnimationScaleCorrection(float correction);

float BlendAnimationScaleCorrection(float previousCorrection,
                                    float currentCorrection,
                                    float easedBlendRate);

/// @brief ルート／腰の移動を打ち消す描画位置の補正量を求める。
/// @details 水平移動は描画から全て差し引く。その場再生ではそのまま
///          足元が固定され、ルートモーション有効時は差し引いた分を
///          RootMotionTracker が位置へ加算するため二重に動かない。
///          上下動は腰高さ比で正規化した分だけ見た目に残すが、
///          垂直ルートモーション有効時は水平と同じく全て差し引く。
///          単位違い（cmとm等）で腰が大きくずれている場合も、
///          足が地面から離れないようにする。
/// @param baseModelHandle 本体モデルのハンドル。
/// @param match アタッチ時に求めた照合結果。
/// @param modelScale 描画時のモデルスケール。
/// @param modelYawRadians 描画時のモデルヨー角（ラジアン）。
/// @param isVerticalRootMotion 上下動も位置へ反映するか。
/// @return ワールド座標での補正量。補正不要ならゼロベクトル。
VECTOR CalculateRootMotionCorrection(int baseModelHandle,
                                     const AnimationBoneMatch& match,
                                     float modelScale,
                                     float modelYawRadians,
                                     bool isVerticalRootMotion = false,
                                     float modelPitchRadians = 0.0f,
                                     float modelRollRadians = 0.0f);

/// @brief 腰の静止位置からのずれをワールド座標で求める。
/// @details 水平成分はモデルヨーで回し、上下成分は腰高さ比で
///          正規化する。ルートモーションの差分抽出に使う。
/// @return ずれ量。腰が見つからなければゼロベクトル。
VECTOR CalculateRootMotionRawDeviation(int baseModelHandle,
                                       const AnimationBoneMatch& match,
                                       float modelScale,
                                       float modelYawRadians,
                                       float modelPitchRadians = 0.0f,
                                       float modelRollRadians = 0.0f);

/// @brief ルートモーションの移動量をフレーム差分として取り出す。
/// @details ループの巻き戻しでは開始位置へ戻る跳びを差し引き、
///          ステート遷移・ブレンド中・無効時は差分を出さずに
///          基準だけ更新するため、移動量が飛ばない。一時停止中は
///          再生時刻が進まず差分もゼロになる。毎フレームの確保は無い。
class RootMotionTracker {
public:
    /// @brief 基準を捨てる。ステート遷移・アタッチし直しで呼ぶ。
    void Reset();

    /// @brief 今フレームのルート移動量を求める。
    /// @param rawDeviation CalculateRootMotionRawDeviation の結果。
    /// @param clipTimeSeconds 現在クリップの再生時刻。
    /// @param isLooping ループ再生か。
    /// @param blendRate 遷移ブレンド率（1で遷移完了）。
    /// @param isEnabled ルートモーション有効か。
    /// @param isVerticalEnabled 上下動も位置へ反映するか。
    /// @param scale 移動量の倍率。
    /// @return 位置へ加算する移動量（ワールド座標）。
    VECTOR Update(const VECTOR& rawDeviation, float clipTimeSeconds,
                  bool isLooping, float blendRate, bool isEnabled,
                  bool isVerticalEnabled, float scale);

    VECTOR GetLastDelta() const { return lastDelta_; }
    VECTOR GetTotalDelta() const { return totalDelta_; }
    bool IsEnabled() const { return isEnabled_; }

private:
    bool hasPrevious_ = false;
    VECTOR previousRaw_ = VGet(0.0f, 0.0f, 0.0f);
    VECTOR loopStartRaw_ = VGet(0.0f, 0.0f, 0.0f);
    VECTOR lastRawDelta_ = VGet(0.0f, 0.0f, 0.0f); ///< 巻き戻し推定用。
    float previousClipTimeSeconds_ = 0.0f;
    VECTOR lastDelta_ = VGet(0.0f, 0.0f, 0.0f);
    VECTOR totalDelta_ = VGet(0.0f, 0.0f, 0.0f);
    bool isEnabled_ = false;
};

/// @brief 補正量を滑らかに追従させる。震えを防ぐため急変させない。
/// @param current 現在の補正量。
/// @param target 目標の補正量。
/// @param deltaTime 経過秒。
VECTOR SmoothRootMotionCorrection(const VECTOR& current,
                                  const VECTOR& target,
                                  float deltaTime);
