struct Pixel { uint value; int runX; };
struct DrawCommand {
    int4 placed;
    int4 clipped;
    uint4 options;
    uint4 offsets;
    uint4 masks;
};
StructuredBuffer<Pixel> image : register(t0);
Buffer<uint> colors : register(t1);
StructuredBuffer<DrawCommand> commands : register(t2);
StructuredBuffer<uint2> ranges : register(t3);
Buffer<uint> indices : register(t4);
StructuredBuffer<Pixel> snapshotImage : register(t5);
RWTexture2D<uint> target : register(u0);
cbuffer Frame : register(b0) {
    int4 dirty;
    uint4 tiles; // tile origin X/Y, column count, bitmap height
    int4 origin; // root texture offset XY, span range base Z, optional column bounds base + 1 in W
    uint4 rightShifts;
    uint4 leftShifts;
};
uint scale(uint color, uint factor) {
    uint half = factor >> 1;
    uint repeated = half | (half >> 16) | (half << 16);
    uint result = 0;
    for (uint i = 0; i < 4; ++i) {
        uint product = (((color >> (i * 8)) & 255) * ((repeated >> ((i & 1) * 16)) & 65535)) & 65535;
        result |= min(product >> 6, 255u) << (i * 8);
    }
    return result;
}
uint blend(uint old, uint color, uint a, bool fourth) {
    uint result = 0;
    for (uint i = 0; i < (fourth ? 4u : 3u); ++i)
        result |= (((((old >> (i * 8)) & 255) * (256 - a)) + (((color >> (i * 8)) & 255) * a)) >> 8) << (i * 8);
    return result;
}
uint compose(uint old, int2 position, DrawCommand command) {
    if (command.options.x == 7) return command.options.y;
    if (command.options.x == 16) {
        uint2 samplePosition = uint2(position - command.placed.xy) % uint2(command.placed.zw);
        return snapshotImage[command.offsets.x + samplePosition.y * (uint)command.placed.z + samplePosition.x].value;
    }
    if (command.options.x == 11) {
        uint halfPixel = old >> 1;
        return (halfPixel & command.options.y) | (command.offsets.w == 2 ? halfPixel & 0x7F000000u : 0u);
    }
    if (command.options.x == 9) {
        uint brightness = max((old >> 16) & 255, max((old >> 8) & 255, old & 255));
        return colors[command.offsets.y + 256 + brightness];
    }
    int4 placed = command.placed;
    uint4 options = command.options;
    uint4 masks = command.masks;
    int2 source = position - placed.xy;
    uint pixelOffset = command.offsets.x + source.y * placed.z + source.x;
    Pixel pixel;
    if (options.x == 13 || options.x >= 16) pixel = snapshotImage[pixelOffset];
    else pixel = image[pixelOffset];
    if (options.x == 17) return pixel.runX != 0 ? pixel.value : old;
    if (options.x == 18) {
        uint inverseCoverage = pixel.value >> 24;
        if (inverseCoverage == 255) return old;
        uint result = (((old >> 24) * inverseCoverage) / 255) << 24;
        for (uint shift = 0; shift < 24; shift += 8)
            result |= min(255u, ((pixel.value >> shift) & 255u) + ((old >> shift) & 255u) * inverseCoverage / 255) << shift;
        return result;
    }
    if ((pixel.value & 65536) == 0) return old;
    uint mode = options.x, factor = options.y;
    if (mode == 10) {
        // FX_DrawArea uses the run as a mask and the call's strength for every covered pixel.
        uint foreground = command.offsets.z;
        bool highColor = command.offsets.w == 1;
        uint inverse = (highColor && options.z != 0 ? 255u : 256u) - factor;
        uint3 rgbMasks = command.masks.xyz;
        uint3 mixed = ((old & rgbMasks) * inverse + (foreground & rgbMasks) * factor) >> 8;
        uint result = (mixed.x & rgbMasks.x) + (mixed.y & rgbMasks.y) + mixed.z;
        if (highColor) return result & 65535u;
        uint coverage = command.offsets.w == 2 ? ((((old >> 24) * inverse) >> 8) << 24) : 0u;
        return result | coverage;
    }
    uint index = pixel.value & 255;
    bool fast = options.w == 0 && placed.x + pixel.runX >= (int)masks.w;
    bool hud = command.offsets.w == 2;
    if (mode == 12) {
        // The 32-bit legacy glyph loop reads the packed ink only on its fast branch.
        uint ink = fast ? factor : factor & 0x00FFFFFFu;
        return blend(old, ink, index, hud || fast);
    }
    if (mode == 13) {
        uint result = old & 0xFF000000u;
        for (uint shift = 0; shift < 24; shift += 8) {
            uint ink = (factor >> shift) & 255;
            uint background = (old >> shift) & 255;
            result |= ((ink * index + background * (255 - index) + 127) / 255) << shift;
        }
        return result;
    }
    if (mode == 14 && ((pixel.value >> 8) & 255) > factor) return old;
    if (mode == 15 && index > factor) return old;
    uint color = mode == 5 || mode == 15 ? 0 : colors[command.offsets.y + 256 + index];
    uint result = color;
    if (mode == 2) {
        if (options.z == 0) result = scale(colors[command.offsets.y + index], factor);
        else {
            result = 0;
            for (uint channel = 0; channel < 3; ++channel) {
                uint value = asuint(asint(((colors[command.offsets.y + index] >> ((2 - channel) * 8)) & 255) * factor) >> 7);
                result |= value > 255 ? masks[channel] : (value >> (rightShifts[channel] & 31)) << (leftShifts[channel] & 31);
            }
        }
    } else if (mode == 3 || mode == 6) {
        uint a = mode == 6 ? factor : (pixel.value >> 8) & 255;
        result = blend(old, color, a, fast || (hud && mode == 3));
        if (hud && mode == 6 && !fast) result |= (((old >> 24) * (256 - a)) >> 8) << 24;
    } else if (mode == 4) {
        uint a = (pixel.value >> 8) & 255;
        if (fast) result = blend(old, scale(color, factor), a, true);
        else {
            uint fields[3] = { 16711680, 65280, 255 };
            result = 0;
            for (uint i = 0; i < 3; ++i) {
                uint mask = fields[i];
                uint sum = ((((color & mask) * a) >> 7) * factor) + (old & mask) * (256 - a);
                uint limited = min(sum, mask << 8);
                result += i == 2 ? limited >> 8 : (limited >> 8) & mask;
            }
        }
        if (hud) result = (result & 0x00FFFFFFu) | ((((old >> 24) * (256 - a)) >> 8) << 24);
    } else if (mode == 5 || mode == 15) {
        bool hudShadow = hud && mode == 5;
        uint inputColour = hudShadow ? old & 0x00FFFFFFu : old;
        uint upper = ((inputColour >> 15) & 131070) / 3;
        uint blue = ((old & 255) * 2) / 3;
        uint green = ((old >> 7) & 510) / 3;
        result = ((green | (upper << 8)) << 8) | (blue + ((blue + upper) >> 4));
        if (hudShadow) result |= ((old >> 24) * 2 / 3) << 24;
    }
    return result;
}
[numthreads(8, 8, 1)]
void CS(uint3 id : SV_DispatchThreadID) {
    if (id.x >= (uint)dirty.z || id.y >= (uint)dirty.w) return;
    int2 position = dirty.xy + int2(id.xy);
    if (origin.w != 0) {
        uint2 rows = ranges[(uint)origin.w - 1 + (uint)position.x / 32 - tiles.x];
        if ((uint)position.y >= rows.x && (uint)position.y < rows.y) return;
    }
    uint tile = ((uint)position.y / 32 - tiles.y) * tiles.z + (uint)position.x / 32 - tiles.x;
    uint2 range = ranges[(uint)origin.z + tile];
    if (range.y == 0) return;
    uint result = target[position + origin.xy];
    for (uint i = 0; i < range.y; ++i) {
        DrawCommand command = commands[indices[range.x + i]];
        int2 relative = position - command.clipped.xy;
        if (relative.x >= 0 && relative.y >= 0 && relative.x < command.clipped.z && relative.y < command.clipped.w)
            result = compose(result, position, command);
    }
    target[position + origin.xy] = result;
}
// All supported operations keep X unchanged. One invocation owns a dependency-safe column band,
// preserving command order and top-to-bottom in-place reads without thread races.
[numthreads(64, 1, 1)]
void CSColumns(uint3 id : SV_DispatchThreadID) {
    if (id.x >= (uint)dirty.z) return;
    int x = dirty.x + (int)id.x;
    uint column = (uint)x / 32 - tiles.x;
    int2 rows = dirty.yy + int2(0, dirty.w);
    if (origin.w != 0) rows = int2(ranges[(uint)origin.w - 1 + (id.y + 1) * tiles.z + column]);
    if (rows.x >= rows.y) return;
    uint2 range = ranges[(uint)origin.z + id.y * tiles.z + column];
    for (uint i = 0; i < range.y; ++i) {
        DrawCommand command = commands[indices[range.x + i]];
        if (x < command.clipped.x || x >= command.clipped.x + command.clipped.z) continue;
        for (int y = max(command.clipped.y, rows.x); y < min(command.clipped.y + command.clipped.w, rows.y); ++y) {
            int2 position = int2(x, y);
            if (command.options.x == 8) {
                int2 source = position - command.placed.xy;
                Pixel pixel = image[command.offsets.x + source.y * command.placed.z + source.x];
                uint sourceY = (uint)y + (pixel.value & 255);
                if ((pixel.value & 65536) != 0 && sourceY < tiles.w)
                    target[position + origin.xy] = target[int2(x, (int)sourceY) + origin.xy];
            } else {
                target[position + origin.xy] = compose(target[position + origin.xy], position, command);
            }
        }
    }
}
