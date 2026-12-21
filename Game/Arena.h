/// @file Arena.h
/// @brief 非常灯と工業設備のアリーナ造形と簡易衝突。

#pragma once

#include "DxLib.h"

class TuningConfig;

/// @brief アリーナの描画と、柱・遮蔽物・境界壁との衝突判定。
/// @details モデルファイルを使わず、生成テクスチャ・頂点色と加算ポリゴンで
///          煤けた空・ビル群・非常灯の反射・配管や格子まで含めた
///          工業施設の景観を構成する。
///          中央は広く開け、柱と遮蔽物は四隅と中距離へ置くことで、
///          高速戦闘の見通しと移動の自由を残す。
namespace Arena {

/// @brief 戦闘エリアの半分の大きさ（m）。境界壁はこの位置に立つ。
inline constexpr float kHalfSize = 34.0f;

/// @brief 外部設定を借用する。配置と色は設定変更に追従する。
void SetTuningConfig(const TuningConfig* tuningConfig);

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

/// @brief 円柱状のキャラクターを柱・遮蔽物・境界壁の外へ押し出す。
/// @param position キャラクターの足元位置。必要に応じて書き換える。
/// @param radius キャラクターの水平方向の半径。
void ResolveCollision(VECTOR& position, float radius);

/// @brief レイが柱・遮蔽物・境界壁へ当たるまでの距離を求める。
/// @return 当たらなければ負の値。当たれば始点からの距離。
float RaycastDistance(const VECTOR& origin, const VECTOR& direction,
                      float maxDistance);

/// @brief カメラから見て体が障害物にどれだけ隠れているか（0〜1）。
/// @details 体の高さ方向に数点をサンプルし、手前の障害物で遮られた
///          点の割合を返す。1点だけだと障害物の縁で表示が点滅するため、
///          割合で返して濃さに反映できるようにする。足元そのものは
///          立っている台に遮られて見えるため、少し上から測る。
inline float OccludedRateFromCamera(const VECTOR& cameraPosition,
                                    const VECTOR& feetPosition,
                                    float capsuleHeight)
{
    const float height =
        capsuleHeight > 0.4f ? capsuleHeight : 1.8f;
    constexpr float kSampleRates[] = {0.22f, 0.45f, 0.68f, 0.9f};
    int occludedCount = 0;
    for (const float rate : kSampleRates) {
        const VECTOR point = VAdd(
            feetPosition, VGet(0.0f, height * rate, 0.0f));
        const VECTOR toPoint = VSub(point, cameraPosition);
        const float distance = VSize(toPoint);
        if (distance <= 0.001f) {
            continue;
        }
        const float hitDistance = RaycastDistance(
            cameraPosition, VScale(toPoint, 1.0f / distance), distance);
        // 体の手前0.35m以内で当たった場合は、立っている台や体の
        // すぐ後ろの壁とみなして隠れに数えない。
        if (hitDistance >= 0.0f && hitDistance < distance - 0.35f) {
            ++occludedCount;
        }
    }
    return static_cast<float>(occludedCount) / 4.0f;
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
