// ソフトシャドウ用受影ピクセルシェーダー（PCF）。
// 深度テクスチャをカーネル内の複数点で読み、各点で深度比較してから
// 平均する percentage-closer filtering で、影の縁に本物の半影を作る。
// 深度そのものをぼかす方式ではないため、遮蔽物の前後で影が
// にじんで漏れることはない。
// コンパイル: fxc /T ps_5_0 /E main /Fo soft_shadow_receiver_ps.pso soft_shadow_receiver_ps.hlsl
// .pso が無い場合はゲーム側の従来シャドウマップへ自動で戻る。
//
// 出力は乗算ブレンド用の倍率で、影の外では1（変化なし）、
// 影の中では濃さの分だけ小さくなる。ライティング自体は
// 従来描画のままなので、影以外の見た目は変わらない。
// テクスチャ: t0 はモデルのディフューズ（抜き判定用）、
// t1 は深度テクスチャ。

SamplerState g_sampler : register(s0);
Texture2D g_texture : register(t0);
// 深度は補間せず読む。補間すると遮蔽物の縁で前後の深度が混ざり、
// 比較結果がにじんで影が漏れるため。範囲外は端の値で止める。
SamplerState g_depthSampler : register(s1)
{
    Filter = MIN_MAG_MIP_POINT;
    AddressU = Clamp;
    AddressV = Clamp;
};
Texture2D g_depthTexture : register(t1);

// Game/SceneLighting.cpp の SoftShadowParameters と並びを合わせる。
cbuffer SoftShadowParameters : register(b5)
{
    float4 g_shadowRight;   // 光源空間の右方向, 影範囲の半分(m)
    float4 g_shadowUp;      // 光源空間の上方向, 深度範囲の半分(m)
    float4 g_shadowForward; // 光の進む向き, テクセル1つの大きさ(m)
    float4 g_shadowCenter;  // 影範囲の中心, PCF半径(テクセル)
    float4 g_shadowMisc;    // サンプル数, 影の濃さ, バイアス(テクセル),
                            // アルファテクスチャを使うか
    float4 g_shadowMisc2;   // 本体の不透明度, 霧の開始, 霧の終了, 解像度
    float4 g_shadowCamera;  // カメラ位置, 予備
};

struct PixelInput
{
    float4 clipPosition : SV_POSITION;
    float2 texCoord : TEXCOORD0;
    float3 worldPosition : TEXCOORD1;
    float3 worldNormal : NORMAL0;
    float4 diffuse : COLOR0;
};

// 中心から外側へ並べたポアソン分布のオフセット（半径1で正規化）。
// サンプル数を減らしたときも中心寄りの点から使うため、
// 少ない数でもカーネルの形が崩れにくい。
static const float2 kPcfOffsets[25] =
{
    float2(0.000f, 0.000f),
    float2(0.527f, 0.000f), float2(-0.263f, 0.456f),
    float2(-0.263f, -0.456f),
    float2(0.000f, 0.843f), float2(0.730f, 0.422f),
    float2(0.730f, -0.422f), float2(0.000f, -0.843f),
    float2(-0.730f, 0.422f),
    float2(-0.842f, 0.000f), float2(0.421f, 0.729f),
    float2(0.421f, -0.729f), float2(-0.421f, 0.729f),
    float2(-0.421f, -0.729f), float2(0.982f, 0.189f),
    float2(-0.982f, -0.189f),
    float2(0.189f, 0.982f), float2(-0.189f, -0.982f),
    float2(0.906f, -0.423f), float2(-0.906f, 0.423f),
    float2(0.423f, 0.906f), float2(-0.423f, -0.906f),
    float2(0.707f, 0.707f), float2(-0.707f, -0.707f),
    float2(0.000f, 1.000f),
};

float4 main(PixelInput input) : SV_TARGET
{
    if (g_shadowMisc.w > 0.5f)
    {
        float alpha = g_texture.Sample(g_sampler, input.texCoord).a *
                      input.diffuse.a;
        if (alpha < 0.35f)
        {
            discard;
        }
    }

    float3 toLight = -g_shadowForward.xyz;
    float normalLength = length(input.worldNormal);
    float3 normal = normalLength > 0.0001f
                        ? input.worldNormal / normalLength
                        : toLight;
    // 法線方向へ少し浮かせてサンプルし、自分の面で縞になる
    // セルフシャドウの痤瘡を防ぐ。光に斜めな面ほど多めに浮かせる。
    float facing = saturate(dot(normal, toLight));
    float normalOffset = g_shadowForward.w * g_shadowMisc.z *
                         (1.0f + 2.0f * (1.0f - facing));
    float3 samplePosition = input.worldPosition + normal * normalOffset;

    float3 relative = samplePosition - g_shadowCenter.xyz;
    float2 shadowUv = float2(
        dot(relative, g_shadowRight.xyz) / (2.0f * g_shadowRight.w) + 0.5f,
        0.5f - dot(relative, g_shadowUp.xyz) / (2.0f * g_shadowRight.w));
    float receiverDepth = dot(relative, g_shadowForward.xyz) /
                              (2.0f * g_shadowUp.w) + 0.5f;
    // 深度側のバイアス。テクセル1つ分を深度の単位へ換算する。
    float depthBias = g_shadowForward.w * g_shadowMisc.z * 0.5f /
                      (2.0f * g_shadowUp.w);

    // 影範囲の外は影なし。境界で急に切れないよう、
    // カーネル半径の分だけ内側から薄くする。
    float2 edgeDistance = min(shadowUv, 1.0f - shadowUv);
    float edgeFade = saturate(min(edgeDistance.x, edgeDistance.y) *
                              g_shadowMisc2.w /
                              max(g_shadowCenter.w, 1.0f));
    if (edgeFade <= 0.001f || receiverDepth < 0.0f ||
        receiverDepth > 1.0f)
    {
        return float4(1.0f, 1.0f, 1.0f, 1.0f);
    }

    int sampleCount = (int)clamp(g_shadowMisc.x, 1.0f, 25.0f);
    float texelUv = 1.0f / max(g_shadowMisc2.w, 1.0f);
    float litCount = 0.0f;
    [loop]
    for (int i = 0; i < sampleCount; ++i)
    {
        float2 offsetUv = kPcfOffsets[i] * g_shadowCenter.w * texelUv;
        float casterDepth = g_depthTexture.Sample(
            g_depthSampler, shadowUv + offsetUv).r;
        // 比較してから数えるのが PCF。深度を平均してから
        // 比較すると遮蔽物の縁で影が漏れる。
        litCount += (receiverDepth - depthBias <= casterDepth)
                        ? 1.0f
                        : 0.0f;
    }
    float visibility = litCount / (float)sampleCount;
    float occlusion = (1.0f - visibility) * edgeFade;

    // 霧の中では影の暗さも霧へ溶けるよう、距離で弱める。
    float cameraDistance = length(input.worldPosition -
                                  g_shadowCamera.xyz);
    float fogFactor = saturate((cameraDistance - g_shadowMisc2.y) /
                               max(g_shadowMisc2.z - g_shadowMisc2.y,
                                   1.0f));
    occlusion *= 1.0f - fogFactor;

    // 本体が半透明にフェードしている間は、後ろの景色まで
    // 暗くしないよう不透明度の分だけ効かせる。
    occlusion *= saturate(g_shadowMisc2.x);

    float multiplier = 1.0f - occlusion * saturate(g_shadowMisc.y);
    return float4(multiplier, multiplier, multiplier, 1.0f);
}
