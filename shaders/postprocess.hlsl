// ポストプロセス用ピクセルシェーダーのサンプル。
// ビネットと色補正だけを行う安全な内容にしてある。
//
// DxLibが読み込むのはコンパイル済みの .pso バイナリで、この .hlsl は
// そのままでは読み込めない。Windowsで次のようにコンパイルして、
// 同じフォルダへ postprocess.pso として置く。
//   fxc /T ps_5_0 /E main /Fo postprocess.pso postprocess.hlsl
// fxc.exe はWindows SDKに含まれる。コンパイル方法と定数バッファの
// レイアウトが実機で合うかは、Windows実機での確認が必要。

SamplerState g_sampler : register(s0);
Texture2D g_texture : register(t0);

cbuffer PostProcessParameters : register(b0)
{
    float g_strength;   // 色補正の強さ
    float g_threshold;  // 明るい部分を持ち上げるしきい値
    float g_vignette;   // ビネットの強さ
    float g_time;       // 経過秒
    float4 g_tintColor; // 色補正の色（RGB）
};

struct PixelInput
{
    float4 diffuseColor : COLOR0;
    float2 textureCoord : TEXCOORD0;
};

float4 main(PixelInput input) : SV_TARGET
{
    float4 color = g_texture.Sample(g_sampler, input.textureCoord);
    color *= input.diffuseColor;

    // 色補正。強さ0で元の色に戻る。
    float3 tinted = color.rgb * g_tintColor.rgb;
    color.rgb = lerp(color.rgb, tinted, saturate(g_strength));

    // しきい値を超えた明るい部分だけを少し持ち上げる。
    float luminance = dot(color.rgb, float3(0.299f, 0.587f, 0.114f));
    float highlight = smoothstep(g_threshold, 1.0f, luminance);
    color.rgb += highlight * g_strength * 0.15f;

    // ビネット。四隅を落として中央へ視線を集める。
    float2 centered = input.textureCoord - 0.5f;
    float vignette = 1.0f - dot(centered, centered) * g_vignette;
    color.rgb *= saturate(vignette);

    return color;
}
