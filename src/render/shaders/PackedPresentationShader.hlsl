// Convert exact packed channels to the same UNORM format as the software upload.
// The existing presentation shader and sampler perform the final scaling.
Texture2D<uint> image : register(t0);
float4 PS(float4 position : SV_Position) : SV_Target {
    uint color = image.Load(int3(int2(position.xy), 0));
    return float4((color >> 16) & 255, (color >> 8) & 255, color & 255, color >> 24) / 255.0;
}
