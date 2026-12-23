// ポストプロセス用ピクセルシェーダー。
// 色収差、放射歪み、色調補正、ビネット、フィルムグレイン、
// フラッシュ、被弾の赤い周辺、スローモーションの色調変化を行う。
// ブルームはゲーム側で縮小バッファと加算合成により重ねる。
//
// DxLibが読み込むのはコンパイル済みの .pso バイナリで、この .hlsl は
// そのままでは読み込めない。Windowsで次のようにコンパイルして、
// 同じフォルダへ postprocess.pso として置く。
//   fxc /T ps_5_0 /E main /Fo postprocess.pso postprocess.hlsl
// fxc.exe はWindows SDKに含まれる。.pso が無い場合も、ゲーム側の
// 近似描画でブルーム等は効くため、コンパイルは必須ではない。

SamplerState g_sampler : register(s0);
Texture2D g_texture : register(t0);

cbuffer PostProcessParameters : register(b0)
{
    float4 g_effect0;    // 色収差(px), 放射歪み, ビネット, グレイン
    float4 g_effect1;    // 彩度, コントラスト, 色温度, 強さ
    float4 g_effect2;    // 経過秒, フラッシュ, 被弾, スローモーション
    float4 g_tintColor;  // 色補正の色（RGB）
    float4 g_flashColor; // フラッシュの色（RGB）と色反転量（A）
    float4 g_resolution; // 幅, 高さ, 1/幅, 1/高さ
    float4 g_grade2;     // 露出, トーンマッピング有効量, 被写界深度, 残像
    float4 g_grade3;     // 輪郭の締まり, 分割色調, 予約, 予約
};

struct PixelInput
{
    float4 diffuseColor : COLOR0;
    float2 textureCoord : TEXCOORD0;
};

float Hash(float2 seed)
{
    return frac(sin(dot(seed, float2(127.1f, 311.7f))) * 43758.5453f);
}

float4 main(PixelInput input) : SV_TARGET
{
    float2 uv = input.textureCoord;
    float2 centered = uv - 0.5f;
    float radius2 = dot(centered, centered);

    // 放射歪み。中心から外側へ向けてサンプル位置をずらす。
    float distortion = g_effect0.y;
    float2 distortedUv = uv + centered * distortion * radius2 * 0.35f;

    // 色収差。周辺ほど大きくRGBをずらす。
    float2 chromaticOffset =
        centered * g_effect0.x * g_resolution.zw * 2.0f;
    float3 color;
    color.r = g_texture.Sample(g_sampler, distortedUv + chromaticOffset).r;
    color.g = g_texture.Sample(g_sampler, distortedUv).g;
    color.b = g_texture.Sample(g_sampler, distortedUv - chromaticOffset).b;
    color *= input.diffuseColor.rgb;

    // 放射ブラー寄りの重ね。歪みが強いときだけ中心方向の像を混ぜる。
    if (distortion > 0.001f)
    {
        float3 inner = g_texture.Sample(
            g_sampler, lerp(distortedUv, float2(0.5f, 0.5f), 0.04f)).rgb;
        color = lerp(color, inner, saturate(distortion * 0.25f));
    }

    // 被写界深度の近似。深度テクスチャが無いため、構え時に
    // 周辺ほど円形8タップでぼかす。中心（照準付近）は残す。
    float depthOfField = saturate(g_grade2.z);
    if (depthOfField > 0.001f)
    {
        float2 blurOffset = g_resolution.zw * (2.0f + depthOfField * 7.0f);
        float3 blurred = color * 2.0f;
        blurred += g_texture.Sample(g_sampler, distortedUv + float2(blurOffset.x, 0.0f)).rgb;
        blurred += g_texture.Sample(g_sampler, distortedUv - float2(blurOffset.x, 0.0f)).rgb;
        blurred += g_texture.Sample(g_sampler, distortedUv + float2(0.0f, blurOffset.y)).rgb;
        blurred += g_texture.Sample(g_sampler, distortedUv - float2(0.0f, blurOffset.y)).rgb;
        blurred += g_texture.Sample(g_sampler, distortedUv + blurOffset * 0.7071f).rgb;
        blurred += g_texture.Sample(g_sampler, distortedUv - blurOffset * 0.7071f).rgb;
        blurred += g_texture.Sample(g_sampler, distortedUv + float2(blurOffset.x, -blurOffset.y) * 0.7071f).rgb;
        blurred += g_texture.Sample(g_sampler, distortedUv + float2(-blurOffset.x, blurOffset.y) * 0.7071f).rgb;
        blurred *= 0.1f;
        float edgeAmount = smoothstep(0.03f, 0.42f, radius2);
        color = lerp(color, blurred, depthOfField * edgeAmount * 0.92f);
    }

    // モーションブラーの近似。中心方向へ複数タップを引いて
    // 放射状の流れを作る（速度バッファは使わない）。
    float motionBlur = saturate(g_grade2.w);
    if (motionBlur > 0.001f)
    {
        float3 blurred = color;
        blurred += g_texture.Sample(g_sampler, lerp(distortedUv, float2(0.5f, 0.5f), 0.02f)).rgb;
        blurred += g_texture.Sample(g_sampler, lerp(distortedUv, float2(0.5f, 0.5f), 0.045f)).rgb;
        blurred += g_texture.Sample(g_sampler, lerp(distortedUv, float2(0.5f, 0.5f), 0.075f)).rgb;
        blurred *= 0.25f;
        color = lerp(color, blurred, motionBlur * 0.55f);
    }

    // ACES近似トーンマッピング。露出を掛け、映画的な肩の丸みで
    // ハイライトの白飛びと暗部の潰れを抑える。
    if (g_grade2.y > 0.001f)
    {
        float3 exposed = color * max(g_grade2.x, 0.05f) * 1.35f;
        float3 mapped = saturate(
            (exposed * (2.51f * exposed + 0.03f)) /
            (exposed * (2.43f * exposed + 0.59f) + 0.14f));
        color = lerp(color, mapped, saturate(g_grade2.y));
    }

    // 輪郭の締まり。上下左右との差だけを強めるアンシャープで、
    // 平坦な面の明るさは変えずに質感の境界だけを立てる。
    float sharpen = saturate(g_grade3.x);
    if (sharpen > 0.001f)
    {
        float3 neighbours =
            g_texture.Sample(g_sampler,
                             distortedUv + float2(g_resolution.z, 0.0f)).rgb +
            g_texture.Sample(g_sampler,
                             distortedUv - float2(g_resolution.z, 0.0f)).rgb +
            g_texture.Sample(g_sampler,
                             distortedUv + float2(0.0f, g_resolution.w)).rgb +
            g_texture.Sample(g_sampler,
                             distortedUv - float2(0.0f, g_resolution.w)).rgb;
        color += (color - neighbours * 0.25f) * sharpen * 0.55f;
    }

    // 分割色調。暗部へ寒色、明部へ暖色を薄く寄せ、影と光の
    // 色の分離で立体感を出す。明るさ自体は変えない。
    float splitTone = saturate(g_grade3.y);
    if (splitTone > 0.001f)
    {
        float splitLuminance =
            dot(saturate(color), float3(0.299f, 0.587f, 0.114f));
        float shadowWeight = (1.0f - splitLuminance) *
                             (1.0f - splitLuminance);
        float highlightWeight = splitLuminance * splitLuminance;
        color += (float3(0.02f, 0.10f, 0.13f) * shadowWeight +
                  float3(0.13f, 0.07f, 0.01f) * highlightWeight) *
                 splitTone * 0.35f;
    }

    // 色調補正。彩度、コントラスト、色温度、色味。
    float luminance = dot(color, float3(0.299f, 0.587f, 0.114f));
    color = lerp(float3(luminance, luminance, luminance), color,
                 g_effect1.x);
    color = (color - 0.5f) * g_effect1.y + 0.5f;
    color.r += g_effect1.z * 0.06f;
    color.b -= g_effect1.z * 0.06f;
    float3 tinted = color * g_tintColor.rgb;
    color = lerp(color, tinted, saturate(g_effect1.w * 0.35f));

    // スローモーション中は少し青く落として時間の遅さを出す。
    color = lerp(color, color * float3(0.82f, 0.95f, 1.12f),
                 saturate(g_effect2.w) * 0.6f);

    // ビネット。四隅を落として中央へ視線を集める。
    float vignette = 1.0f - radius2 * g_effect0.z * 1.6f;
    color *= saturate(vignette);

    // 被弾の赤い周辺。
    float edge = smoothstep(0.12f, 0.5f, radius2);
    color = lerp(color, float3(0.75f, 0.05f, 0.08f),
                 edge * saturate(g_effect2.z) * 0.55f);

    // ジャスト時の色反転。ハイコントラスト化して一瞬だけ反転する。
    float invertAmount = saturate(g_flashColor.a);
    if (invertAmount > 0.001f)
    {
        float3 inverted = 1.0f - color;
        inverted = (inverted - 0.5f) * 1.25f + 0.5f;
        color = lerp(color, inverted, invertAmount);
    }

    // フラッシュ。
    color += g_flashColor.rgb * g_effect2.y * 0.45f;

    // フィルムグレイン。控えめに、時間で種を変える。
    float grain = Hash(uv * g_resolution.xy +
                       frac(g_effect2.x) * 271.0f) - 0.5f;
    color += grain * g_effect0.w;

    return float4(saturate(color), 1.0f);
}

