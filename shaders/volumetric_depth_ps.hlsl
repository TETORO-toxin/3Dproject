// ボリュメトリック用カメラ深度ピクセルシェーダー。
// カメラから見た不透明物の実距離を、最大距離で割った値として
// 浮動小数点の描画先へ記録する。レイマーチはこの距離で止まるため、
// 霧は物の手前だけに積もり、壁の向こうへ漏れない。
// コンパイル: fxc /T ps_5_0 /E main /Fo volumetric_depth_ps.pso volumetric_depth_ps.hlsl
// .pso が無い場合はゲーム側の従来の距離霧へ自動で戻る。
//
// テクスチャは DxLib がステージ0へディフューズマップを設定する。
// 髪の板ポリゴン等の抜き部分が四角い板として霧を止めないよう、
// アルファの低い部分は深度へ書かない。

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
    float4 clipPosition : SV_POSITION;
    float2 texCoord : TEXCOORD0;
    float3 worldPosition : TEXCOORD1;
    float3 worldNormal : NORMAL0;
    float4 diffuse : COLOR0;
};

float4 main(PixelInput input) : SV_TARGET
{
    if (g_fogColor.w > 0.5f)
    {
        float alpha = g_texture.Sample(g_sampler, input.texCoord).a *
                      input.diffuse.a;
        if (alpha < 0.35f)
        {
            discard;
        }
    }
    float distance = length(input.worldPosition - g_camera.xyz);
    float normalized = saturate(distance / max(g_camera.w, 1.0f));
    return float4(normalized, normalized, normalized, 1.0f);
}
