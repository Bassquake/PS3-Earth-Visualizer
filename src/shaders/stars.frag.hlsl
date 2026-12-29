// Makes the stars wider for pictures with few pixels, where they would otherwise be only a dim pixel or two.
[[vk::combinedImageSampler]] Texture2D<float4> stars : register(t0, space2);
[[vk::combinedImageSampler]] SamplerState stars_sampler : register(s0, space2);

cbuffer FragmentParams : register(b0, space3)
{
    float4 params;   // how many times as wide, from 1 to 2, and the size of a texel
};

float4 main([[vk::location(0)]] float2 uv : TEXCOORD0) : SV_Target0
{
    float3 light = 0.0;
    for (int y = -1; y <= 1; y++)
        for (int x = -1; x <= 1; x++)
        {
            float2 at = clamp(uv + float2(x, y) * params.y, 0.5 * params.y, 1.0 - 0.5 * params.y);
            light = max(light, stars.SampleLevel(stars_sampler, at, 0.0).rgb * saturate(1.0 - length(float2(x, y)) / params.x));
        }
    return float4(light, 1.0);
}
