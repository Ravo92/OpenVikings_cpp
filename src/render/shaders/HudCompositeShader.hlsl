Texture2D<uint> foregroundImage : register(t0);
RWTexture2D<uint> destinationImage : register(u0);
cbuffer HudCompositeRegion : register(b0) {
    uint2 origin;
    uint2 extent;
    uint colourKey;
    uint3 padding;
    uint4 palette[64];
};
[numthreads(8, 8, 1)]
void CS(uint3 id : SV_DispatchThreadID) {
    if (any(id.xy >= extent)) return;
    uint foreground = foregroundImage.Load(int3(id.xy, 0));
    uint2 position = origin + id.xy;
    if (colourKey < 256) {
        if (foreground != colourKey)
            destinationImage[position] = palette[foreground >> 2][foreground & 3];
        return;
    }
    uint inverseCoverage = foreground >> 24;
    if (inverseCoverage == 255) return;

    uint background = destinationImage[position];
    uint result = (((background >> 24) * inverseCoverage) / 255) << 24;

    for (uint shift = 0; shift < 24; shift += 8) {
        uint front = (foreground >> shift) & 255;
        uint back = (background >> shift) & 255;
        result |= min(255u, front + back * inverseCoverage / 255) << shift;
    }

    destinationImage[position] = result;
}
