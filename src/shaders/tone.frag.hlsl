// Exposure and tone mapping. Colours above 1 are kept, because the glow is made from them: the sun depends on it.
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
    c = max(c - 0.02, 0.0);   // the darkest parts are a little darker than this curve in a video from a PS3
    return float4(c, max(pixel.a, 0.0));   // alpha is the strength of the glow, and can be above 1
}
