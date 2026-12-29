// Text and buttons, drawn over the picture.
[[vk::combinedImageSampler]] Texture2D<float4> picture : register(t0, space2);
[[vk::combinedImageSampler]] SamplerState picture_sampler : register(s0, space2);

float4 main([[vk::location(0)]] float2 uv : TEXCOORD0) : SV_Target0
{
    float4 c = picture.Sample(picture_sampler, uv);
    return float4(c.rgb * c.a, c.a);
}
