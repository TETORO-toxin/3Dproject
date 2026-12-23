// 段階シェーディング用ピクセルシェーダー（プレイヤー・敵モデル用）。
// 明暗を段階へ量子化し、明るい服が白く飛ばないよう上限で柔らかく
// 抑える。コンパイルは toon_vs.hlsl の冒頭コメント参照。
//   fxc /T ps_5_0 /E main /Fo toon_ps.pso toon_ps.hlsl
// .pso が無い場合はゲーム側の近似トゥーン表示へ自動で戻る。
//
// テクスチャは DxLib がステージ0へディフューズマップを設定する。
// 自前の調整値は b4（Game/SceneLighting.cpp と並びを合わせる）。
// 方向光だけを使うため、点光源とシャドウマップの影は受けない。
// その分、明暗の境目と色の平たさを優先する。

SamplerState g_sampler : register(s0);
Texture2D g_texture : register(t0);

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

struct PixelInput
{
    float4 clipPosition : SV_POSITION;
    float2 texCoord : TEXCOORD0;
    float3 worldPosition : TEXCOORD1;
    float3 worldNormal : NORMAL0;
    float4 diffuse : COLOR0;
};

float4 main(PixelInput input) : SV_TARGET
{
    float4 textureColor = g_texture.Sample(g_sampler, input.texCoord);
    // 髪の板ポリゴン等の抜き部分。深度へ書くと透明な四角が
    // 後ろの描画を消してしまうため、ここで捨てる。
    if (textureColor.a < 0.35f)
    {
        discard;
    }
    if (g_ambientColor.w > 0.5f)
    {
        return float4(g_outline.rgb, g_toon1.z);
    }

    float3 albedo = textureColor.rgb * input.diffuse.rgb;
    float3 normal = normalize(input.worldNormal);
    float3 toLight = normalize(g_lightDirection.xyz);
    float3 toCamera = normalize(g_camera.xyz - input.worldPosition);

    // 明暗を段階へ寄せる。境目は柔らかさの分だけぼかし、
    // 段階の境界でちらつかないようにする。
    float wrap = saturate((dot(normal, toLight) + 0.35f) / 1.35f);
    float steps = max(g_toon0.x, 2.0f);
    float scaled = wrap * (steps - 1.0f);
    float lower = floor(scaled);
    float fraction = scaled - lower;
    float softness = clamp(g_toon1.x, 0.0f, 0.5f);
    float edge = smoothstep(0.5f - softness, 0.5f + softness, fraction);
    float quantized = saturate((lower + edge) / (steps - 1.0f));
    float shadeFactor = lerp(wrap, quantized, saturate(g_toon0.y));

    float3 shadeColor = albedo * g_ambientColor.rgb *
                        g_toon0.z * g_lightColor.w;
    float3 litColor = albedo * g_lightColor.rgb *
                      g_lightDirection.w;
    float3 color = lerp(shadeColor, litColor, shadeFactor);
    color += albedo * g_ambientColor.rgb * 0.18f * g_lightColor.w;

    // 硬いハイライト。小さく出し、明るい服を白く飛ばさない。
    float3 halfVector = normalize(toLight + toCamera);
    float specular = pow(saturate(dot(normal, halfVector)), 64.0f);
    color += smoothstep(0.45f, 0.65f, specular) * g_camera.w * 0.18f *
             shadeFactor;

    // 輪郭光。暗い背景でもシルエットが読める程度に留める。
    float rim = pow(1.0f - saturate(dot(normal, toCamera)), 3.0f);
    color += rim * g_toon1.y * 0.22f * g_lightColor.rgb;

    color *= g_toon1.w;

    // 明るさ上限。輝度が上限へ近づくほど柔らかく抑え、
    // 色味と質感を残したまま白飛びだけを止める。
    float cap = max(g_toon0.w, 0.05f);
    float luminance = dot(color, float3(0.2126f, 0.7152f, 0.0722f));
    float knee = cap * 0.82f;
    if (luminance > knee)
    {
        float mapped = knee + (cap - knee) *
                       tanh((luminance - knee) / max(cap - knee, 0.001f));
        color *= mapped / max(luminance, 0.001f);
    }

    float alpha = textureColor.a * input.diffuse.a * g_toon1.z;
    return float4(color, alpha);
}
