Texture2D<uint> sourceImage : register(t0);
RWTexture2D<uint> destinationImage : register(u0);
cbuffer TileRegion : register(b0) {
    uint2 sourceOrigin;
    uint2 destinationOrigin;
    uint2 tileExtent;
    uint2 extent;
    uint2 phase;
    uint indexed;
    uint padding;
    uint4 palette[64];
};
[numthreads(8, 8, 1)]
void CS(uint3 id : SV_DispatchThreadID) {
    if (any(id.xy >= extent)) return;
    uint2 samplePosition = sourceOrigin + (id.xy + phase) % tileExtent;
    uint pixel = sourceImage.Load(int3(samplePosition, 0));
    if (indexed != 0) pixel = palette[pixel >> 2][pixel & 3];
    destinationImage[destinationOrigin + id.xy] = pixel;
}
