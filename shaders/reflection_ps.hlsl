// 反射用ピクセルシェーダー。
// 床は平面反射、金属は環境反射として、鏡像カメラで実際に描いた
// 反射テクスチャをサンプリングする。光だまりの画像を重ねるような
// 疑似表現ではなく、ステージ・プレイヤー・敵・ネオンがそのまま映る。
// コンパイル: fxc /T ps_5_0 /E main /Fo reflection_ps.pso reflection_ps.hlsl
// .pso が無い場合はゲーム側の従来表示へ自動で戻る。
//
// 平面反射（mode=0）: 床面 y=0 で鏡像化したカメラ位置から見た
// 投影座標で反射テクスチャを読む。床の点と、その点で反射した
// 光線が当たる物は鏡像カメラから同じ画面位置に見えるため、
// この投影サンプリングで正確な鏡像になる。
// 環境反射（mode=1）: 法線と視線から反射方向を求め、その方向を
// 鏡像カメラの投影へ写して読む。反射テクスチャ自体は実シーンの
// 描画結果だが、平面でない面では視差までは合わない。
// テクスチャ: t0 はモデルのディフューズ（抜き判定用）、
// t1 は反射テクスチャ。

SamplerState g_sampler : register(s0);
Texture2D g_texture : register(t0);
// 反射は補間で読み、範囲外は端の値で止める（端の減衰は別に行う）。
SamplerState g_reflectionSampler : register(s1)
{
    Filter = MIN_MAG_LINEAR_MIP_POINT;
    AddressU = Clamp;
    AddressV = Clamp;
};
Texture2D g_reflectionTexture : register(t1);

// Game/SceneLighting.cpp の ReflectionParameters と並びを合わせる。
cbuffer ReflectionParameters : register(b6)
{
    float4 g_mirrorRight;   // 鏡像カメラの右方向, 投影の横倍率
    float4 g_mirrorUp;      // 鏡像カメラの上方向, 投影の縦倍率
    float4 g_mirrorForward; // 鏡像カメラの前方, 投影中心のU
    float4 g_mirrorCamera;  // 鏡像カメラ位置, 投影中心のV
    float4 g_realCamera;    // 本カメラ位置, 反射の強さ
    float4 g_misc;          // 粗さ, mode(0=床,1=金属), 不透明度,
                            // アルファテクスチャを使うか
    float4 g_misc2;         // テクセル幅, テクセル高さ, サンプル数,
                            // 霧の終了距離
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
// 粗さによるぼけに使う。サンプル数を減らしたときも中心寄りの
// 点から使うため、少ない数でもカーネルの形が崩れにくい。
static const float2 kBlurOffsets[13] =
{
    float2(0.000f, 0.000f),
    float2(0.527f, 0.000f), float2(-0.263f, 0.456f),
    float2(-0.263f, -0.456f),
    float2(0.000f, 0.843f), float2(0.730f, 0.422f),
    float2(0.730f, -0.422f), float2(0.000f, -0.843f),
    float2(-0.730f, 0.422f),
    float2(-0.842f, 0.000f), float2(0.421f, 0.729f),
    float2(0.421f, -0.729f), float2(-0.421f, -0.729f),
};

float4 main(PixelInput input) : SV_TARGET
{
    if (g_misc.w > 0.5f)
    {
        float alpha = g_texture.Sample(g_sampler, input.texCoord).a *
                      input.diffuse.a;
        if (alpha < 0.35f)
        {
            discard;
        }
    }

    float normalLength = length(input.worldNormal);
    float3 normal = normalLength > 0.0001f
                        ? input.worldNormal / normalLength
                        : float3(0.0f, 1.0f, 0.0f);
    float3 toCamera = g_realCamera.xyz - input.worldPosition;
    float cameraDistance = length(toCamera);
    float3 viewDirection = cameraDistance > 0.0001f
                               ? toCamera / cameraDistance
                               : float3(0.0f, 1.0f, 0.0f);
    // 裏面（法線がカメラと逆向き）では法線を返し、反射が
    // 消えたり裏返ったりしないようにする。
    if (dot(normal, viewDirection) < 0.0f)
    {
        normal = -normal;
    }
    float cosTheta = saturate(dot(normal, viewDirection));
    bool isMetal = g_misc.y > 0.5f;

    float2 reflectionUv;
    float directionFade = 1.0f;
    if (isMetal)
    {
        // 環境反射: 反射方向を鏡像カメラの投影へ写す。
        float3 reflectDirection =
            reflect(-viewDirection, normal);
        float forwardDot = dot(reflectDirection, g_mirrorForward.xyz);
        // 反射方向が鏡像カメラの後ろを向く面は、反射テクスチャに
        // 映っていない範囲なので薄くして消す。
        directionFade = saturate(forwardDot * 3.0f);
        float safeForward = max(forwardDot, 0.05f);
        reflectionUv = float2(
            g_mirrorForward.w + 0.5f * g_mirrorRight.w *
                dot(reflectDirection, g_mirrorRight.xyz) / safeForward,
            g_mirrorCamera.w - 0.5f * g_mirrorUp.w *
                dot(reflectDirection, g_mirrorUp.xyz) / safeForward);
    }
    else
    {
        // 平面反射: 床の点を鏡像カメラへ投影する。
        float3 relative = input.worldPosition - g_mirrorCamera.xyz;
        float forwardDot = dot(relative, g_mirrorForward.xyz);
        if (forwardDot <= 0.1f)
        {
            return float4(0.0f, 0.0f, 0.0f, 0.0f);
        }
        reflectionUv = float2(
            g_mirrorForward.w + 0.5f * g_mirrorRight.w *
                dot(relative, g_mirrorRight.xyz) / forwardDot,
            g_mirrorCamera.w - 0.5f * g_mirrorUp.w *
                dot(relative, g_mirrorUp.xyz) / forwardDot);
    }

    // 反射テクスチャの端では急に切れないよう薄くする。
    float2 edgeDistance = min(reflectionUv, 1.0f - reflectionUv);
    float edgeFade = saturate(min(edgeDistance.x, edgeDistance.y) * 12.0f);
    if (edgeFade <= 0.001f || directionFade <= 0.001f)
    {
        return float4(0.0f, 0.0f, 0.0f, 0.0f);
    }

    // 粗さによるぼけ。床の反射は縦方向へ伸びてぼけるため、
    // 縦の広がりを横より大きくする。
    float roughness = saturate(g_misc.x);
    float blurTexels = roughness * roughness * 24.0f;
    int sampleCount = (int)clamp(g_misc2.z, 1.0f, 13.0f);
    if (blurTexels < 0.5f)
    {
        sampleCount = 1;
    }
    float3 reflectionColor = float3(0.0f, 0.0f, 0.0f);
    [loop]
    for (int i = 0; i < sampleCount; ++i)
    {
        float2 offsetUv = kBlurOffsets[i] * blurTexels *
                          float2(g_misc2.x, g_misc2.y * (isMetal ? 1.0f : 2.0f));
        reflectionColor += g_reflectionTexture.Sample(
            g_reflectionSampler, reflectionUv + offsetUv).rgb;
    }
    reflectionColor /= (float)sampleCount;

    // フレネル反射率。真上から見るほど弱く、浅い角度ほど強い。
    // 金属は正面でも反射するため下限を高くする。
    float fresnelBase = isMetal ? 0.55f : 0.18f;
    float fresnel = fresnelBase +
                    (1.0f - fresnelBase) *
                        pow(1.0f - cosTheta, 3.0f);
    // 遠くの床は霧へ溶けるため、反射も距離で弱める。
    float distanceFade =
        1.0f - saturate((cameraDistance - g_misc2.w * 0.45f) /
                        max(g_misc2.w * 0.55f, 1.0f));
    float alpha = saturate(g_realCamera.w) * fresnel * edgeFade *
                  directionFade * distanceFade * saturate(g_misc.z);
    // 金属は素材色を反射へ混ぜる。頂点色・モデル色の明るさは
    // ライティング込みのため、色味だけを取り出す。
    if (isMetal)
    {
        float diffuseLuminance = max(
            dot(input.diffuse.rgb, float3(0.333f, 0.333f, 0.333f)),
            0.05f);
        float3 tint = saturate(input.diffuse.rgb / diffuseLuminance);
        reflectionColor *= lerp(float3(1.0f, 1.0f, 1.0f), tint, 0.45f);
    }
    return float4(reflectionColor, alpha);
}
