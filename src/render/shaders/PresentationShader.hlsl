// The game renderer supplies one opaque image. A fullscreen triangle
// presents it without changing the monitor mode or the game's pixel formats.
Texture2D image : register(t0);
SamplerState imageSampler : register(s0);
struct Vertex { float4 position : SV_Position; float2 uv : TEXCOORD0; };
Vertex VS(uint id : SV_VertexID) {
    Vertex v;
    v.uv = float2((id << 1) & 2, id & 2);
    v.position = float4(v.uv * float2(2, -2) + float2(-1, 1), 0, 1);
    return v;
}
float4 PS(Vertex v) : SV_Target { return float4(image.Sample(imageSampler, v.uv).rgb, 1); }
float4 HudPS(Vertex v) : SV_Target {
    float4 color = image.Sample(imageSampler, v.uv);
    return float4(color.rgb, 1 - color.a);
}
