// ボリュメトリック用合成ピクセルシェーダー。
// レイマーチ結果（RGB=散乱光、A=透過率）を世界像へ重ねる。
// 乗算で世界像を透過率の分だけ減衰させ、加算で散乱光を足す
// 2回描きで、「世界像 × 透過率 + 散乱光」を作る。
// コンパイル: fxc /T ps_5_0 /E main /Fo volumetric_combine_ps.pso volumetric_combine_ps.hlsl
// .pso が無い場合はゲーム側の従来の距離霧へ自動で戻る。
//
// 低解像度バッファを拡大するため、物の縁で霧がにじまないよう
// 透過率の近い画素だけを混ぜる両側フィルタ（バイラテラル）で
// 読み上げる。透過率が大きく違う画素は物の前後を表すため除く。

SamplerState g_sampler : register(s0);
Texture2D g_texture : register(t0);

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

struct PixelInput
{
    float4 diffuseColor : COLOR0;
    float2 textureCoord : TEXCOORD0;
};

float4 SampleVolumetric(float2 uv)
{
    float4 center = g_texture.Sample(g_sampler, uv);
    float4 result = center * 2.0f;
    float weightSum = 2.0f;
    float2 offsets[4] =
    {
        float2(g_misc.x, 0.0f), float2(-g_misc.x, 0.0f),
        float2(0.0f, g_misc.y), float2(0.0f, -g_misc.y),
    };
    [unroll]
    for (int i = 0; i < 4; ++i)
    {
        float4 sampleValue = g_texture.Sample(g_sampler, uv + offsets[i]);
        float weight = exp(-abs(sampleValue.a - center.a) * 24.0f);
        result += sampleValue * weight;
        weightSum += weight;
    }
    return result / weightSum;
}

float4 main(PixelInput input) : SV_TARGET
{
    float4 volumetric = SampleVolumetric(input.textureCoord);
    if (g_dirColor.w < 0.5f)
    {
        // 透過率の乗算。遠い物ほど霧に沈む指数霧の減衰。
        float transmittance = saturate(volumetric.a);
        return float4(transmittance, transmittance, transmittance,
                      1.0f);
    }
    float3 inScatter = max(volumetric.rgb, 0.0f);
    if (g_misc.z > 0.5f)
    {
        // WIPEOUT中は散乱光もモノクロにし、色が戻って見えないようにする。
        float luminance = dot(inScatter,
                              float3(0.299f, 0.587f, 0.114f));
        inScatter = float3(luminance, luminance, luminance);
    }
    return float4(inScatter, 1.0f);
}
