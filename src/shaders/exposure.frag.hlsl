// The second exposure table: blue unchanged, and in alpha how strongly a surface of that brightness glows.
// Drawn over the whole table with tone.vert whenever the exposure changes.
cbuffer FragmentParams : register(b0, space3)
{
    float4 params;   // exposure, white level, glow threshold, table size
};

float4 main([[vk::location(0)]] float2 uv : TEXCOORD0, float4 position : SV_Position) : SV_Target0
{
    float2 texel = floor(position.xy);
    texel = lerp(texel, -1.0, step(params.w - 1.0, texel));   // the last row and column stand for texel -1
    float2 value = (texel + 0.5) / 8.0;                       // blue, and the greater of red and green
    float c = max(0.0, max(value.x, value.y)) * params.x;
    c = min(1.0, c * (1.0 + c / (params.y * params.y)) / (1.0 + c));
    return float4(0.0, 0.0, value.x, max(0.0, c - params.z) / 8.0);
}