Texture2D<uint> sourceImage : register(t0);
RWTexture2D<uint> destinationImage : register(u0);
cbuffer CopyRegion : register(b0) {
    int2 sourceOrigin;
    int2 destinationOrigin;
    uint2 extent;
    uint sharedRoot;
    uint packedPairs;
};
[numthreads(8, 8, 1)]
void CS(uint3 id : SV_DispatchThreadID) {
    if (id.x >= extent.x || id.y >= extent.y) return;
    int2 position = int2(id.xy);
    int2 samplePosition = sourceOrigin + position * 2;
    if (sharedRoot != 0) {
        // Read from a snapshot, tracing pixels already written by the original row-major loop.
        // The optimized 16-bit loop reads both samples of a pair before storing either.
        // Each step moves to an earlier write in the same destination rectangle.
        int2 writePosition = position;
        for (;;) {
            int2 previous = samplePosition - destinationOrigin;
            if (any(previous < 0) || any(previous >= int2(extent))) break;
            int firstColumn = packedPairs != 0 ? (writePosition.x & ~1) : writePosition.x;
            if (previous.y > writePosition.y || (previous.y == writePosition.y && previous.x >= firstColumn)) break;
            writePosition = previous;
            samplePosition = sourceOrigin + writePosition * 2;
        }
        samplePosition -= sourceOrigin;
    }
    destinationImage[destinationOrigin + position] = sourceImage.Load(int3(samplePosition, 0));
}
