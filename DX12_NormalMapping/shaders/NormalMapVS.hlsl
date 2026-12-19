#include "Common.hlsli"

VSOutput main(VSInput input)
{
    VSOutput output;

    // DirectXMath と同じ「行ベクトル × 行列」の順で掛ける
    // (C++ 側で転置して渡しているので、HLSL 上の行列は XMMATRIX と同じ意味になる)
    const float4 positionWS = mul(float4(input.position, 1.0f), gWorld);
    output.positionWS = positionWS.xyz;
    output.positionCS = mul(positionWS, gViewProj);

    // ワールド行列は回転 + 均一スケールのみなので、そのまま法線・接線の変換に使える
    output.normalWS     = mul(input.normal, (float3x3)gWorld);
    output.tangentWS    = float4(mul(input.tangent.xyz, (float3x3)gWorld), input.tangent.w);
    output.uv           = input.uv * gUVScale;

    return output;
}
