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
    float light = max(0.0, max(value.x, value.y)) * params.x, c = light;
    c = c * (1.0 + c / (params.y * params.y)) / (1.0 + c);
    // Only what is above a start glows. The numbers are matched to videos of 15 shots on a PS3; Sony's own table is not known.
    float start = 0.7 * max(params.z, 0.05) + 0.13;
    // Strong orange, as in the haze at sunset, glows from the lowest start on. This is matched to a video of shot 1.
    start = lerp(start, 0.165, smoothstep(0.5, 0.8, 1.0 - value.x / max(value.y, 0.001)));
    // Above 1 it rises steeply at the low white level of shots 8 to 8b, where the thin crescent glows more than the sun.
    // Other shots do not show this. Both are matched to videos.
    float rise = pow(max(min(c, light), 1.0), 3.1 * smoothstep(0.0, 1.0, (1.4 - params.y) / 0.25));
    return float4(0.0, 0.0, value.x, max(0.0, 2.5 * (c - start) / max(c, 0.001)) * rise / 8.0);
}