// 段階シェーディング用頂点シェーダー（プレイヤー・敵モデル用）。
// DxLibが読み込むのはコンパイル済み .vso で、この .hlsl は編集用。
// エディタ「Lights」→「トゥーンレンダリング」のコンパイルボタン、
// または Windows SDK の fxc で次の3種をコンパイルする。
//   fxc /T vs_5_0 /E main /Fo toon_vs_rigid.vso toon_vs.hlsl
//   fxc /T vs_5_0 /E main /D SKIN4=1 /Fo toon_vs_skin4.vso toon_vs.hlsl
//   fxc /T vs_5_0 /E main /D SKIN8=1 /Fo toon_vs_skin8.vso toon_vs.hlsl
// .vso が無い場合はゲーム側の近似トゥーン表示へ自動で戻る。
//
// DxLib（Direct3D 11）が頂点シェーダーへ渡す定数:
//   b1 基本（射影・ビュー・ローカル→ワールド行列）
//   b3 ボーン行列配列（スキニング時、1行列あたり float4 x 3）
// 自前の調整値は b4 に置く。Game/SceneLighting.cpp と並びを合わせる。

struct VertexInput
{
    float3 position : POSITION0;
    float3 normal : NORMAL0;
    float4 diffuse : COLOR0;
    float4 specular : COLOR1;
    float2 texCoord : TEXCOORD0;
#if defined(SKIN4) || defined(SKIN8)
    int4 blendIndices0 : BLENDINDICES0;
    float4 blendWeight0 : BLENDWEIGHT0;
#endif
#if defined(SKIN8)
    int4 blendIndices1 : BLENDINDICES1;
    float4 blendWeight1 : BLENDWEIGHT1;
#endif
};

struct VertexOutput
{
    float4 clipPosition : SV_POSITION;
    float2 texCoord : TEXCOORD0;
    float3 worldPosition : TEXCOORD1;
    float3 worldNormal : NORMAL0;
    float4 diffuse : COLOR0;
};

struct DxLibVertexBase
{
    float4 antiViewportMatrix[4];
    float4 projectionMatrix[4];
    float4 viewMatrix[3];
    float4 localWorldMatrix[3];
    float4 toonOutlineSize;
    float diffuseSource;
    float specularSource;
    float mulSpecularColor;
    float padding;
};

cbuffer DxLibBase : register(b1)
{
    DxLibVertexBase g_base;
};

#if defined(SKIN4) || defined(SKIN8)
cbuffer DxLibBoneMatrices : register(b3)
{
    float4 g_boneMatrix[54 * 3];
};
#endif

cbuffer ToonParameters : register(b4)
{
    float4 g_toon0; // 段階数, 強さ, 影側の明るさ, 明るさ上限
    float4 g_toon1; // 境目の柔らかさ, 輪郭光, 不透明度, 明るさ倍率
    float4 g_lightDirection; // 光源へ向かう向き, 方向光の強さ
    float4 g_lightColor; // 方向光の色, 環境光の強さ
    float4 g_ambientColor; // 環境光の色, 輪郭線モード（1で輪郭線）
    float4 g_outline; // 輪郭線の色, 輪郭線の太さ
    float4 g_camera; // カメラ位置, 鏡面反射の強さ
};

float3 TransformRows(float4 value, float4 row0, float4 row1, float4 row2)
{
    return float3(dot(value, row0), dot(value, row1), dot(value, row2));
}

VertexOutput main(VertexInput input)
{
    VertexOutput output;
    float4 localPosition = float4(input.position, 1.0f);
    float4 localNormal = float4(input.normal, 0.0f);
    float3 worldPosition;
    float3 worldNormal;

#if defined(SKIN4) || defined(SKIN8)
    // ボーン行列はローカル→ワールド変換。重みで合成する。
    float weightSum = 0.0f;
    worldPosition = float3(0.0f, 0.0f, 0.0f);
    worldNormal = float3(0.0f, 0.0f, 0.0f);
    [unroll]
    for (int i = 0; i < 4; ++i)
    {
        int index = input.blendIndices0[i] * 3;
        float weight = input.blendWeight0[i];
        worldPosition += weight * TransformRows(
            localPosition, g_boneMatrix[index], g_boneMatrix[index + 1],
            g_boneMatrix[index + 2]);
        worldNormal += weight * TransformRows(
            localNormal, g_boneMatrix[index], g_boneMatrix[index + 1],
            g_boneMatrix[index + 2]);
        weightSum += weight;
    }
#if defined(SKIN8)
    [unroll]
    for (int j = 0; j < 4; ++j)
    {
        int index = input.blendIndices1[j] * 3;
        float weight = input.blendWeight1[j];
        worldPosition += weight * TransformRows(
            localPosition, g_boneMatrix[index], g_boneMatrix[index + 1],
            g_boneMatrix[index + 2]);
        worldNormal += weight * TransformRows(
            localNormal, g_boneMatrix[index], g_boneMatrix[index + 1],
            g_boneMatrix[index + 2]);
        weightSum += weight;
    }
#endif
    if (weightSum > 0.0001f)
    {
        worldPosition /= weightSum;
        worldNormal /= weightSum;
    }
    else
    {
        worldPosition = TransformRows(
            localPosition, g_base.localWorldMatrix[0],
            g_base.localWorldMatrix[1], g_base.localWorldMatrix[2]);
        worldNormal = TransformRows(
            localNormal, g_base.localWorldMatrix[0],
            g_base.localWorldMatrix[1], g_base.localWorldMatrix[2]);
    }
#else
    worldPosition = TransformRows(
        localPosition, g_base.localWorldMatrix[0],
        g_base.localWorldMatrix[1], g_base.localWorldMatrix[2]);
    worldNormal = TransformRows(
        localNormal, g_base.localWorldMatrix[0],
        g_base.localWorldMatrix[1], g_base.localWorldMatrix[2]);
#endif

    float4 viewPosition = float4(TransformRows(
        float4(worldPosition, 1.0f), g_base.viewMatrix[0],
        g_base.viewMatrix[1], g_base.viewMatrix[2]), 1.0f);
    float4 clipPosition;
    clipPosition.x = dot(viewPosition, g_base.projectionMatrix[0]);
    clipPosition.y = dot(viewPosition, g_base.projectionMatrix[1]);
    clipPosition.z = dot(viewPosition, g_base.projectionMatrix[2]);
    clipPosition.w = dot(viewPosition, g_base.projectionMatrix[3]);

    // 輪郭線モードでは法線の画面方向へ広げる。拡大像と違い、
    // 頭の上だけ太くなったり足元基準でずれたりしない。
    if (g_ambientColor.w > 0.5f && g_outline.w > 0.001f)
    {
        float3 viewNormal = TransformRows(
            float4(normalize(worldNormal), 0.0f), g_base.viewMatrix[0],
            g_base.viewMatrix[1], g_base.viewMatrix[2]);
        float2 direction = viewNormal.xy;
        float length2 = dot(direction, direction);
        if (length2 > 0.0001f)
        {
            direction *= rsqrt(length2);
            clipPosition.xy += direction * g_outline.w * 0.0035f *
                               clipPosition.w;
        }
    }

    output.clipPosition = clipPosition;
    output.texCoord = input.texCoord;
    output.worldPosition = worldPosition;
    output.worldNormal = worldNormal;
    output.diffuse = input.diffuse;
    return output;
}
