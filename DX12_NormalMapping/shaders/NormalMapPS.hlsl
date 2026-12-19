#include "Common.hlsli"

Texture2D    gAlbedoMap : register(t0);
Texture2D    gNormalMap : register(t1);
SamplerState gSampler   : register(s0);

float4 main(VSOutput input) : SV_Target
{
    const float3 albedo = gAlbedoMap.Sample(gSampler, input.uv).rgb; // sRGB -> リニアは自動変換

    // ---- 接線空間 (TBN) の構築 ----
    // 補間で崩れた直交性を Gram-Schmidt で回復する
    const float3 N = normalize(input.normalWS);
    const float3 T = normalize(input.tangentWS.xyz - dot(input.tangentWS.xyz, N) * N);
    const float3 B = cross(N, T) * input.tangentWS.w;

    // ---- 法線マップのサンプリング ----
    float3 normalTS = gNormalMap.Sample(gSampler, input.uv).xyz * 2.0f - 1.0f;
    normalTS.xy *= gNormalStrength;
    normalTS = normalize(normalTS);

    // 接線空間 -> ワールド空間
    float3 normalWS = normalize(normalTS.x * T + normalTS.y * B + normalTS.z * N);

    if (gMode == 1)
    {
        normalWS = N; // 法線マップを使わない (比較用)
    }
    else if (gMode == 2)
    {
        // ワールド法線を色として表示 (sRGB RT なのでリニアに戻してから出力)
        const float3 c = saturate(normalWS * 0.5f + 0.5f);
        return float4(pow(c, 2.2f), 1.0f);
    }

    // ---- Blinn-Phong ライティング ----
    const float3 L = normalize(gLightDirWS.xyz);
    const float3 V = normalize(gCameraPosWS.xyz - input.positionWS);
    const float3 H = normalize(L + V);

    // 幾何法線で裏側を向いた面を暗くし、法線マップによる不自然な明るさを抑える
    const float selfShadow = saturate(dot(N, L) * 4.0f);

    const float NdotL    = saturate(dot(normalWS, L));
    const float specular = pow(saturate(dot(normalWS, H)), 48.0f) * 0.4f;

    // 半球ライティングによる環境光
    const float3 skyColor    = float3(0.30f, 0.34f, 0.42f);
    const float3 groundColor = float3(0.10f, 0.08f, 0.07f);
    const float3 ambient     = albedo * lerp(groundColor, skyColor, normalWS.y * 0.5f + 0.5f) * 0.5f;

    const float3 color = ambient + (albedo * NdotL + specular) * gLightColor.rgb * selfShadow;
    return float4(color, 1.0f);
}
