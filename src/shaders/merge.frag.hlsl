// Adds the glow to the picture, as Sony's ToneMerge does, for targets that turn light into sRGB themselves. A headset wants
// those. Our picture is made for a screen already, so this undoes that first.
[[vk::combinedImageSampler]] Texture2D<float4> picture : register(t0, space2);
[[vk::combinedImageSampler]] SamplerState picture_sampler : register(s0, space2);
[[vk::combinedImageSampler]] Texture2D<float4> glow : register(t1, space2);
[[vk::combinedImageSampler]] SamplerState glow_sampler : register(s1, space2);

cbuffer FragmentParams : register(b0, space3)
{
    float4 params;   // strength of the glow, the size of a pixel, and how much to smooth edges, from 0 to 2
};

float3 pixel(float2 uv) { return saturate(picture.SampleLevel(picture_sampler, uv, 0.0).rgb); }
float light(float2 uv) { return dot(pixel(uv), float3(0.299, 0.587, 0.114)); }

// Smooths jagged edges in the finished picture, in the way of Timothy Lottes' FXAA. Earth's bright rim is made by a shader, so
// more samples for each pixel do not smooth it. Colours are cut off at 1 before they are mixed, or white would stay jagged.
float3 smoothed(float2 uv)
{
    const float reach[9] = { 1, 2, 3, 4, 5, 7, 10, 14, 20 };
    float2 px = params.yz;
    float3 here = pixel(uv);
    float m = dot(here, float3(0.299, 0.587, 0.114));
    float n = light(uv - float2(0, px.y)), s = light(uv + float2(0, px.y)), w = light(uv - float2(px.x, 0)), e = light(uv + float2(px.x, 0));
    float most = max(m, max(max(n, s), max(w, e))), least = min(m, min(min(n, s), min(w, e)));
    if (most - least < max(0.06, most * (params.w > 1 ? 0.063 : 0.125))) return here;   // so that faint stars stay as they are

    float nw = light(uv - px), se = light(uv + px), ne = light(uv + float2(px.x, -px.y)), sw = light(uv + float2(-px.x, px.y));
    bool flat = abs(nw + sw - 2 * w) + 2 * abs(n + s - 2 * m) + abs(ne + se - 2 * e) >=
                abs(nw + ne - 2 * n) + 2 * abs(w + e - 2 * m) + abs(sw + se - 2 * s);   // the edge runs from left to right
    float a = flat ? n : w, b = flat ? s : e;
    bool before = abs(a - m) >= abs(b - m);                 // it is above, or to the left
    float2 across = (flat ? float2(0, px.y) : float2(px.x, 0)) * (before ? -1 : 1), along = flat ? float2(px.x, 0) : float2(0, px.y);
    float middle = 0.5 * ((before ? a : b) + m), limit = 0.25 * max(abs(a - m), abs(b - m));

    // How far it is to where the edge ends on both sides, and what is there
    float2 far = 0, change = 0;
    for (int side = 0; side < 2; side++)
        for (int i = 0; i < 9; i++)
        {
            float2 at = uv + along * (side ? reach[i] : -reach[i]);
            float c = 0.5 * (light(at) + light(at + across)) - middle;
            if (side) { far.y = reach[i]; change.y = c; } else { far.x = reach[i]; change.x = c; }
            if (abs(c) >= limit) break;
        }
    float ends = far.x < far.y ? change.x : change.y;
    float mix = (m < middle) == (ends < 0) ? 0.0 : 0.5 - min(far.x, far.y) / (far.x + far.y);
    // Slanted edges have no long steps. How much a pixel differs from all of those around it finds them.
    float around = (2 * (n + s + w + e) + nw + ne + sw + se) / 12;
    float odd = smoothstep(0.0, 1.0, saturate(abs(around - m) / (most - least)));
    return lerp(here, pixel(uv + across), max(mix, params.w > 1 ? odd * 0.5 : min(odd * odd * 0.75, 0.5)));
}

float4 main([[vk::location(0)]] float2 uv : TEXCOORD0) : SV_Target0
{
    float3 shown = params.w > 0 ? smoothed(uv) : picture.SampleLevel(picture_sampler, uv, 0.0).rgb;
    float3 c = saturate(shown + glow.Sample(glow_sampler, uv).rgb * params.x);
    float3 low = c / 12.92, high = pow((c + 0.055) / 1.055, 2.4);
    return float4(lerp(high, low, step(c, 0.04045)), 1.0);
}
