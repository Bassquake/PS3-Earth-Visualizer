// GAMMA in INTERACT.mnu, as a display curve over the finished picture. Drawn with tone.vert.
[[vk::combinedImageSampler]] Texture2D<float4> picture : register(t0, space2);
[[vk::combinedImageSampler]] SamplerState picture_sampler : register(s0, space2);

cbuffer FragmentParams : register(b0, space3)
{
    float4 params;   // 1 / gamma
};

float4 main([[vk::location(0)]] float2 uv : TEXCOORD0) : SV_Target0
{
    return float4(pow(saturate(picture.Sample(picture_sampler, uv).rgb), params.x), 1.0);
}