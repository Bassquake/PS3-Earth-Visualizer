// One triangle that covers the screen.
void main(uint id : SV_VertexID, [[vk::location(0)]] out float2 uv : TEXCOORD0, out float4 position : SV_Position)
{
    uv = float2((id << 1) & 2, id & 2);
    position = float4(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0, 0.0, 1.0);
}
