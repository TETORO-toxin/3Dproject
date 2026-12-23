// ソフトシャドウ用頂点シェーダー（深度描画と受影の両方で使う）。
// DxLibが読み込むのはコンパイル済み .vso で、この .hlsl は編集用。
// エディタ「Lights」→「影と点光源」のコンパイルボタン、または
// Windows SDK の fxc で次の4種をコンパイルする。
//   fxc /T vs_5_0 /E main /D POLYGON=1 /Fo soft_shadow_vs_polygon.vso soft_shadow_vs.hlsl
//   fxc /T vs_5_0 /E main /Fo soft_shadow_vs_rigid.vso soft_shadow_vs.hlsl
//   fxc /T vs_5_0 /E main /D SKIN4=1 /Fo soft_shadow_vs_skin4.vso soft_shadow_vs.hlsl
//   fxc /T vs_5_0 /E main /D SKIN8=1 /Fo soft_shadow_vs_skin8.vso soft_shadow_vs.hlsl
// .vso が無い場合はゲーム側の従来シャドウマップへ自動で戻る。
//
// POLYGON はステージ等の VERTEX3DSHADER（DrawPolygon3DToShader）用、
// それ以外はプレイヤー・敵モデル（MV1）用。ワールド座標と法線を
// そのままピクセルシェーダーへ渡し、光源空間への変換は受影側と
// 深度側で同じ式を使うため、射影行列の流儀に依存しない。

struct VertexInput
{
    float3 position : POSITION0;
#if defined(POLYGON)
    float4 screenPosition : POSITION1;
#endif
    float3 normal : NORMAL0;
#if defined(POLYGON)
    float3 tangent : TANGENT0;
    float3 binormal : BINORMAL0;
#endif
    float4 diffuse : COLOR0;
    float4 specular : COLOR1;
    float2 texCoord : TEXCOORD0;
#if defined(POLYGON)
    float2 subTexCoord : TEXCOORD1;
#endif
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

    output.clipPosition = clipPosition;
    output.texCoord = input.texCoord;
    output.worldPosition = worldPosition;
    output.worldNormal = worldNormal;
    output.diffuse = input.diffuse;
    return output;
}
