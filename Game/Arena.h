/// @file Arena.h
/// @brief 非常灯と工業設備のアリーナ造形と簡易衝突。

#pragma once

#include "DxLib.h"

class TuningConfig;

/// @brief アリーナの描画と、柱・遮蔽物・境界壁との衝突判定。
/// @details モデルファイルを使わず、生成テクスチャ・頂点色と加算ポリゴンで
///          煤けた空・ビル群・非常灯の反射・配管や格子まで含めた
///          工業施設の景観を構成する。
///          中央と外周の動線、スロープ入口まわりは広く開け、柱・
///          遮蔽物・コンテナは壁際と外周へ寄せることで、高速戦闘の
///          見通しと移動の自由を残す。
namespace Arena {

/// @brief 本編アリーナの半分の大きさ（m）。境界壁はこの位置に立つ。
inline constexpr float kHalfSize = 34.0f;

/// @brief 現在使うステージ配置。
enum class StageLayout {
    MainArena,    ///< 本編アリーナ。タイトル背景もこちらを使う。
    TutorialYard, ///< チュートリアル専用の平坦で広い練習場。
};

/// @brief 外部設定を借用する。配置と色は設定変更に追従する。
void SetTuningConfig(const TuningConfig* tuningConfig);

/// @brief ステージ配置を切り替える。
/// @details 描画だけでなく、地面高さ・衝突・射線・カメラ判定・
///          通行可否も同じ配置を見る。タイトルへ戻るときと本編開始時は
///          MainArenaへ戻し、チュートリアル開始時だけTutorialYardにする。
void SetStageLayout(StageLayout layout);

/// @brief 現在のステージ配置。
StageLayout GetStageLayout();

/// @brief 現在の境界壁までの半分の大きさ（m）。
/// @details 本編はkHalfSize、チュートリアル練習場は設定値。
///          出現位置や置きコインの収め先は、固定値ではなくこちらを使う。
float ActiveHalfSize();

/// @brief 足元の材質。足音振動などの演出判定に使う。
enum class GroundMaterial {
    Concrete,   ///< コンクリート。
    MetalPlate, ///< 金属床（鋼板）。
    DarkMetal,  ///< 中央基壇の暗い金属。
    RustMetal,  ///< 錆びた金属（西ドック）。
    Grate,      ///< グレーチング（格子）。
    Slope,      ///< スロープ。
};

/// @brief 指定位置の地面高さを返す。台・スロープ・通路の高さを含む。
float GroundHeight(float x, float z);

/// @brief 足元の材質を返す。描画の床材質の区画と対応する。
/// @param referenceY 現在の足元高さ。下を通れるデッキの上下を見分ける。
GroundMaterial GroundMaterialAt(float x, float z, float referenceY);

/// @brief 現在の高さを基準に、足場になる地面高さを返す。
/// @details 下を通れるデッキは、その上か近くにいる場合だけ足場にする。
///          デッキの下では床の高さを返し、上面へ吸い付かない。
float SupportHeight(float x, float z, float referenceY);

/// @brief キャラクターの接地影を描く。高さに応じて薄く広がる。
void DrawContactShadow(const VECTOR& position, float radius);

/// @brief 影を落とすステージ形状だけを描く。シャドウマップ描画中に呼ぶ。
/// @details 前フレームに組み立てた不透明形状を使い、範囲外の三角形は
///          送らない。初回フレームは形状が無いため何も描かない。
/// @param focusPosition 影の範囲の中心。
/// @param areaSize 影を描く範囲の一辺（m）。
void DrawShadowCasters(const VECTOR& focusPosition, float areaSize);

/// @brief アリーナ全体を描画する。
/// @param elapsedSeconds ネオンの明滅に使う経過秒。
void Draw(float elapsedSeconds);

/// @brief 反射テクスチャへ映すステージ形状を描く。
/// @details 鏡像カメラでの描画中に呼ぶ。前フレームに組み立てた
///          形状を使い、床面そのものと床の光だまり・暗がりは除く
///          （床の下から見ると視界を塞ぐため）。初回フレームは
///          形状が無いため何も描かない。
void DrawReflection();

/// @brief カメラ深度へ映すステージ形状を描く。
/// @details ボリュメトリックの深度パス中に呼ぶ。前フレームに
///          組み立てた不透明形状（床・壁・設備・遠景）をそのまま描き、
///          発光・光だまり・空は含めない。初回フレームは形状が
///          無いため何も描かない。
void DrawVolumetricDepth();

/// @brief 円柱状のキャラクターを柱・遮蔽物・境界壁の外へ押し出す。
/// @param position キャラクターの足元位置。必要に応じて書き換える。
/// @param radius キャラクターの水平方向の半径。
void ResolveCollision(VECTOR& position, float radius);

/// @brief レイが柱・遮蔽物・境界壁へ当たるまでの距離を求める。
/// @return 当たらなければ負の値。当たれば始点からの距離。
float RaycastDistance(const VECTOR& origin, const VECTOR& direction,
                      float maxDistance);

/// @brief カメラ専用の簡略判定で、壁・柱へ当たるまでの距離を求める。
/// @details 射線・遮蔽判定とは分け、カメラが引っ掛かる原因になる
///          小物・低い遮蔽物・手すり・スロープの段・デッキを除き、
///          境界壁・柱・大きな構造物だけを、clearance分だけ膨らませた
///          形状で判定する。敵はここでは扱わない。
/// @param clearance 壁・柱から空ける距離（m）。
/// @return 当たらなければ負の値。当たれば始点からの距離。
float CameraRaycastDistance(const VECTOR& origin, const VECTOR& direction,
                            float maxDistance, float clearance);

/// @brief カメラから見て体が障害物にどれだけ隠れているか（0〜1）。
/// @details 体の高さ方向だけでなく、カメラから見た体の幅方向にも
///          サンプル点を広げる。中心線だけだと、柱の横に体が半分
///          隠れていても中心が見えて隠れに数えられず、表示が
///          出なかった。割合で返して濃さに反映できるようにする。
///          足元そのものは立っている台に遮られて見えるため、
///          少し上から測る。
inline float OccludedRateFromCamera(const VECTOR& cameraPosition,
                                    const VECTOR& feetPosition,
                                    float capsuleHeight,
                                    float capsuleRadius = 0.45f)
{
    const float height =
        capsuleHeight > 0.4f ? capsuleHeight : 1.8f;
    const float radius = capsuleRadius < 0.2f   ? 0.2f
                         : capsuleRadius > 1.2f ? 1.2f
                                                : capsuleRadius;
    // カメラから体へ向かう水平方向と、その直交方向（体の幅方向）。
    VECTOR toBody = VSub(feetPosition, cameraPosition);
    toBody.y = 0.0f;
    const float horizontalDistance = VSize(toBody);
    const VECTOR side =
        horizontalDistance > 0.001f
            ? VGet(toBody.z / horizontalDistance, 0.0f,
                   -toBody.x / horizontalDistance)
            : VGet(1.0f, 0.0f, 0.0f);
    constexpr float kHeightRates[] = {0.25f, 0.55f, 0.85f};
    constexpr float kSideRates[] = {-0.75f, 0.0f, 0.75f};
    int occludedCount = 0;
    int sampleCount = 0;
    for (const float heightRate : kHeightRates) {
        for (const float sideRate : kSideRates) {
            const VECTOR point = VAdd(
                VAdd(feetPosition,
                     VGet(0.0f, height * heightRate, 0.0f)),
                VScale(side, radius * sideRate));
            const VECTOR toPoint = VSub(point, cameraPosition);
            const float distance = VSize(toPoint);
            if (distance <= 0.001f) {
                continue;
            }
            ++sampleCount;
            const float hitDistance = RaycastDistance(
                cameraPosition, VScale(toPoint, 1.0f / distance),
                distance);
            // 体の手前0.25m以内で当たった場合は、立っている台や
            // 体のすぐ後ろの壁とみなして隠れに数えない。
            if (hitDistance >= 0.0f &&
                hitDistance < distance - 0.25f) {
                ++occludedCount;
            }
        }
    }
    return sampleCount > 0
               ? static_cast<float>(occludedCount) /
                     static_cast<float>(sampleCount)
               : 0.0f;
}

/// @brief 指定位置が柱・遮蔽物の中か。経路探索の通行不可設定に使う。
bool IsPositionBlocked(float x, float z, float margin);

/// @brief 指定した足場高さで、柱・遮蔽物・手すり等に塞がれているか。
bool IsPositionBlockedAtHeight(float x, float z, float margin,
                               float groundHeight);

/// @brief カメラが境界壁や柱へ大きくめり込まないよう位置を寄せる。
/// @param cameraPosition カメラ位置。必要に応じて書き換える。
/// @param targetPosition 壁判定の起点（プレイヤー側のピボット）。
///        前方へ伸ばした注視点を渡すと測る距離がずれるため渡さない。
void ResolveCameraCollision(VECTOR& cameraPosition, const VECTOR& targetPosition);

} // namespace Arena
