struct Vertex { int4 xyuv; int4 lighting; };
struct Row { int x; int width; int2 attributes[6]; };
StructuredBuffer<Row> rows : register(t0);
Buffer<uint> texels : register(t1);
Buffer<uint> coverage : register(t2);
Buffer<uint> palette : register(t3);
RWTexture2D<uint> output : register(u0);
struct Command {
    uint baseRow, rowCount, firstY, mode;
    uint4 masks;
    uint4 shifts;
    int4 origin;
    Vertex vertices[3];
};
StructuredBuffer<Command> commands : register(t4);
cbuffer Dispatch : register(b0) {
    Command singleCommand;
};

// Batched kernels use the first constant word as the command array offset.
// Each command in the array retains its original scanline base.
int advance(int value, int delta, uint pixel) { return asint(asuint(value) + asuint(delta) * pixel); }
uint shadeChannel(uint color, int light, int delta, uint pixel) {
    int packed = clamp(advance((light << 16) >> 16, (delta << 16) >> 16, pixel), -32768, 32767);
    return min((((color >> 4) * asuint(packed)) & 65535u) >> 7, 255u);
}
void shade(Row row, uint3 id, Command cmd) {
    if (id.x >= (uint)max(row.width, 0)) return;
    bool vertexColor = (cmd.mode & 1) != 0, alpha = (cmd.mode & 2) != 0, simd = (cmd.mode & 4) != 0;
    int u = advance(row.attributes[0].x, row.attributes[0].y, id.x);
    int v = advance(row.attributes[1].x, row.attributes[1].y, id.x);
    uint offset = simd ? (asuint(u) >> 16) | ((asuint(v) >> 16) << 8) : asuint((v >> 8) & ~255) + asuint(u >> 16);
    uint color = palette[texels[offset]];
    uint2 position = uint2(row.x + id.x, cmd.firstY + id.y) + uint2(cmd.origin.xy);
    uint old = alpha ? output[position] : 0;
    uint a = alpha ? coverage[offset] : 0;
    uint result = 0;
    int light = advance(row.attributes[2].x >> 7, row.attributes[2].y >> 7, id.x);
    for (uint i = 0; i < (simd ? 4u : 3u); ++i) {
        uint c = (color >> (i * 8)) & 255;
        uint channel;
        if (simd) {
            channel = shadeChannel(c, row.attributes[2].x >> 12, row.attributes[2].y >> 12, id.x);
            if (alpha) channel = min(channel * a + ((old >> (i * 8)) & 255) * (256 - a), 65535u) >> 8;
            result |= channel << (i * 8);
        } else {
            uint product = c * asuint(light);
            channel = product >> 16;
            if (vertexColor) {
                int vertex = advance(row.attributes[5 - i].x >> 8, row.attributes[5 - i].y >> 8, id.x);
                channel = min((channel * asuint(vertex)) >> 15, 255u);
                if (alpha) channel = ((((old & cmd.masks[i]) >> (cmd.shifts[i] & 31)) * (255 - a)) + channel * a) >> 8;
                result |= channel << (cmd.shifts[i] & 31);
            } else if (alpha) {
                uint packed = asuint(light) > 65536 ? (channel > 255 ? cmd.masks[i] : channel << (cmd.shifts[i] & 31)) : product >> ((16 - cmd.shifts[i]) & 31);
                uint blended = ((old & cmd.masks[i]) * (255 - a) + packed * a) >> 8;
                if (i != 0) blended &= cmd.masks[i];
                result += blended;
            } else if (asuint(light) > 65536) {
                result |= channel > 255 ? cmd.masks[i] : channel << (cmd.shifts[i] & 31);
            } else {
                result |= channel << (cmd.shifts[i] & 31);
            }
        }
    }
    output[position] = result;
}

[numthreads(64, 1, 1)]
void CS(uint3 id : SV_DispatchThreadID) {
    shade(rows[singleCommand.baseRow + id.y], id, singleCommand);
}

[numthreads(64, 1, 1)]
void CSBatch(uint3 id : SV_DispatchThreadID) {
    Command cmd = commands[singleCommand.baseRow + id.z];
    if (id.y < cmd.rowCount) shade(rows[cmd.baseRow + id.y], id, cmd);
}

// Match MakeEdge and StoreRow, including signed truncation BEFORE multiplication.
// Each lane computes one component of the two edges for its group's scanline.
groupshared int2 edges[7];
groupshared Row rasterRow;

int divideSigned(int value, int positiveDivisor) {
    uint magnitude = value < 0 ? 0u - asuint(value) : asuint(value);
    uint quotient = magnitude / (uint)max(positiveDivisor, 1);
    return asint(value < 0 ? 0u - quotient : quotient);
}

int interpolate(int start, int end, int dy, int stepY) {
    int delta = divideSigned(asint((asuint(end) - asuint(start)) << 16), dy);
    return advance(asint(asuint(start) << 16), delta, asuint(stepY));
}

// Ground cache mask layout matches GroundLight. Resolve before edge
// interpolation so partially explored triangles retain the original gradient.
int resolveLight(int packed) {
    int value = packed & 255;
    if ((packed & 256) != 0) value = 0;
    else if (value != 0 && (packed & 512) != 0)
        value = (packed & 1024) != 0 ? clamp((value * 3) >> 1, 160, 255) : clamp(int(uint(value) * 2u / 5u), 0, 100);
    return (packed & 2048) != 0 ? max(value, 5) : value;
}

int component(Vertex v, uint lane) {
    return lane < 3 ? v.xyuv[(lane == 0 ? 0 : lane + 1) & 3] : v.lighting[(lane - 3) & 3];
}

void rasterize(uint3 id, uint lane, Command cmd, bool padded) {
    if (lane < 7) {
        int y = int(cmd.firstY + id.y);
        Vertex a = cmd.vertices[0], b = cmd.vertices[1], c = cmd.vertices[2];
        int va = component(a, lane), vb = component(b, lane), vc = component(c, lane);
        if (lane == 3 && (va & 65536) != 0) {
            va = resolveLight(va);
            vb = resolveLight(vb);
            vc = resolveLight(vc);
        }
        int longer = interpolate(va, vc, c.xyuv.y - a.xyuv.y, y - a.xyuv.y);
        int shorter = y < b.xyuv.y
            ? interpolate(va, vb, b.xyuv.y - a.xyuv.y, y - a.xyuv.y)
            : interpolate(vb, vc, c.xyuv.y - b.xyuv.y, y - b.xyuv.y);
        edges[lane] = cmd.origin.w != 0 ? int2(shorter, longer) : int2(longer, shorter);
    }
    GroupMemoryBarrierWithGroupSync();
    int2 bounds = edges[0] >> 16;
    int width = bounds.y - bounds.x;
    int left = max(0, bounds.x);
    if (lane == 0) {
        rasterRow.x = left;
        rasterRow.width = min(cmd.origin.z, bounds.y) - left;
    }
    if (lane > 0 && lane < 7) {
        int2 values = edges[lane];
        int delta = divideSigned(asint(asuint(values.y) - asuint(values.x)), width);
        rasterRow.attributes[lane - 1] = int2(advance(values.x, delta, uint(left - bounds.x)), delta);
    }
    GroupMemoryBarrierWithGroupSync();
    // Padded rows must still participate in both group barriers.
    if (!padded || id.y < cmd.rowCount) shade(rasterRow, id, cmd);
}

[numthreads(64, 1, 1)]
void CSTriangle(uint3 id : SV_DispatchThreadID, uint lane : SV_GroupIndex) {
    rasterize(id, lane, singleCommand, false);
}

[numthreads(64, 1, 1)]
void CSTriangleBatch(uint3 id : SV_DispatchThreadID, uint lane : SV_GroupIndex) {
    rasterize(id, lane, commands[singleCommand.baseRow + id.z], true);
}
