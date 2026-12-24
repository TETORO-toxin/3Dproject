// ボリュメトリック用レイマーチピクセルシェーダー。
// 視線方向へ実際にレイマーチし、霧の中の散乱を体積積分する。
// 画面全体を白くしたり発光画像を重ねたりする近似ではなく、
// 各サンプル点で光源からの入射光・位相関数・透過率を評価して
// 積み上げる。出力は RGB が散乱光（インスキャッタリング）、
// A が指数霧の透過率で、合成側が「世界像 × 透過率 + 散乱光」
// として重ねる。距離霧も同じ積分の透過率で決まる。
// コンパイル: fxc /T ps_5_0 /E main /Fo volumetric_raymarch_ps.pso volumetric_raymarch_ps.hlsl
// .pso が無い場合はゲーム側の従来の距離霧へ自動で戻る。
//
// テクスチャ: t0 はカメラ深度（実距離／最大距離）、
// t1 はソフトシャドウの深度テクスチャ（方向光の遮蔽判定用）。
// 点光源には影マップが無いため、点光源の散乱は遮蔽されずに
// 壁の向こうへも滲む。有効距離の減衰で範囲は限られる。

SamplerState g_sampler : register(s0);
Texture2D g_depthTexture : register(t0);
// 深度は補間せず読む。補間すると物の縁で前後の距離が混ざり、
// 霧が物の向こうへ漏れたり手前で止まったりするため。
SamplerState g_pointSampler : register(s1)
{
    Filter = MIN_MAG_MIP_POINT;
    AddressU = Clamp;
    AddressV = Clamp;
};
Texture2D g_shadowTexture : register(t1);

// Game/SceneLighting.cpp の VolumetricParameters と並びを合わせる。
cbuffer VolumetricParameters : register(b7)
{
    float4 g_camera;       // カメラ位置, レイマーチ最大距離(m)
    float4 g_cameraRight;  // カメラ右方向, 投影の横倍率
    float4 g_cameraUp;     // カメラ上方向, 投影の縦倍率
    float4 g_cameraForward;// カメラ前方, 投影中心のU
    float4 g_fog0;         // 投影中心のV, 消散係数(1/m), 散乱の強さ,
                           // 環境散乱の強さ
    float4 g_fog1;         // 異方性, 高さの目安(m), 段数,
                           // ソフトシャドウ遮蔽を使うか
    float4 g_fogColor;     // 霧色（環境散乱の色）, アルファ抜きを使うか
    float4 g_dirLight;     // 方向光へ向かう向き, 強さ
    float4 g_dirColor;     // 方向光の色, 合成モード(0=透過率,1=散乱光)
    float4 g_pointPos[5];  // 点光源の位置, 有効距離(m)
    float4 g_pointColor[5];// 点光源の色, 強さ
    float4 g_misc;         // 積分バッファのテクセル幅・高さ,
                           // モノクロ化, 予備
};

// Game/SceneLighting.cpp の SoftShadowParameters と並びを合わせる。
// 方向光の遮蔽を、影の受影と同じ光源空間で判定するために使う。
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
    float4 diffuseColor : COLOR0;
    float2 textureCoord : TEXCOORD0;
};

// Henyey-Greenstein 位相関数。等方散乱で1になるよう 4π を掛けた形。
// 異方性が正なら光源を見込む方向（前方散乱）が明るくなる。
float PhaseFunction(float cosTheta, float anisotropy)
{
    float g = clamp(anisotropy, -0.8f, 0.8f);
    float denominator = 1.0f + g * g - 2.0f * g * cosTheta;
    return (1.0f - g * g) / pow(max(denominator, 0.001f), 1.5f);
}

// 方向光がサンプル点へ届くか。ソフトシャドウの深度と比較する。
// 影範囲の外は遮蔽なしとして扱い、境界では徐々に弱めるため、
// 光の筋が影範囲の縁で急に切れることはない。
float DirectionalVisibility(float3 position)
{
    if (g_fog1.w < 0.5f)
    {
        return 1.0f;
    }
    float3 relative = position - g_shadowCenter.xyz;
    float2 shadowUv = float2(
        dot(relative, g_shadowRight.xyz) / (2.0f * g_shadowRight.w) + 0.5f,
        0.5f - dot(relative, g_shadowUp.xyz) / (2.0f * g_shadowRight.w));
    float receiverDepth = dot(relative, g_shadowForward.xyz) /
                              (2.0f * g_shadowUp.w) + 0.5f;
    float2 edgeDistance = min(shadowUv, 1.0f - shadowUv);
    float edgeFade = saturate(min(edgeDistance.x, edgeDistance.y) * 8.0f);
    if (edgeFade <= 0.001f || receiverDepth < 0.0f ||
        receiverDepth > 1.0f)
    {
        return 1.0f;
    }
    // 段数が多いため1タップで判定し、段ごとの位置のずれで
    // 縁の硬さをならす。バイアスは受影側と同じ考え方で、
    // 自分の面で縞にならない分だけ手前へ寄せる。
    float depthBias = g_shadowForward.w * g_shadowMisc.z * 0.5f /
                      (2.0f * g_shadowUp.w);
    float casterDepth = g_shadowTexture.SampleLevel(
        g_pointSampler, shadowUv, 0.0f).r;
    float visibility = (receiverDepth - depthBias <= casterDepth)
                           ? 1.0f
                           : 0.0f;
    return lerp(1.0f, visibility, edgeFade);
}

float Hash(float2 seed)
{
    return frac(sin(dot(seed, float2(127.1f, 311.7f))) * 43758.5453f);
}

float4 main(PixelInput input) : SV_TARGET
{
    float2 uv = input.textureCoord;
    // 投影倍率と中心はカメラで実際に投影して測った値を使うため、
    // 画角の基準や画面中心のずれに依存せず視線方向が復元できる。
    float3 rayDirection = normalize(
        g_cameraForward.xyz +
        g_cameraRight.xyz * ((uv.x - g_cameraForward.w) * 2.0f /
                             max(g_cameraRight.w, 0.01f)) +
        g_cameraUp.xyz * ((g_fog0.x - uv.y) * 2.0f /
                          max(g_cameraUp.w, 0.01f)));

    float sceneDistance = g_depthTexture.SampleLevel(
                              g_pointSampler, uv, 0.0f).r *
                          g_camera.w;
    float rayLength = min(sceneDistance, g_camera.w);
    if (rayLength <= 0.01f || g_fog0.y <= 0.00001f)
    {
        return float4(0.0f, 0.0f, 0.0f, 1.0f);
    }

    int stepCount = (int)clamp(g_fog1.z, 4.0f, 64.0f);
    // 段の境目が見えないよう、画素ごとに開始位置をずらす。
    // 時間では変えず、静止時にちらつかないようにする。
    float jitter = Hash(uv * float2(1920.0f, 1080.0f));
    float density = g_fog0.y;
    float scatteringStrength = g_fog0.z;
    float3 ambient = g_fogColor.rgb * g_fog0.w;

    float3 inScatter = float3(0.0f, 0.0f, 0.0f);
    float transmittance = 1.0f;
    // 近い所ほど細かく、遠い所ほど粗く進む指数分布の段割り。
    // 同じ段数でも手前の光の筋の形が崩れにくい。
    float previousT = 0.0f;
    [loop]
    for (int i = 0; i < stepCount; ++i)
    {
        float rate = (float)(i + 1) / (float)stepCount;
        float t = rayLength * rate * rate * (3.0f - 2.0f * rate);
        float stepLength = t - previousT;
        float sampleT = previousT + stepLength *
                        (0.25f + 0.5f * jitter);
        previousT = t;
        if (stepLength <= 0.0001f)
        {
            continue;
        }
        float3 position = g_camera.xyz + rayDirection * sampleT;
        // 低い所ほど濃い高さ分布。床付近に霧が溜まり、
        // 高い所のネオンや空は抜けて見える。
        float heightRate = exp(-max(position.y, 0.0f) /
                               max(g_fog1.y, 0.5f));
        float sigma = density * heightRate;
        if (sigma <= 0.000001f)
        {
            continue;
        }
        float stepTransmittance = exp(-sigma * stepLength);

        // この区間へ入る光。環境散乱は霧色そのものが光源になる。
        float3 incident = ambient;
        // 方向光。遮蔽判定で光の筋（ゴッドレイ）が出る。
        float dirCos = dot(rayDirection, g_dirLight.xyz);
        incident += g_dirColor.rgb * g_dirLight.w *
                    PhaseFunction(dirCos, g_fog1.x) *
                    DirectionalVisibility(position) *
                    scatteringStrength;
        // 点光源（非常灯・端末・反応炉・警告灯）。距離の二乗に
        // 近い減衰と有効距離の窓で、光源のまわりだけが滲む。
        [unroll]
        for (int lightIndex = 0; lightIndex < 5; ++lightIndex)
        {
            float3 toLight = g_pointPos[lightIndex].xyz - position;
            float lightDistance = length(toLight);
            float range = max(g_pointPos[lightIndex].w, 0.5f);
            float rangeFade = saturate(1.0f - lightDistance / range);
            if (rangeFade <= 0.001f ||
                g_pointColor[lightIndex].w <= 0.001f)
            {
                continue;
            }
            float pointCos = dot(rayDirection,
                                 toLight / max(lightDistance, 0.001f));
            float attenuation = rangeFade * rangeFade * 3.0f /
                (1.0f + 0.06f * lightDistance * lightDistance);
            incident += g_pointColor[lightIndex].rgb *
                        g_pointColor[lightIndex].w * attenuation *
                        PhaseFunction(pointCos, g_fog1.x) *
                        scatteringStrength;
        }

        // 区間の散乱を積分する。区間内の透過率の変化まで含めた
        // 形で、段が粗くても濃さが段数で変わらない。
        float scatterWeight = transmittance *
                              (1.0f - stepTransmittance);
        inScatter += incident * scatterWeight;
        transmittance *= stepTransmittance;
        if (transmittance < 0.01f)
        {
            break;
        }
    }
    return float4(inScatter, transmittance);
}
