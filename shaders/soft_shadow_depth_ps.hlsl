// ソフトシャドウ用深度ピクセルシェーダー。
// 光源側から見た深度を浮動小数点の描画先へ記録する。
// コンパイル: fxc /T ps_5_0 /E main /Fo soft_shadow_depth_ps.pso soft_shadow_depth_ps.hlsl
// .pso が無い場合はゲーム側の従来シャドウマップへ自動で戻る。
//
// テクスチャは DxLib がステージ0へディフューズマップを設定する。
// 髪の板ポリゴン等の抜き部分が四角い影にならないよう、
// アルファの低い部分は深度へ書かない。

SamplerState g_sampler : register(s0);
Texture2D g_texture : register(t0);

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
    float3 relative = input.worldPosition - g_shadowCenter.xyz;
    float depth = dot(relative, g_shadowForward.xyz) /
                      (2.0f * g_shadowUp.w) + 0.5f;
    return float4(depth, depth, depth, 1.0f);
}
