// What glows in the picture, and in alpha its brightness before tone mapping, at half the width and height.
// The same as Sony's GlareSourcePre followed by BloomCone, but without a full-size picture in between, which is slow
// on a phone.
[[vk::combinedImageSampler]] Texture2D<float4> picture : register(t0, space2);
[[vk::combinedImageSampler]] SamplerState picture_sampler : register(s0, space2);

cbuffer FragmentParams : register(b0, space3)
{
    float4 params;   // exposure, 1 / white level squared, and a quarter of a pixel of the result
};

float4 main([[vk::location(0)]] float2 uv : TEXCOORD0) : SV_Target0
{
    float4 sum = 0.0;
    for (int y = 0; y < 2; y++)
        for (int x = 0; x < 2; x++)
        {
            float4 c = picture.SampleLevel(picture_sampler, uv + (float2(x, y) * 2.0 - 1.0) * params.zw, 0.0);
            float3 before = 1.0 - c.rgb;
            before = sqrt(max((before - c.rgb * before) + 4.0 * c.rgb * params.y, 0.0));
            before = (c.rgb + before - 1.0) / (2.0 * params.y);
            sum += float4(c.rgb * c.a * 8.0, dot(before, float3(0.27, 0.67, 0.06)) / params.x);
        }
    return sum / 4.0;
}
