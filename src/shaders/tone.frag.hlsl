// Exposure and tone mapping. GAMMA is 1 in INTERACT.mnu, so there is no display curve.
[[vk::combinedImageSampler]] Texture2D<float4> hdr : register(t0, space2);
[[vk::combinedImageSampler]] SamplerState hdr_sampler : register(s0, space2);

cbuffer FragmentParams : register(b0, space3)
{
    float4 params;   // exposure, white level
};

float4 main([[vk::location(0)]] float2 uv : TEXCOORD0) : SV_Target0
{
    float4 pixel = hdr.Sample(hdr_sampler, uv);
    float3 c = max(pixel.rgb, 0.0) * params.x;
    c = c * (1.0 + c / (params.y * params.y)) / (1.0 + c);
    return saturate(float4(c, pixel.a));   // alpha is the strength of the glow
}
