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
    int4 origin; // root texture offset XY, span range base Z, W is the active tile list base + 1 or zero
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
    int2 position;
    if (origin.w != 0) {
        uint2 tileOrigin = ranges[(uint)origin.w - 1 + id.x / 32];
        position = int2(tileOrigin) + int2(id.x % 32, id.y);
        if (any(position < dirty.xy) || any(position >= dirty.xy + dirty.zw)) return;
    } else {
        if (id.x >= (uint)dirty.z || id.y >= (uint)dirty.w) return;
        position = dirty.xy + int2(id.xy);
    }
    uint tile = origin.w != 0 ? id.x / 32 : ((uint)position.y / 32 - tiles.y) * tiles.z + (uint)position.x / 32 - tiles.x;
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
// A compact span fits one bit per command. Build a mask for the local
// 16x16 tile without a second dispatch or a CPU-built tile list.
groupshared uint tileMask;
[numthreads(16, 16, 1)]
void CSBinned(uint3 group : SV_GroupID, uint3 local : SV_GroupThreadID, uint lane : SV_GroupIndex) {
    int2 base = dirty.xy + int2(group.xy) * 16;
    int2 position = base + int2(local.xy);
    uint first = tiles.x;
    uint count = tiles.y;
    uint mask = 1u;
    if (count > 1u) {
        if (lane == 0) tileMask = 0;
        GroupMemoryBarrierWithGroupSync();
        if (lane < count) {
            int4 rect = commands[first + lane].clipped;
            if (all(rect.xy < base + 16) && all(rect.xy + rect.zw > base))
                InterlockedOr(tileMask, 1u << lane);
        }
        GroupMemoryBarrierWithGroupSync();
        mask = tileMask;
    }
    if (!mask || any(position >= dirty.xy + dirty.zw)) return;
    uint result = target[position + origin.xy];
    // Atomic insertion order is irrelevant. Consume in original draw order.
    while (mask != 0) {
        DrawCommand command = commands[first + firstbitlow(mask)];
        int2 relative = position - command.clipped.xy;
        if (all(relative >= 0) && all(relative < command.clipped.zw))
            result = compose(result, position, command);
        mask &= mask - 1u;
    }
    target[position + origin.xy] = result;
}

// A 64x64 CPU cell supplies a conservative candidate list. Each 16x16
// group filters that list in ordered pages, without a limit on span length.
// Border threads participate in every barrier even outside the dirty area.
groupshared uint pageMask[8];
[numthreads(16, 16, 1)]
void CSCoarse(uint3 group : SV_GroupID, uint3 local : SV_GroupThreadID, uint lane : SV_GroupIndex) {
    uint cell = (group.y / 4) * tiles.z + group.x / 4;
    uint2 range = ranges[(uint)origin.z + cell];
    int2 base = int2(tiles.xy * 64 + group.xy * 16);
    [branch] if (origin.w != 0) {
        uint2 cellOrigin = ranges[(uint)origin.w - 1 + cell];
        base = int2(cellOrigin + (group.xy % 4) * 16);
    }
    int2 position = base + int2(local.xy);
    bool inside = all(position >= dirty.xy) && all(position < dirty.xy + dirty.zw);
    uint result = 0;
    bool touched = false;
    bool loaded = false;
    // Tiny lists are cheaper to test directly. The choice is uniform across
    // the group, including border lanes that cannot address the target.
    bool direct = range.y <= 4u;

    for (uint page = 0; page < range.y; page += 256) {
        uint count = min(256u, range.y - page);
        [branch] if (!direct) {
            if (lane < 8) pageMask[lane] = 0;
            GroupMemoryBarrierWithGroupSync();
            if (lane < count) {
                uint draw = indices[range.x + page + lane];
                int4 rect = commands[draw].clipped;
                if (all(rect.xy < base + 16) && all(rect.xy + rect.zw > base))
                    InterlockedOr(pageMask[lane / 32], 1u << (lane % 32));
            }
            GroupMemoryBarrierWithGroupSync();
        }

        if (inside) {
            for (uint word = 0; word < (count + 31) / 32; ++word) {
                uint mask;
                [branch] if (direct) mask = (1u << count) - 1u;
                else mask = pageMask[word];
                [branch] if (mask != 0 && !loaded) {
                    result = target[position + origin.xy];
                    loaded = true;
                }
                while (mask != 0) {
                    uint offset = page + word * 32 + firstbitlow(mask);
                    DrawCommand command = commands[indices[range.x + offset]];
                    int2 relative = position - command.clipped.xy;
                    if (all(relative >= 0) && all(relative < command.clipped.zw)) {
                        result = compose(result, position, command);
                        touched = true;
                    }
                    mask &= mask - 1u;
                }
            }
        }
        if (range.y - page <= 256u) break;
        GroupMemoryBarrierWithGroupSync();
    }
    if (touched) target[position + origin.xy] = result;
}

// Windows 0049827D copies from the same column at a nonnegative byte offset.
// A zero offset is an identity copy. Process rows in ascending order so each
// read sees the value from before this command, even when the regions overlap.
void displace(int x, int first, int end, DrawCommand command) {
    uint index = command.offsets.x + (first - command.placed.y) * command.placed.z + x - command.placed.x;
    for (int y = first; y < end; ++y) {
        uint value = image[index].value;
        uint delta = value & 255u;
        uint sourceY = (uint)y + delta;
        if ((value & 65536u) != 0 && delta != 0 && sourceY < tiles.w)
            target[int2(x, y) + origin.xy] = target[int2(x, (int)sourceY) + origin.xy];
        index += command.placed.z;
    }
}

// Matrix-only passes need neither palette lookups nor the general compositor.
[numthreads(64, 1, 1)]
void CSMatrix(uint3 id : SV_DispatchThreadID) {
    if (id.x >= (uint)dirty.z) return;
    int x = dirty.x + (int)id.x;
    // Dense columns test the contiguous command span directly on the GPU.
    [branch] if (tiles.z == 0) {
        for (uint j = 0; j < tiles.y; ++j) {
            DrawCommand command = commands[tiles.x + j];
            if (x >= command.clipped.x && x < command.clipped.x + command.clipped.z)
                displace(x, command.clipped.y, command.clipped.y + command.clipped.w, command);
        }
        return;
    }
    uint column = (uint)x / 32 - tiles.x;
    uint2 range = ranges[(uint)origin.z + column];
    for (uint i = 0; i < range.y; ++i) {
        DrawCommand command = commands[indices[range.x + i]];
        if (x >= command.clipped.x && x < command.clipped.x + command.clipped.z)
            displace(x, command.clipped.y, command.clipped.y + command.clipped.w, command);
    }
}

// Each group owns four complete columns. The CPU restricts the write
// interval to 1024 rows, so the strip uses 16 KiB of group memory.
// A displacement below the strip reads an unchanged texel in the same column.
groupshared uint strip[4 * 1024];
[numthreads(4, 64, 1)]
void CSFused(uint3 group : SV_GroupID, uint3 lane : SV_GroupThreadID) {
    int left = (dirty.x & ~3) + int(group.x) * 4;
    int x = left + int(lane.x);
    uint column = uint(left) / 32u - tiles.x;
    uint2 list = ranges[(uint)origin.z + column];
    if (!list.y) return;

    bool valid = x >= dirty.x && x < dirty.x + dirty.z;
    int bottom = dirty.y + dirty.w;
    for (int row = int(lane.y); row < dirty.w; row += 64) {
        if (valid) strip[row * 4 + lane.x] = target[int2(x, dirty.y + row) + origin.xy];
    }
    GroupMemoryBarrierWithGroupSync();

    // All lanes walk the same list and reach the same barriers. Only
    // tests based on the group origin may skip an entire command.
    for (uint i = 0; i < list.y; ++i) {
        DrawCommand draw = commands[indices[list.x + i]];
        int right = draw.clipped.x + draw.clipped.z;
        if (left >= right || left + 4 <= draw.clipped.x) continue;
        bool covered = x >= draw.clipped.x && x < right;
        if (draw.options.x == 8u) {
            // 0049827D reads forward in Y. Snapshot each stripe before
            // writing it, then advance only toward as-yet untouched rows.
            for (int start = 0; start < draw.clipped.w; start += 64) {
                int row = start + int(lane.y);
                int y = draw.clipped.y + row;
                bool copy = false;
                uint value = 0;
                if (covered && row < draw.clipped.w) {
                    uint offset = draw.offsets.x + (y - draw.placed.y) * draw.placed.z + x - draw.placed.x;
                    uint pixel = image[offset].value;
                    int source = y + int(pixel & 255u);
                    copy = (pixel & 65536u) != 0 && source != y && source < int(tiles.w);
                    [branch] if (copy) {
                        [branch] if (source < bottom) value = strip[(source - dirty.y) * 4 + lane.x];
                        else value = target[int2(x, source) + origin.xy];
                    }
                }
                GroupMemoryBarrierWithGroupSync();
                if (copy) strip[(y - dirty.y) * 4 + lane.x] = value;
                GroupMemoryBarrierWithGroupSync();
            }
        } else {
            if (covered) {
                for (int row = int(lane.y); row < draw.clipped.w; row += 64) {
                    int y = draw.clipped.y + row;
                    uint pos = (y - dirty.y) * 4 + lane.x;
                    strip[pos] = compose(strip[pos], int2(x, y), draw);
                }
            }
            GroupMemoryBarrierWithGroupSync();
        }
    }

    if (valid) {
        for (int row = int(lane.y); row < dirty.w; row += 64)
            target[int2(x, dirty.y + row) + origin.xy] = strip[row * 4 + lane.x];
    }
}
