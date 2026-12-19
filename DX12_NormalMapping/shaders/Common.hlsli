// 頂点シェーダー / ピクセルシェーダー共通の定義

cbuffer ObjectConstants : register(b0)
{
    float4x4 gWorld;
    float4x4 gViewProj;
    float4   gLightDirWS;   // xyz: ライトへ向かう方向 (ワールド空間)
    float4   gCameraPosWS;  // xyz: カメラ位置 (ワールド空間)
    float4   gLightColor;   // rgb: ライト色
    uint     gMode;         // 0: 法線マップ, 1: 頂点法線のみ, 2: 法線の可視化
    float    gNormalStrength;
    float2   gUVScale;
};

struct VSInput
{
    float3 position : POSITION;
    float3 normal   : NORMAL;
    float4 tangent  : TANGENT;   // w = 従法線の符号
    float2 uv       : TEXCOORD0;
};

struct VSOutput
{
    float4 positionCS : SV_Position;
    float3 positionWS : POSITION_WS;
    float3 normalWS   : NORMAL;
    float4 tangentWS  : TANGENT;
    float2 uv         : TEXCOORD0;
};
