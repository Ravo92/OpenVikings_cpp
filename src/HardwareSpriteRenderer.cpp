#include "HardwareSpriteRenderer.h"
#include "HardwareBitmapRenderer.h"
#include "HardwareTerrainRenderer.h"
#include "C2LifetimeAccess.h"
#include "RemasterLog.h"
#include "RendererFrameProfile.h"
#include "MasterPropertyManager.h"
#include "X2DApplication.h"
#include "X2DDisplay.h"
#include "XBitmap.h"
#include "XBobManager.h"
#include "XBobRendering.h"
#include "XMemory.h"
#include "XNumericConstants.h"
#include "XPalette.h"
#include "XPaletteAccess.h"
#include "XPixelFormatConverter.h"
#include "XUnicodeFont.h"

#include <d3d11.h>
#include <d3dcompiler.h>
#include <wrl/client.h>
#include <algorithm>
#include <array>
#include <cstring>
#include <new>
#include <optional>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace NRemaster::Rendering
{
	namespace
	{
		using Microsoft::WRL::ComPtr;
		using NC2Lifetime::Read;
		using namespace NXBasics;
		CSpriteRenderer* gActiveSprites = nullptr;
		CSpriteRenderer* gSpriteService = nullptr;
		const CBitmap* gGuiRoot = nullptr;
		bool gReplayingSprites = false;
		bool gPendingSprites = false;

		constexpr std::size_t CacheLimit = 128u * 1024u * 1024u;
		constexpr std::size_t TileCacheLimit = 8u * 1024u * 1024u;
		constexpr std::size_t SnapshotSourceLimit = 2 * TileCacheLimit;
		constexpr std::size_t SnapshotWorkingSet = 32u * 1024u * 1024u;
		static_assert(static_cast<std::uint32_t>(ESpriteMode::SolidFill) == 7);
		static_assert(static_cast<std::uint32_t>(ESpriteMode::EffectMatrix) == 8);
		static_assert(static_cast<std::uint32_t>(ESpriteMode::PaletteRemap) == 9);
		static_assert(static_cast<std::uint32_t>(ESpriteMode::DrawArea) == 10);
		static_assert(static_cast<std::uint32_t>(ESpriteMode::Darken) == 11);
		static_assert(static_cast<std::uint32_t>(ESpriteMode::BitmapImage) == 17);
		static_assert(static_cast<std::uint32_t>(ESpriteMode::BitmapComposite) == 18);

		constexpr char SpriteShader[] = R"(
struct Pixel { uint value; int runX; };
struct DrawCommand {
    int4 placed;
    int4 clipped;
    uint4 options;
    uint4 offsets;
    uint4 masks;
    uint4 rightShifts;
    uint4 leftShifts;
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
    uint4 rightShifts = command.rightShifts;
    uint4 leftShifts = command.leftShifts;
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
// All supported operations keep X unchanged. One invocation owns the full column,
// preserving command order and top-to-bottom in-place reads without thread races.
[numthreads(64, 1, 1)]
void CSColumns(uint3 id : SV_DispatchThreadID) {
    if (id.x >= (uint)dirty.z) return;
    int x = dirty.x + (int)id.x;
    uint column = (uint)x / 32 - tiles.x;
    int2 rows = dirty.yy + int2(0, dirty.w);
    if (origin.w != 0) rows = int2(ranges[(uint)origin.w - 1 + column]);
    if (rows.x >= rows.y) return;
    uint2 range = ranges[(uint)origin.z + column];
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
)";

		bool Check(HRESULT result, const char* operation)
		{
			if (SUCCEEDED(result))
				return true;

			Logging::Event(Logging::ECategory::Renderer, "sprite_hardware_failed", "operation=%s HRESULT=0x%08X; using software", operation, static_cast<unsigned>(result));

			return false;
		}

		const CBitmap* Root(const CBitmap* bitmap)
		{
			while (bitmap != nullptr && bitmap->GetSourceBitmap() != nullptr)
			{
				bitmap = bitmap->GetSourceBitmap();
			}

			return bitmap;
		}
	}

	CSoftwareScope::CSoftwareScope() : mPrevious(gReplayingSprites)
	{
		gReplayingSprites = true;
	}

	CSoftwareScope::~CSoftwareScope()
	{
		gReplayingSprites = mPrevious;
	}

	struct CSpriteRenderer::SState
	{
		struct SPixel
		{
			std::uint32_t value;
			std::int32_t runX;
		};

		static_assert(sizeof(SPixel) == 8);

		struct SImage
		{
			SRectangle rectangle{ 0, 0, 0, 0 };
			std::uint32_t type;
			std::vector<SPixel> pixels;
			std::unique_ptr<CBitmap> tileBitmap;
			bool snapshot = false;
			const CBitmap* uploadKey = nullptr;
			std::size_t replaySlot = 0;
			std::uint64_t generation = 0;
			std::uint32_t offset = 0;
			std::size_t bytes;
			UINT maximumMatrixOffset = 256;

			UINT MatrixOffset()
			{
				if (maximumMatrixOffset == 256)
				{
					maximumMatrixOffset = 0;

					for (const auto& pixel : pixels)
					{
						maximumMatrixOffset = (std::max)(maximumMatrixOffset, pixel.value & 255u);
					}
				}

				return maximumMatrixOffset;
			}

			std::size_t ReplayBytes() const
			{

				return bytes + sizeof(SImage) + sizeof(SReplayAsset) + 4 * sizeof(void*) + (tileBitmap != nullptr ? pixels.size() * sizeof(UINT) + sizeof(CBitmap) : 0);
			}
		};

		struct SPalette
		{
			SPalette() = default;

			explicit SPalette(const CPalette& source) : palette(source)
			{
			}

			CPalette palette;
			std::array<std::uint32_t, 512> values{ };
			std::size_t buildSlot = 0;
		};

		struct SCommand
		{
			const void* manager;
			std::uint32_t id;
			std::int32_t x, y;
			ESpriteMode mode;
			std::uint32_t factor;
			SRectangle placed, clipped;
			std::shared_ptr<SImage> image;
			std::shared_ptr<SPalette> palette;
			std::array<std::uint8_t, 3> effectColour{ };
			bool effectHud = false;
			SRectangle view{ 0, 0, 0, 0 };
		};

		struct SConstants
		{
			SRectangle placed, clipped;
			std::uint32_t options[4], offsets[4], masks[4], rightShifts[4], leftShifts[4];
		};

		struct SFrame
		{
			SRectangle dirty;
			std::uint32_t tiles[4];
			std::int32_t origin[4];
		};

		struct SDrawSpan
		{
			std::size_t first, end;
			bool columnMode;
			SRectangle dirty;
			UINT tileX, tileY, columns, rangeBase;
		};

		struct SBuildBuffers
		{
			static constexpr std::size_t RetainedLimit = 16u * 1024u * 1024u;
			std::vector<SDrawSpan> spans;
			std::vector<UINT> counts, indices, colors;
			std::vector<std::array<UINT, 2>> ranges, columnBounds;
			std::vector<SConstants> draws;
			std::vector<const SPalette*> paletteSlots;

			std::size_t RetainedBytes() const
			{

				return spans.capacity() * sizeof(SDrawSpan) + (counts.capacity() + indices.capacity() + colors.capacity()) * sizeof(UINT) + (ranges.capacity() + columnBounds.capacity()) * sizeof(ranges[0]) + draws.capacity() * sizeof(SConstants) + paletteSlots.capacity() * sizeof(const SPalette*);
			}
		};

		struct SInput
		{
			ComPtr<ID3D11Buffer> buffer;
			ComPtr<ID3D11ShaderResourceView> view;
			UINT capacity = 0;
		};

		struct SBarrierSummary
		{
			const char* reason = nullptr;
			std::uint64_t batches = 0, commands = 0, submitMilliseconds = 0;
		};

		struct SImagePool
		{
			ComPtr<ID3D11Buffer> buffer;
			ComPtr<ID3D11ShaderResourceView> view;
			std::size_t capacity = 0, used = 0;
			std::uint64_t generation = 1;
			std::uint64_t uploads = 0, uploadBytes = 0, resets = 0;
			std::uint64_t growthCopies = 0, growthCopyBytes = 0;
		};

		struct SSnapshotSource
		{
			ComPtr<ID3D11Buffer> buffer;
			std::shared_ptr<SImage> baseline;
			std::shared_ptr<SImage> previous;
			std::size_t bytes = 0;
		};

		enum class EPhase : std::size_t
		{
			Profiling,
			Initialize,
			Target,
			Images,
			Build,
			Inputs,
			Replay,
			Journal,
			Dispatch,
			Checkpoint,
			Cleanup,
			Count
		};

		struct SCpuProfile
		{
			std::array<std::uint64_t, static_cast<std::size_t>(EPhase::Count)> ticks{ };
			std::uint64_t batches = 0, failedBatches = 0, maximumTicks = 0;
		};

		struct SGpuSample
		{
			ComPtr<ID3D11Query> disjoint, start, finish;
			bool pending = false;
			std::size_t group = 0;
			std::uint64_t commands = 0, pixels = 0;
		};

		struct SGpuProfile
		{
			std::uint64_t samples = 0, commands = 0, pixels = 0;
			double milliseconds = 0, maximumMilliseconds = 0;
		};

		static_assert(sizeof(SConstants) == 112);
		static_assert(offsetof(SConstants, options) == 32);
		static_assert(offsetof(SConstants, offsets) == 48);
		static_assert(sizeof(SFrame) == 48);
		ComPtr<ID3D11Device> device;
		ComPtr<ID3D11DeviceContext> context;
		ComPtr<ID3D11ComputeShader> shader, columnShader;
		ComPtr<ID3D11Buffer> constants;
		std::array<SImagePool, 2> imagePools;
		std::array<SInput, 4> inputs;
		std::unique_ptr<CBitmapRenderer> bitmaps;
		std::shared_ptr<SPalette> remapPalette;
		bool batchRecorded = false;
		std::unordered_map<const void*, std::unordered_map<std::uint32_t, std::shared_ptr<SImage>>> images;
		std::unordered_map<const CBitmap*, std::shared_ptr<SImage>> tileImages;
		std::size_t tileCacheBytes = 0;
		std::unordered_map<const CBitmap*, std::shared_ptr<SImage>> bitmapImages;
		std::size_t bitmapCacheBytes = 0;
		std::unordered_map<const CBitmap*, SSnapshotSource> snapshotSources;
		std::size_t snapshotSourceBytes = 0;
		std::unordered_map<const CPalette*, std::shared_ptr<SPalette>> palettes;
		std::vector<SCommand> commands;
		SBuildBuffers build;
		std::uint64_t buildBufferGrows = 0, buildBufferTrims = 0;
		CBitmap* bitmap = nullptr;
		SBitmapTarget drawTarget;
		bool restrictedTarget = false;
		CBitmap* pendingRoot = nullptr;
		CBitmap* pendingBitmap = nullptr;
		bool pendingHud = false;
		bool pendingRestricted = false;
		std::size_t pendingTileReferences = 0;
		std::unordered_set<const SImage*> pendingImages;
		std::array<std::size_t, 2> pendingImageBytes{ };
		std::size_t pendingReplayBytes = 0;
		std::size_t cacheBytes = 0;
		bool disabled = false;
		ULONGLONG summaryStart = 0, renderMilliseconds = 0;
		std::uint64_t batches = 0, sprites = 0, uploads = 0;
		std::uint64_t fills = 0, queueBreaks = 0, passEnds = 0, maxBatchCommands = 0;
		std::uint64_t diagnosticBatches = 0;
		std::uint64_t uploadBytes = 0, poolResets = 0;
		std::uint64_t inputBufferGrows = 0, inputBufferUpdates = 0, inputUploadBytes = 0;
		std::uint64_t sharedImageReuses = 0;
		std::uint64_t snapshotSourceCreates = 0, snapshotSourceEvictions = 0, snapshotFullUploads = 0, snapshotDeltaUploads = 0;
		std::uint64_t snapshotSourceReuses = 0, snapshotSourceCopies = 0, snapshotUpdateCalls = 0, snapshotUploadBytesSaved = 0;
		std::uint64_t snapshotSlotReuses = 0, snapshotSlotBytes = 0;
		std::array<std::uint64_t, 4> hudLimits{ };
		std::uint64_t noopShadows = 0;
		std::uint64_t noopMatrices = 0, matrixCommands = 0, columnBatches = 0, remaps = 0;
		std::uint64_t drawAreaCommands = 0;
		std::uint64_t mixedBatches = 0, pixelDispatches = 0, matrixDispatches = 0, parallelCommands = 0, legacyMatrixBatches = 0;
		std::uint64_t splitColumnBatches = 0, independentColumnPixels = 0;
		std::uint64_t darkenCommands = 0;
		std::uint64_t hudBatches = 0, mixedViewHudBatches = 0, groupedHudCommands = 0;
		unsigned shadeFallbackSamples = 0;
		std::array<SBarrierSummary, 16> barrierSummaries{ };
		const char* flushReason = "explicit";
		std::array<SCpuProfile, 4> cpuProfiles;
		std::array<SGpuProfile, 4> gpuProfiles;
		std::array<SGpuSample, 8> gpuSamples;
		std::array<std::uint64_t, 4> gpuCandidates{ };
		std::uint64_t profileFrequency = 0, cpuClockFailures = 0;
		std::uint64_t gpuRequests = 0, gpuQueued = 0, gpuSkipped = 0, gpuDropped = 0, gpuFailures = 0;
		bool cpuProfileAvailable = true, gpuProfileAvailable = true;

		static std::uint64_t ProfileCounter()
		{
			LARGE_INTEGER counter{ };

			return QueryPerformanceCounter(&counter) ? static_cast<std::uint64_t>(counter.QuadPart) : 0;
		}

		struct SPhaseScope
		{
			SState& state;
			SCpuProfile profile;
			EPhase phase = EPhase::Profiling;
			std::uint64_t previous = 0;
			std::size_t group;
			bool enabled = false, completed = false;

			explicit SPhaseScope(SState& owner) : state(owner), group(owner.pendingHud ? 2u : 0u)
			{
				if (!Logging::Enabled(Logging::ECategory::Renderer) || !state.cpuProfileAvailable)
					return;

				if (state.profileFrequency == 0)
				{
					LARGE_INTEGER frequency{ };

					if (!QueryPerformanceFrequency(&frequency) || frequency.QuadPart <= 0)
					{
						state.cpuProfileAvailable = false;
						++state.cpuClockFailures;

						return;
					}

					state.profileFrequency = static_cast<std::uint64_t>(frequency.QuadPart);
				}

				previous = ProfileCounter();
				enabled = previous != 0;

				if (!enabled)
				{
					state.cpuProfileAvailable = false;
					++state.cpuClockFailures;
				}
			}

			SPhaseScope(const SPhaseScope&) = delete;
			SPhaseScope& operator=(const SPhaseScope&) = delete;

			void Next(EPhase next)
			{
				if (!enabled)
					return;

				const auto now = ProfileCounter();

				if (now < previous)
				{
					enabled = false;
					state.cpuProfileAvailable = false;
					++state.cpuClockFailures;

					return;
				}

				profile.ticks[static_cast<std::size_t>(phase)] += now - previous;
				previous = now;
				phase = next;
			}

			~SPhaseScope()
			{
				Next(phase);

				if (!enabled)
				{

					return;
				}

				auto& destination = state.cpuProfiles[group];
				std::uint64_t total = 0;

				for (std::size_t i = 0; i < profile.ticks.size(); ++i)
				{
					destination.ticks[i] += profile.ticks[i];
					total += profile.ticks[i];
				}

				++destination.batches;
				destination.failedBatches += !completed;
				destination.maximumTicks = (std::max)(destination.maximumTicks, total);
			}
		};

		void StopGpuProfiling(HRESULT result, const char* operation)
		{
			gpuProfileAvailable = false;
			++gpuFailures;

			for (auto& sample : gpuSamples)
			{
				gpuDropped += sample.pending;
				sample.pending = false;
			}

			Logging::Event(Logging::ECategory::Renderer, "sprite_gpu_profile_unavailable", "revision=36 operation=%s HRESULT=0x%08X; timing disabled", operation, static_cast<unsigned>(result));
		}

		void PollGpuSamples()
		{
			if (!Logging::Enabled(Logging::ECategory::Renderer) || !gpuProfileAvailable)
				return;

			for (auto& sample : gpuSamples)
			{
				if (!sample.pending)
					continue;

				D3D11_QUERY_DATA_TIMESTAMP_DISJOINT disjoint{ };
				auto result = context->GetData(sample.disjoint.Get(), &disjoint, sizeof(disjoint), D3D11_ASYNC_GETDATA_DONOTFLUSH);

				if (result == S_FALSE)
					continue;

				if (FAILED(result))
				{
					StopGpuProfiling(result, "poll_disjoint");
					return;
				}

				if (disjoint.Disjoint || disjoint.Frequency == 0)
				{
					++gpuDropped;
					sample.pending = false;
					continue;
				}

				std::uint64_t start = 0, finish = 0;
				result = context->GetData(sample.start.Get(), &start, sizeof(start), D3D11_ASYNC_GETDATA_DONOTFLUSH);

				if (result == S_FALSE)
					continue;

				if (FAILED(result))
				{
					StopGpuProfiling(result, "poll_start");
					return;
				}

				result = context->GetData(sample.finish.Get(), &finish, sizeof(finish), D3D11_ASYNC_GETDATA_DONOTFLUSH);

				if (result == S_FALSE)
					continue;

				if (FAILED(result))
				{
					StopGpuProfiling(result, "poll_finish");

					return;
				}

				sample.pending = false;

				if (finish < start)
				{
					++gpuDropped;
					continue;
				}

				const double milliseconds = static_cast<double>(finish - start) * 1000.0 / static_cast<double>(disjoint.Frequency);
				auto& profile = gpuProfiles[sample.group];
				++profile.samples;
				profile.commands += sample.commands;
				profile.pixels += sample.pixels;
				profile.milliseconds += milliseconds;
				profile.maximumMilliseconds = (std::max)(profile.maximumMilliseconds, milliseconds);
			}
		}

		SGpuSample* BeginGpuSample(bool columns, const SRectangle& dirty, std::size_t sampleCommands)
		{
			if (!Logging::Enabled(Logging::ECategory::Renderer) || !gpuProfileAvailable)
				return nullptr;

			const std::size_t group = (pendingHud ? 2u : 0u) + (columns ? 1u : 0u);

			if (gpuCandidates[group]++ % 16 != 0)
				return nullptr;

			++gpuRequests;

			for (auto& sample : gpuSamples)
			{
				if (sample.pending)
					continue;

				if (sample.disjoint == nullptr)
				{
					ComPtr<ID3D11Query> disjoint, start, finish;
					D3D11_QUERY_DESC description{ D3D11_QUERY_TIMESTAMP_DISJOINT, 0 };
					auto result = device->CreateQuery(&description, &disjoint);
					description.Query = D3D11_QUERY_TIMESTAMP;

					if (SUCCEEDED(result))
						result = device->CreateQuery(&description, &start);

					if (SUCCEEDED(result))
						result = device->CreateQuery(&description, &finish);

					if (FAILED(result))
					{
						StopGpuProfiling(result, "create_queries");
						return nullptr;
					}

					sample.disjoint = std::move(disjoint);
					sample.start = std::move(start);
					sample.finish = std::move(finish);
				}

				sample.group = group;
				sample.commands = sampleCommands;
				sample.pixels = static_cast<std::uint64_t>(dirty.width) * dirty.height;
				context->Begin(sample.disjoint.Get());
				context->End(sample.start.Get());
				++gpuQueued;

				return &sample;
			}

			++gpuSkipped;

			return nullptr;
		}

		void EndGpuSample(SGpuSample* sample)
		{
			if (sample == nullptr)
			{

				return;
			}

			context->End(sample->finish.Get());
			context->End(sample->disjoint.Get());
			sample->pending = true;
		}

		void ReportProfiles()
		{
			const double factor = profileFrequency != 0 ? 1000.0 / static_cast<double>(profileFrequency) : 0.0;

			for (std::size_t group = 0; group < cpuProfiles.size(); ++group)
			{
				const auto* target = group >= 2 ? "hud" : "world";
				const auto* kernel = (group & 1) != 0 ? "matrix_batch" : "pixels";
				auto& cpu = cpuProfiles[group];

				if (cpu.batches != 0)
				{
					std::array<double, static_cast<std::size_t>(EPhase::Count)> times{ };
					double total = 0;

					for (std::size_t i = 0; i < times.size(); ++i)
					{
						times[i] = static_cast<double>(cpu.ticks[i]) * factor;
						total += times[i];
					}

					Logging::Event(Logging::ECategory::Renderer, "sprite_host_phase_summary", "revision=36 target=%s kernel=%s batches=%llu failed_batches=%llu total_ms=%.3f max_batch_ms=%.3f profiler_poll_ms=%.3f initialize_ms=%.3f target_ms=%.3f images_ms=%.3f build_ms=%.3f inputs_ms=%.3f replay_pack_ms=%.3f journal_ms=%.3f dispatch_host_ms=%.3f checkpoint_ms=%.3f cleanup_ms=%.3f", target, kernel, static_cast<unsigned long long>(cpu.batches), static_cast<unsigned long long>(cpu.failedBatches), total, static_cast<double>(cpu.maximumTicks) * factor, times[0], times[1], times[2], times[3], times[4], times[5], times[6], times[7], times[8], times[9], times[10]);
					cpu = { };
				}

				auto& gpu = gpuProfiles[group];

				if (gpu.samples != 0)
				{
					Logging::Event(Logging::ECategory::Renderer, "sprite_gpu_timing_summary", "revision=36 scope=compute_dispatch target=%s kernel=%s samples=%llu commands=%llu pixels=%llu sum_ms=%.6f avg_ms=%.6f max_ms=%.6f", target, (group & 1) != 0 ? "columns" : "pixels", static_cast<unsigned long long>(gpu.samples), static_cast<unsigned long long>(gpu.commands), static_cast<unsigned long long>(gpu.pixels), gpu.milliseconds, gpu.milliseconds / static_cast<double>(gpu.samples), gpu.maximumMilliseconds);
					gpu = { };
				}
			}

			const auto pending = std::count_if(gpuSamples.begin(), gpuSamples.end(), [](const auto& sample)
			                                   {

				                                   return sample.pending;
			                                   });
			Logging::Event(Logging::ECategory::Renderer, "sprite_profile_status", "revision=36 cpu_available=%u gpu_available=%u qpc_frequency=%llu gpu_interval_per_class=16 gpu_slots=8 requested=%llu queued=%llu skipped=%llu dropped=%llu query_errors=%llu pending=%llu cpu_clock_errors=%llu", static_cast<unsigned>(cpuProfileAvailable), static_cast<unsigned>(gpuProfileAvailable), static_cast<unsigned long long>(profileFrequency), static_cast<unsigned long long>(gpuRequests), static_cast<unsigned long long>(gpuQueued), static_cast<unsigned long long>(gpuSkipped), static_cast<unsigned long long>(gpuDropped), static_cast<unsigned long long>(gpuFailures), static_cast<unsigned long long>(pending), static_cast<unsigned long long>(cpuClockFailures));
			gpuRequests = gpuQueued = gpuSkipped = gpuDropped = gpuFailures = cpuClockFailures = 0;
		}

		template <class SubmitEffect>
		bool OnTarget(CSpriteRenderer& renderer, CBitmap* destination, SubmitEffect submit, bool resetTiming = true)
		{
			if (gActiveSprites == &renderer && destination == bitmap)
				return submit();

			auto* previousBitmap = bitmap;
			const auto previousTarget = drawTarget;
			const bool previousRestrictedTarget = restrictedTarget;

			if (!renderer.Begin(destination, resetTiming && gActiveSprites != &renderer))
				return false;

			bool handled = false;

			try
			{
				handled = submit();
			}
			catch (const std::bad_alloc&)
			{
			}

			if (!renderer.DefersHudBatch() || (gActiveSprites == &renderer && previousTarget.root != drawTarget.root))
				renderer.Flush("effect_target");

			bitmap = previousBitmap;
			drawTarget = previousTarget;
			restrictedTarget = previousRestrictedTarget;

			return handled;
		}

		bool CanAppend(CBitmap* destination, const SBitmapTarget& target, bool hud) const
		{

			return commands.empty() || (hud == pendingHud && target.root == pendingRoot && (hud || destination == pendingBitmap));
		}

		bool Queue(CSpriteRenderer& renderer, SCommand command)
		{
			const bool hud = drawTarget.root != nullptr && drawTarget.root == gGuiRoot;
			command.view = drawTarget.view;
			std::size_t tileReferences = 0;
			const auto* image = command.image.get();
			const auto pool = image != nullptr && image->snapshot ? 1u : 0u;
			bool newImage = false;

			if (!CanAppend(bitmap, drawTarget, hud))
				renderer.Flush("target_change");

			if (hud)
			{
				newImage = image != nullptr && pendingImages.count(image) == 0;
				const auto imageBytes = newImage ? image->bytes : 0;
				const auto replayBytes = 128u + (newImage && image->snapshot ? image->ReplayBytes() : 0);
				const auto& area = command.clipped;
				const int x = area.x + command.view.x, y = area.y + command.view.y;
				tileReferences = static_cast<std::size_t>((x + area.width - 1) / 32 - x / 32 + 1) * ((y + area.height - 1) / 32 - y / 32 + 1);

				const std::array<bool, 4> limits{ commands.size() >= 1024, pendingTileReferences + tileReferences > 262144, pendingImageBytes[pool] + imageBytes > CacheLimit, pendingReplayBytes + replayBytes > TileCacheLimit };

				if (std::any_of(limits.begin(), limits.end(), [](bool limit)
				                {

					                return limit;
				                }))
				{
					for (std::size_t i = 0; i < limits.size(); ++i)
					{
						hudLimits[i] += limits[i];
					}

					renderer.Flush("hud_batch_limit");
					newImage = image != nullptr;
				}
			}

			if (disabled || !bitmaps->IsUsable())
				return false;

			commands.push_back(std::move(command));

			if (newImage)
			{
				try
				{
					pendingImages.insert(image);
				}
				catch (const std::bad_alloc&)
				{
					commands.pop_back();
					throw;
				}
			}

			pendingRoot = drawTarget.root;
			pendingBitmap = hud ? pendingRoot : bitmap;
			pendingHud = hud;
			pendingRestricted = restrictedTarget;
			pendingTileReferences += tileReferences;
			pendingImageBytes[pool] += newImage ? image->bytes : 0;
			pendingReplayBytes += 128u + (newImage && image->snapshot ? image->ReplayBytes() : 0);
			sharedImageReuses += hud && image != nullptr && !newImage;
			gPendingSprites = true;

			return true;
		}

		bool UpdateInput(SInput& input, const void* data, UINT bytes, UINT stride, bool structured)
		{
			if (bytes > input.capacity)
			{
				UINT elements = 64;

				while (elements < bytes / stride)
				{
					elements *= 2;
				}

				D3D11_BUFFER_DESC description{ };
				description.ByteWidth = elements * stride;
				description.Usage = D3D11_USAGE_DEFAULT;
				description.BindFlags = D3D11_BIND_SHADER_RESOURCE;
				description.StructureByteStride = structured ? stride : 0;
				description.MiscFlags = structured ? D3D11_RESOURCE_MISC_BUFFER_STRUCTURED : 0;
				ComPtr<ID3D11Buffer> buffer;
				ComPtr<ID3D11ShaderResourceView> view;

				if (!Check(device->CreateBuffer(&description, nullptr, &buffer), "input_buffer"))
					return false;

				D3D11_SHADER_RESOURCE_VIEW_DESC resource{ };
				resource.Format = structured ? DXGI_FORMAT_UNKNOWN : DXGI_FORMAT_R32_UINT;
				resource.ViewDimension = D3D11_SRV_DIMENSION_BUFFER;
				resource.Buffer.NumElements = elements;

				if (!Check(device->CreateShaderResourceView(buffer.Get(), &resource, &view), "input_view"))
					return false;

				input.buffer = std::move(buffer);
				input.view = std::move(view);
				input.capacity = description.ByteWidth;
				++inputBufferGrows;
			}

			// The immediate context orders the update after earlier dispatches using this buffer.
			const D3D11_BOX area{ 0, 0, 0, bytes, 1, 1 };
			context->UpdateSubresource(input.buffer.Get(), 0, &area, data, 0, 0);
			++inputBufferUpdates;
			inputUploadBytes += bytes;

			return true;
		}

		std::shared_ptr<SImage> Image(const void* manager, std::uint32_t index)
		{
			auto owner = images.find(manager);

			if (owner != images.end())
			{
				auto found = owner->second.find(index);

				if (found != owner->second.end())
					return found->second;
			}

			const auto* records = Read<const CMemory*>(manager, BobManagerOffset::BobDataMemory);
			const auto* lines = Read<const CMemory*>(manager, BobManagerOffset::LineControlMemory);
			const auto* data = Read<const CMemory*>(manager, BobManagerOffset::PackedLineDataMemory);

			if (records == nullptr || lines == nullptr || data == nullptr || (static_cast<std::uint64_t>(index) + 1) * 24 > records->GetSize())
				return nullptr;

			const auto* entry = records->GetData() + static_cast<std::size_t>(index) * 24;
			auto image = std::make_shared<SImage>();
			image->type = Read<UINT>(entry, 0);
			std::memcpy(&image->rectangle, entry + 4, sizeof(SRectangle));
			const auto& rectangle = image->rectangle;
			const auto firstLine = Read<UINT>(entry, 20);

			if (rectangle.width <= 0 || rectangle.height <= 0 || rectangle.width > 4096 || rectangle.height > 4096 || static_cast<std::uint64_t>(rectangle.width) * rectangle.height > 4194304 || (static_cast<std::uint64_t>(firstLine) + rectangle.height) * 4 > lines->GetSize() || (image->type != 1 && image->type != 2 && image->type != 4))
				return nullptr;

			const UINT sourceBytes = image->type == 2 ? 0 : image->type == 4 ? 2
			                                                                 : 1;
			std::vector<SPixel> pixels(static_cast<std::size_t>(rectangle.width) * rectangle.height);

			for (int y = 0; y < rectangle.height; ++y)
			{
				const auto descriptor = Read<UINT>(lines->GetData(), (firstLine + y) * 4);

				if (descriptor == 0xFFFFFFFFu)
					continue;

				UINT x = descriptor >> 22;
				std::size_t position = descriptor & 0x3FFFFFu;

				for (;;)
				{
					if (position >= data->GetSize())
						return nullptr;

					const auto token = data->GetData()[position++];

					if (token == 0)
						break;

					const UINT length = token & 127;

					if (x > static_cast<UINT>(rectangle.width) || length > static_cast<UINT>(rectangle.width) - x)
						return nullptr;

					if ((token & 128) != 0)
					{
						x += length;
						continue;
					}

					if (position + length * sourceBytes > data->GetSize())
						return nullptr;

					const auto runX = static_cast<std::int32_t>(x);

					for (UINT pixel = 0; pixel < length; ++pixel, ++x)
					{
						const UINT value = sourceBytes == 0 ? 0 : data->GetData()[position];
						const UINT alpha = sourceBytes == 2 ? data->GetData()[position + 1] : 0;
						pixels[static_cast<std::size_t>(y) * rectangle.width + x] = { value | (alpha << 8) | 65536u, runX };
						position += sourceBytes;
					}
				}
			}

			image->bytes = pixels.size() * sizeof(SPixel);
			image->pixels = std::move(pixels);

			if (cacheBytes + image->bytes > CacheLimit)
			{
				images.clear();
				cacheBytes = 0;
			}

			images[manager][index] = image;
			cacheBytes += image->bytes;

			return image;
		}

		std::shared_ptr<SImage> TileImage(const CBitmap* source)
		{
			const auto& bounds = source->GetRectangle();
			const auto size = static_cast<std::size_t>(bounds.width) * bounds.height;
			const auto bytes = size * sizeof(SPixel);

			if (bytes > TileCacheLimit)
				return nullptr;

			const bool indexed = Read<UINT>(source, BitmapOffset::Depth) == 0;
			const auto* table = indexed ? source->GetTrueColorTablePtr() : nullptr;

			if (indexed && table == nullptr)
				return nullptr;

			std::vector<SPixel> pixels(size);

			for (int y = 0; y < bounds.height; ++y)
			{
				const auto* input = source->GetUnclippedPixelPtr(0, y);
				auto* output = pixels.data() + static_cast<std::size_t>(y) * bounds.width;

				for (int x = 0; x < bounds.width; ++x)
				{
					output[x].value = indexed ? table[static_cast<const std::uint8_t*>(input)[x]] : static_cast<const UINT*>(input)[x];
				}
			}

			auto found = tileImages.find(source);

			if (found != tileImages.end())
			{
				const auto& image = *found->second;

				if (image.rectangle == bounds && image.bytes == bytes && std::memcmp(image.pixels.data(), pixels.data(), bytes) == 0)
					return found->second;
			}

			auto image = std::make_shared<SImage>();
			image->rectangle = bounds;
			image->snapshot = true;
			image->uploadKey = source;
			image->type = 0;
			image->bytes = bytes;
			image->pixels = std::move(pixels);
			image->tileBitmap = std::make_unique<CBitmap>(bounds.width, bounds.height, 2);

			for (int y = 0; y < bounds.height; ++y)
			{
				auto* output = static_cast<UINT*>(image->tileBitmap->GetUnclippedPixelPtr(0, y));
				const auto* input = image->pixels.data() + static_cast<std::size_t>(y) * bounds.width;

				if (output == nullptr)
					return nullptr;

				for (int x = 0; x < bounds.width; ++x)
				{
					output[x] = input[x].value;
				}
			}

			if (found != tileImages.end())
			{
				tileCacheBytes -= found->second->bytes;
				tileImages.erase(found);
			}

			if (tileImages.size() >= 256 || tileCacheBytes + bytes > TileCacheLimit)
			{
				tileImages.clear();
				tileCacheBytes = 0;
			}

			tileImages[source] = image;
			tileCacheBytes += bytes;

			return image;
		}

		std::shared_ptr<SImage> BitmapImage(const CBitmap* source, const SRectangle& area, int sourceX, int sourceY, bool keyed, std::uint8_t colourKey)
		{
			CSoftwareScope scope;
			const auto size = static_cast<std::size_t>(area.width) * area.height;
			const auto bytes = size * sizeof(SPixel);

			if (bytes > TileCacheLimit / 2)
				return nullptr;

			const auto* table = keyed ? source->GetTrueColorTablePtr() : nullptr;

			if (keyed && table == nullptr)
				return nullptr;

			std::vector<SPixel> pixels(size);

			for (int y = 0; y < area.height; ++y)
			{
				const auto* input = source->GetUnclippedPixelPtr(sourceX, sourceY + y);
				auto* output = pixels.data() + static_cast<std::size_t>(y) * area.width;

				for (int x = 0; x < area.width; ++x)
				{
					if (keyed)
					{
						const auto index = static_cast<const std::uint8_t*>(input)[x];
						output[x] = { table[index], index != colourKey ? 1 : 0 };
					}
					else
					{
						output[x] = { static_cast<const UINT*>(input)[x], 1 };
					}
				}
			}

			const SRectangle bounds(0, 0, area.width, area.height);
			auto found = bitmapImages.find(source);

			if (found != bitmapImages.end())
			{
				const auto& image = *found->second;

				if (image.rectangle == bounds && image.bytes == bytes && std::memcmp(image.pixels.data(), pixels.data(), bytes) == 0)
					return found->second;
			}

			auto image = std::make_shared<SImage>();
			image->rectangle = bounds;
			image->snapshot = true;
			image->uploadKey = source;
			image->type = 0;
			image->bytes = bytes;
			image->pixels = std::move(pixels);

			if (found != bitmapImages.end())
			{
				bitmapCacheBytes -= found->second->bytes;
				bitmapImages.erase(found);
			}

			if (bitmapImages.size() >= 256 || bitmapCacheBytes + bytes > TileCacheLimit)
			{
				bitmapImages.clear();
				bitmapCacheBytes = 0;
			}

			bitmapImages[source] = image;
			bitmapCacheBytes += bytes;

			return image;
		}

		std::shared_ptr<SPalette> Palette(CPalette* source, ESpriteMode mode)
		{
			std::array<UINT, 512> values{ };
			std::memcpy(values.data(), source->GetColorData(), 1024);

			if (mode != ESpriteMode::Shade)
			{
				const auto* table = Palette_GetTrueColorTablePtr(source);

				if (table == nullptr)
					return nullptr;

				std::memcpy(values.data() + 256, table, 1024);
			}

			auto found = palettes.find(source);

			if (found != palettes.end() && found->second->values == values)
				return found->second;

			auto palette = std::make_shared<SPalette>(*source);
			palette->values = values;

			if (mode != ESpriteMode::Shade)
			{
				auto* table = const_cast<UINT*>(Palette_GetTrueColorTablePtr(&palette->palette));

				if (table == nullptr)
					return nullptr;

				std::memcpy(table, values.data() + 256, 1024);
			}

			if (palettes.size() >= 256)
				palettes.clear();

			palettes[source] = palette;

			return palette;
		}

		bool Initialize()
		{
			if (shader != nullptr && columnShader != nullptr)
				return true;

			ComPtr<ID3DBlob> code, columnCode, errors;

			if (!Check(D3DCompile(SpriteShader, sizeof(SpriteShader) - 1, "HardwareSpriteRenderer", nullptr, nullptr, "CS", "cs_5_0", D3DCOMPILE_ENABLE_STRICTNESS, 0, &code, &errors), "compile"))
			{
				if (errors != nullptr)
					Logging::Event(Logging::ECategory::Renderer, "sprite_shader_error", "%s", static_cast<const char*>(errors->GetBufferPointer()));

				return false;
			}

			if (!Check(D3DCompile(SpriteShader, sizeof(SpriteShader) - 1, "HardwareSpriteRenderer", nullptr, nullptr, "CSColumns", "cs_5_0", D3DCOMPILE_ENABLE_STRICTNESS, 0, &columnCode, &errors), "compile_columns"))
			{
				if (errors != nullptr)
					Logging::Event(Logging::ECategory::Renderer, "sprite_shader_error", "%s", static_cast<const char*>(errors->GetBufferPointer()));

				return false;
			}

			D3D11_BUFFER_DESC description{ };
			description.ByteWidth = sizeof(SFrame);
			description.BindFlags = D3D11_BIND_CONSTANT_BUFFER;

			if (!Check(device->CreateBuffer(&description, nullptr, &constants), "constants") || !Check(device->CreateComputeShader(code->GetBufferPointer(), code->GetBufferSize(), nullptr, &shader), "shader") || !Check(device->CreateComputeShader(columnCode->GetBufferPointer(), columnCode->GetBufferSize(), nullptr, &columnShader), "column_shader"))
				return false;

			Logging::Event(Logging::ECategory::Renderer, "sprite_hardware_ready", "revision=36; resident root surfaces, ordered copies and palette remaps; checkpoint only for CPU access or verification");

			return true;
		}

		static void ReplayDarken(CBitmap* bitmap, const SCommand& command)
		{
			const auto& rectangle = command.clipped;
			const auto pixelBytes = Read<UINT>(bitmap, BitmapOffset::BytesPerPixel);

			for (int y = 0; y < rectangle.height; ++y)
			{
				auto* row = static_cast<std::byte*>(bitmap->GetUnclippedPixelPtr(rectangle.x, rectangle.y + y));

				for (int x = 0; x < rectangle.width; ++x)
				{
					auto* destination = row + x * pixelBytes;
					std::uint32_t pixel = 0;
					std::memcpy(&pixel, destination, pixelBytes);
					const auto coverage = command.effectHud ? (((pixel >> 24) / 2u) << 24) : 0u;
					pixel = ((pixel >> 1) & command.factor) | coverage;
					std::memcpy(destination, &pixel, pixelBytes);
				}
			}
		}

		static void Replay(CBitmap* destination, const std::vector<SCommand>& commands, bool hud = false)
		{
			std::optional<CBitmap> alias;
			SRectangle currentView(0, 0, 0, 0);

			for (const auto& command : commands)
			{
				auto* bitmap = destination;

				if (hud)
				{
					if (!(command.view == currentView))
					{
						alias.emplace(destination, command.view);
						currentView = command.view;
					}

					bitmap = &*alias;
				}

				auto* palette = command.palette != nullptr ? &command.palette->palette : nullptr;

				switch (command.mode)
				{
					case ESpriteMode::Darken:
						ReplayDarken(bitmap, command);
						break;
					case ESpriteMode::DrawArea:
					{
						const SColorRGB colour(command.effectColour[0], command.effectColour[1], command.effectColour[2]);
						BobManager_PrintBob_FX_DrawAreaSoftware(command.manager, command.id, bitmap, command.x, command.y, &colour, static_cast<std::int32_t>(command.factor), command.effectHud);
						break;
					}
					case ESpriteMode::Normal:
						BobManager_PrintBob(command.manager, command.id, bitmap, command.x, command.y, palette);
						break;
					case ESpriteMode::DoubleByteNormal:
						BobManager_PrintBob_DoubleByteBobNormal(command.manager, command.id, bitmap, command.x, command.y, palette);
						break;
					case ESpriteMode::Shade:
						BobManager_PrintBob_Shade_SSE2(command.manager, command.id, bitmap, command.x, command.y, palette, static_cast<std::int32_t>(command.factor));
						break;
					case ESpriteMode::Alpha:
						BobManager_PrintBobUsingTransparency(command.manager, command.id, bitmap, command.x, command.y, palette);
						break;
					case ESpriteMode::ShadedAlpha:
						BobManager_PrintBob_UsingShadedAlpha(command.manager, command.id, bitmap, command.x, command.y, palette, static_cast<std::int32_t>(command.factor));
						break;
					case ESpriteMode::TimeMask:
						BobManager_PrintBob_UsingTimeMask(command.manager, command.id, command.factor, bitmap, command.x, command.y, palette);
						break;
					case ESpriteMode::ShadowTimeMask:
						BobManager_PrintBob_Shadow_TimeMask(command.manager, command.id, command.factor, bitmap, command.x, command.y);
						break;
					case ESpriteMode::ColouredGlyph:
					{
						SColorRGB colour(static_cast<std::uint8_t>(command.factor >> 16), static_cast<std::uint8_t>(command.factor >> 8), static_cast<std::uint8_t>(command.factor));
						colour.reserved = static_cast<std::uint8_t>(command.factor >> 24);
						BobManager_PrintBobUsingTransparency(command.manager, command.id, bitmap, command.x, command.y, &colour);
						break;
					}
					case ESpriteMode::UnicodeText:
						for (int y = 0; y < command.clipped.height; ++y)
						{
							auto* output = static_cast<UINT*>(bitmap->GetUnclippedPixelPtr(command.clipped.x, command.clipped.y + y));

							if (output == nullptr)
								continue;

							const auto* input = command.image->pixels.data() + static_cast<std::size_t>(y) * command.clipped.width;

							for (int x = 0; x < command.clipped.width; ++x)
							{
								const auto alpha = input[x].value & 255u;

								if (alpha != 0)
									output[x] = UnicodeFont_BlendPixel32(output[x], command.factor, alpha);
							}
						}

						break;
					case ESpriteMode::Shadow:
						BobManager_PrintBob_Shadow32(command.manager, command.id, bitmap, command.x, command.y, 0);
						break;
					case ESpriteMode::Transparency:
						BobManager_PrintBob_UsingTransparency(command.manager, command.id, bitmap, command.factor, command.x, command.y, palette);
						break;
					case ESpriteMode::SolidFill:
						if (Read<UINT>(bitmap, BitmapOffset::Depth) == 1)
						{
							bitmap->Draw_Box(command.placed, static_cast<std::uint16_t>(command.factor));
						}
						else
						{
							bitmap->Draw_Box(command.placed, command.factor);
						}

						break;
					case ESpriteMode::BitmapTile:
						bitmap->FillWithBitmap(command.image->tileBitmap.get(), command.x, command.y);
						break;
					case ESpriteMode::BitmapImage:
					case ESpriteMode::BitmapComposite:
						for (int y = 0; y < command.clipped.height; ++y)
						{
							auto* output = static_cast<UINT*>(bitmap->GetUnclippedPixelPtr(command.clipped.x, command.clipped.y + y));
							const auto* input = command.image->pixels.data() + static_cast<std::size_t>(y) * command.clipped.width;

							for (int x = 0; x < command.clipped.width; ++x)
							{
								if (command.mode == ESpriteMode::BitmapComposite)
								{
									NXSys2DApp::CompositeHudPixel(output[x], input[x].value);
								}
								else if (input[x].runX != 0)
								{
									output[x] = input[x].value;
								}
							}
						}

						break;
					case ESpriteMode::PaletteRemap:
						for (int y = command.clipped.y; y < command.clipped.y + command.clipped.height; ++y)
						{
							auto* pixels = static_cast<UINT*>(bitmap->GetUnclippedPixelPtr(0, y));

							for (int x = command.clipped.x; x < command.clipped.x + command.clipped.width; ++x)
							{
								const auto color = pixels[x];
								const auto brightness = (std::max)((color >> 16) & 255u, (std::max)((color >> 8) & 255u, color & 255u));
								pixels[x] = command.palette->values[256 + brightness];
							}
						}

						break;
					case ESpriteMode::EffectMatrix:
						BobManager_PrintBob_UsingEffectMatrix(command.manager, command.id, bitmap, command.x, command.y);
						break;
				}
			}
		}

		void Unbind()
		{
			ID3D11ShaderResourceView* empty[6]{ };
			ID3D11UnorderedAccessView* noOutput = nullptr;
			ID3D11Buffer* noConstants = nullptr;
			context->CSSetShaderResources(0, 6, empty);
			context->CSSetUnorderedAccessViews(0, 1, &noOutput, nullptr);
			context->CSSetConstantBuffers(0, 1, &noConstants);
			context->CSSetShader(nullptr, nullptr, 0);
		}

		bool UploadSnapshot(const std::shared_ptr<SImage>& image, SImagePool& pool, std::size_t& uploadedBytes)
		{
			uploadedBytes = 0;
			auto found = snapshotSources.find(image->uploadKey);

			if (found != snapshotSources.end() && found->second.bytes != image->bytes)
			{
				snapshotSourceBytes -= found->second.bytes;
				snapshotSources.erase(found);
				found = snapshotSources.end();
			}

			if (found == snapshotSources.end())
			{
				SSnapshotSource source;
				source.bytes = image->bytes;
				D3D11_BUFFER_DESC description{ };
				description.ByteWidth = static_cast<UINT>(source.bytes);
				description.BindFlags = D3D11_BIND_SHADER_RESOURCE;
				description.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
				description.StructureByteStride = sizeof(SPixel);

				if (!Check(device->CreateBuffer(&description, nullptr, &source.buffer), "snapshot_source"))
					return false;

				if (snapshotSources.size() >= 512 || snapshotSourceBytes + source.bytes > SnapshotSourceLimit)
				{
					snapshotSources.clear();
					snapshotSourceBytes = 0;
					++snapshotSourceEvictions;
				}

				found = snapshotSources.try_emplace(image->uploadKey, std::move(source)).first;
				snapshotSourceBytes += image->bytes;
				++snapshotSourceCreates;
			}

			auto& source = found->second;
			std::array<std::array<UINT, 2>, 16> ranges{ };
			std::size_t rangeCount = 0, changedBytes = 0;
			bool fullUpload = source.baseline == nullptr;

			if (!fullUpload && source.baseline != image)
			{
				constexpr std::size_t ChunkPixels = 128;
				const auto& previous = source.baseline->pixels;
				const auto& current = image->pixels;

				for (std::size_t begin = 0; begin < current.size(); begin += ChunkPixels)
				{
					const auto count = (std::min)(ChunkPixels, current.size() - begin);

					if (std::memcmp(previous.data() + begin, current.data() + begin, count * sizeof(SPixel)) == 0)
						continue;

					const auto left = static_cast<UINT>(begin * sizeof(SPixel));
					const auto right = static_cast<UINT>((begin + count) * sizeof(SPixel));
					changedBytes += right - left;

					if (rangeCount != 0 && ranges[rangeCount - 1][1] == left)
					{
						ranges[rangeCount - 1][1] = right;
					}
					else if (rangeCount < ranges.size())
					{
						ranges[rangeCount++] = { left, right };
					}
					else
					{
						fullUpload = true;
						break;
					}

					// Bound driver calls and prefer one transfer when most of the image changed.

					if (changedBytes >= image->bytes * 3 / 4)
					{
						fullUpload = true;
						break;
					}
				}
			}

			if (fullUpload)
			{
				context->UpdateSubresource(source.buffer.Get(), 0, nullptr, image->pixels.data(), 0, 0);
				uploadedBytes = image->bytes;
				++snapshotFullUploads;
				++snapshotUpdateCalls;
			}
			else if (rangeCount != 0)
			{
				for (std::size_t i = 0; i < rangeCount; ++i)
				{
					const auto& range = ranges[i];
					const D3D11_BOX area{ range[0], 0, 0, range[1], 1, 1 };
					const auto* pixels = reinterpret_cast<const std::byte*>(image->pixels.data()) + range[0];
					context->UpdateSubresource(source.buffer.Get(), 0, &area, pixels, 0, 0);
				}

				uploadedBytes = changedBytes;
				++snapshotDeltaUploads;
				snapshotUpdateCalls += rangeCount;
			}
			else
			{
				++snapshotSourceReuses;
			}

			// Keep every queued image version immutable. The source buffer is a different resource;
			// the immediate context orders this copy before an update for the next version.
			const D3D11_BOX area{ 0, 0, 0, static_cast<UINT>(image->bytes), 1, 1 };
			context->CopySubresourceRegion(pool.buffer.Get(), 0, static_cast<UINT>(pool.used), 0, 0, source.buffer.Get(), 0, &area);

			if (source.baseline != image)
				source.previous = std::move(source.baseline);

			source.baseline = image;
			++snapshotSourceCopies;
			snapshotUploadBytesSaved += image->bytes - uploadedBytes;

			return true;
		}

		bool ReuseSnapshotSlot(SImage& image, const SImagePool& pool)
		{
			auto found = snapshotSources.find(image.uploadKey);

			if (found == snapshotSources.end() || found->second.bytes != image.bytes)
				return false;

			for (const auto* resident : { found->second.baseline.get(), found->second.previous.get() })
			{
				if (resident == nullptr || resident->generation != pool.generation || std::memcmp(resident->pixels.data(), image.pixels.data(), image.bytes) != 0)
					continue;

				// Slot contents stay immutable until the whole pool advances to a new generation.
				image.offset = resident->offset;
				image.generation = resident->generation;

				return true;
			}

			return false;
		}

		bool PrepareImagePool()
		{
			std::array<std::unordered_set<SImage*>, 2> unique;
			std::array<std::size_t, 2> required{ }, missing{ };
			std::uint64_t reusedSnapshots = 0, reusedSnapshotBytes = 0;

			for (const auto& command : commands)
			{
				auto* image = command.image.get();

				if (image == nullptr)
					continue;

				const auto poolIndex = image->snapshot ? 1u : 0u;

				if (!unique[poolIndex].insert(image).second)
					continue;

				required[poolIndex] += image->bytes;

				if (poolIndex == 1 && image->uploadKey != nullptr && image->generation != imagePools[poolIndex].generation && ReuseSnapshotSlot(*image, imagePools[poolIndex]))
				{
					++reusedSnapshots;
					reusedSnapshotBytes += image->bytes;
				}

				if (image->generation != imagePools[poolIndex].generation)
					missing[poolIndex] += image->bytes;
			}

			for (std::size_t poolIndex = 0; poolIndex < imagePools.size(); ++poolIndex)
			{
				auto& pool = imagePools[poolIndex];

				if (required[poolIndex] > CacheLimit)
					return false;

				if (unique[poolIndex].empty())
					continue;

				if (pool.buffer == nullptr || pool.used + missing[poolIndex] > pool.capacity)
				{
					const auto initial = poolIndex == 0 ? 4u * 1024u * 1024u : SnapshotWorkingSet;
					std::size_t capacity = (std::max)(pool.capacity, static_cast<std::size_t>(initial));
					// Stable sprites retain their accumulated set. Snapshots wrap without growing for old versions.
					const auto needed = poolIndex == 0 ? (std::max)(required[poolIndex], (std::min)(CacheLimit, pool.used + missing[poolIndex])) : required[poolIndex];

					while (capacity < needed)
					{
						capacity *= 2;
					}

					const bool preserve = poolIndex == 0 && pool.buffer != nullptr && pool.used + missing[poolIndex] <= capacity;

					if (pool.buffer == nullptr || capacity != pool.capacity)
					{
						ComPtr<ID3D11Buffer> buffer;
						ComPtr<ID3D11ShaderResourceView> image;
						D3D11_BUFFER_DESC description{ };
						description.ByteWidth = static_cast<UINT>(capacity);
						description.BindFlags = D3D11_BIND_SHADER_RESOURCE;
						description.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
						description.StructureByteStride = sizeof(SPixel);

						if (!Check(device->CreateBuffer(&description, nullptr, &buffer), "image_pool"))
							return false;

						D3D11_SHADER_RESOURCE_VIEW_DESC view{ };
						view.Format = DXGI_FORMAT_UNKNOWN;
						view.ViewDimension = D3D11_SRV_DIMENSION_BUFFER;
						view.Buffer.NumElements = static_cast<UINT>(capacity / sizeof(SPixel));

						if (!Check(device->CreateShaderResourceView(buffer.Get(), &view, &image), "image_pool_view"))
							return false;

						if (preserve && pool.used != 0)
						{
							const D3D11_BOX area{ 0, 0, 0, static_cast<UINT>(pool.used), 1, 1 };
							context->CopySubresourceRegion(buffer.Get(), 0, 0, 0, 0, pool.buffer.Get(), 0, &area);
							++pool.growthCopies;
							pool.growthCopyBytes += pool.used;
						}

						pool.buffer = std::move(buffer);
						pool.view = std::move(image);
						pool.capacity = capacity;
					}

					if (!preserve)
					{
						pool.used = 0;
						++pool.generation;
						++pool.resets;
						++poolResets;

						if (poolIndex == 1)
							reusedSnapshots = reusedSnapshotBytes = 0;
					}
				}

				// Preserve version order when one source changes several times in the same batch.

				for (const auto& command : commands)
				{
					if (command.image == nullptr || command.image->snapshot != (poolIndex == 1))
						continue;

					auto& image = *command.image;

					if (image.generation == pool.generation)
						continue;

					std::size_t uploadedBytes = 0;

					if (image.uploadKey != nullptr && image.bytes <= TileCacheLimit)
					{
						if (!UploadSnapshot(command.image, pool, uploadedBytes))
							return false;
					}
					else
					{
						const D3D11_BOX area{ static_cast<UINT>(pool.used), 0, 0, static_cast<UINT>(pool.used + image.bytes), 1, 1 };
						context->UpdateSubresource(pool.buffer.Get(), 0, &area, image.pixels.data(), 0, 0);
						uploadedBytes = image.bytes;
					}

					image.offset = static_cast<UINT>(pool.used / sizeof(SPixel));
					image.generation = pool.generation;
					pool.used += image.bytes;
					++pool.uploads;
					pool.uploadBytes += uploadedBytes;
					++uploads;
					uploadBytes += uploadedBytes;
				}
			}

			snapshotSlotReuses += reusedSnapshots;
			snapshotSlotBytes += reusedSnapshotBytes;

			return true;
		}

		bool Render()
		{
			SPhaseScope phases(*this);
			PollGpuSamples();
			phases.Next(EPhase::Initialize);
			SBitmapTarget target;

			if (!Initialize())
				return false;

			phases.Next(EPhase::Target);

			if (!bitmaps->Prepare(pendingBitmap, target, pendingRestricted))
				return false;

			phases.Next(EPhase::Images);

			if (!PrepareImagePool())
				return false;

			phases.Next(EPhase::Build);
			const auto retainedBefore = build.RetainedBytes();
			const auto dispatchArea = [this](SRectangle area, const SRectangle& view)
			{
				if (pendingHud)
				{
					area.x += view.x;
					area.y += view.y;
				}

				return area;
			};
			auto dirty = dispatchArea(commands.front().clipped, commands.front().view);
			bool columnMode = false;

			for (const auto& command : commands)
			{
				const auto clipped = dispatchArea(command.clipped, command.view);
				const auto right = (std::max)(dirty.x + dirty.width, clipped.x + clipped.width);
				const auto bottom = (std::max)(dirty.y + dirty.height, clipped.y + clipped.height);
				dirty.x = (std::min)(dirty.x, clipped.x);
				dirty.y = (std::min)(dirty.y, clipped.y);
				dirty.width = right - dirty.x;
				dirty.height = bottom - dirty.y;
				columnMode |= command.mode == ESpriteMode::EffectMatrix;
			}

			if (dirty.width <= 0 || dirty.height <= 0)
				return false;

			phases.group += columnMode ? 1u : 0u;

			if (commands.size() > 1048576)
				return false;

			auto& spans = build.spans;
			spans.clear();
			std::size_t rangeElements = 0;
			bool legacyColumns = false;

			for (std::size_t first = 0; first < commands.size();)
			{
				// Excessively fragmented streams retain the previous bounded single-dispatch path.

				if (spans.size() == 128)
				{
					const UINT tileX = dirty.x / 32, tileY = dirty.y / 32;
					const UINT width = (dirty.x + dirty.width - 1) / 32 - tileX + 1;
					spans.clear();
					spans.push_back({ 0, commands.size(), true, dirty, tileX, tileY, width, 0 });
					rangeElements = width;
					legacyColumns = true;
					break;
				}

				const bool columns = commands[first].mode == ESpriteMode::EffectMatrix;
				std::size_t end = first + 1;
				auto area = dispatchArea(commands[first].clipped, commands[first].view);

				while (end < commands.size() && (commands[end].mode == ESpriteMode::EffectMatrix) == columns)
				{
					const auto next = dispatchArea(commands[end].clipped, commands[end].view);
					const int right = (std::max)(area.x + area.width, next.x + next.width);
					const int bottom = (std::max)(area.y + area.height, next.y + next.height);
					area.x = (std::min)(area.x, next.x);
					area.y = (std::min)(area.y, next.y);
					area.width = right - area.x;
					area.height = bottom - area.y;
					++end;
				}

				const UINT tileX = area.x / 32, tileY = area.y / 32;
				const UINT width = (area.x + area.width - 1) / 32 - tileX + 1;
				const UINT height = columns ? 1u : (area.y + area.height - 1) / 32 - tileY + 1;
				const auto elements = static_cast<std::size_t>(width) * height;

				if (elements > 8388608 - rangeElements)
					return false;

				spans.push_back({ first, end, columns, area, tileX, tileY, width, static_cast<UINT>(rangeElements) });
				rangeElements += elements;
				first = end;
			}

			auto& columnBounds = build.columnBounds;
			bool splitColumns = false;
			std::uint64_t independentPixels = 0;

			if (legacyColumns)
			{
				const auto& columns = spans.front();
				const auto bottom = static_cast<UINT>(dirty.y + dirty.height);
				columnBounds.assign(columns.columns, { bottom, static_cast<UINT>(dirty.y) });
				std::uint64_t projectedReferences = 0;

				for (const auto& command : commands)
				{
					const auto rect = dispatchArea(command.clipped, command.view);
					const auto first = static_cast<UINT>(rect.x / 32) - columns.tileX;
					const auto last = static_cast<UINT>((rect.x + rect.width - 1) / 32) - columns.tileX;
					const auto width = last - first + 1;
					projectedReferences += width;

					if (command.mode == ESpriteMode::EffectMatrix)
					{
						// Matrix pixels read the same column at a nonnegative byte offset in Y.
						const auto end = (std::min)(bottom, static_cast<UINT>(rect.y + rect.height) + command.image->MatrixOffset());

						for (auto x = first; x <= last; ++x)
						{
							columnBounds[x][0] = (std::min)(columnBounds[x][0], static_cast<UINT>(rect.y));
							columnBounds[x][1] = (std::max)(columnBounds[x][1], end);
						}
					}
					else
					{
						projectedReferences += static_cast<std::uint64_t>(width) * ((rect.y + rect.height - 1) / 32 - rect.y / 32 + 1);
					}
				}

				for (UINT x = 0; x < columns.columns; ++x)
				{
					const auto& rows = columnBounds[x];
					const auto left = static_cast<int>((columns.tileX + x) * 32);
					const auto width = (std::min)(dirty.x + dirty.width, left + 32) - (std::max)(dirty.x, left);
					const auto dependentRows = rows[1] > rows[0] ? rows[1] - rows[0] : 0u;
					independentPixels += static_cast<std::uint64_t>(width) * (dirty.height - dependentRows);
				}

				const auto pixelRanges = static_cast<std::size_t>(columns.columns) * ((bottom - 1) / 32 - columns.tileY + 1);

				if (independentPixels * 4 >= static_cast<std::uint64_t>(dirty.width) * dirty.height && projectedReferences <= 8388608 && rangeElements + pixelRanges + columnBounds.size() <= 8388608)
				{
					auto pixels = columns;
					pixels.columnMode = false;
					pixels.rangeBase = static_cast<UINT>(rangeElements);
					spans.push_back(pixels);
					rangeElements += pixelRanges;
					splitColumns = true;
				}
			}

			auto& counts = build.counts;
			counts.assign(rangeElements, 0);
			const auto visitTiles = [&](const SDrawSpan& span, const SRectangle& rectangle, const auto& visit)
			{
				const UINT firstY = span.columnMode ? span.tileY : rectangle.y / 32;
				const UINT lastY = span.columnMode ? span.tileY : static_cast<UINT>((rectangle.y + rectangle.height - 1) / 32);
				const UINT firstX = static_cast<UINT>(rectangle.x / 32) - span.tileX;
				const UINT lastX = static_cast<UINT>((rectangle.x + rectangle.width - 1) / 32) - span.tileX;

				for (UINT y = firstY; y <= lastY; ++y)
				{
					const UINT base = span.rangeBase + (y - span.tileY) * span.columns;

					for (UINT x = firstX; x <= lastX; ++x)
					{
						if (splitColumns)
						{
							const auto& rows = columnBounds[x];
							const auto top = static_cast<UINT>(rectangle.y);
							const auto bottom = static_cast<UINT>(rectangle.y + rectangle.height);
							const auto outside = span.columnMode ? rows[0] >= rows[1] || top >= rows[1] || bottom <= rows[0] : (std::max)(top, y * 32) >= rows[0] && (std::min)(bottom, (y + 1) * 32) <= rows[1];

							if (outside)
								continue;
						}

						visit(base + x);
					}
				}
			};
			std::size_t references = 0;

			for (const auto& span : spans)
			{
				for (std::size_t i = span.first; i < span.end; ++i)
				{
					if (splitColumns && !span.columnMode && commands[i].mode == ESpriteMode::EffectMatrix)
						continue;

					visitTiles(span, dispatchArea(commands[i].clipped, commands[i].view), [&](UINT tile)
					           {
						           ++counts[tile];
						           ++references;
					           });
				}
			}

			if (references == 0 || references > 8388608)
				return false;

			auto& ranges = build.ranges;

			const auto boundsBase = splitColumns ? static_cast<int>(rangeElements + 1) : 0;
			const auto inputRangeElements = rangeElements + (splitColumns ? columnBounds.size() : 0);

			if (ranges.size() < inputRangeElements)
				ranges.resize(inputRangeElements);

			if (splitColumns)
				std::copy(columnBounds.begin(), columnBounds.end(), ranges.begin() + rangeElements);

			UINT offset = 0;

			for (std::size_t i = 0; i < counts.size(); ++i)
			{
				ranges[i] = { offset, counts[i] };
				counts[i] = offset;
				offset += ranges[i][1];
			}

			auto& indices = build.indices;

			if (indices.size() < references)
				indices.resize(references);

			auto& draws = build.draws;
			draws.clear();
			draws.reserve(commands.size());
			// Entry zero is a harmless palette for shadow-only segments.
			auto& colors = build.colors;
			colors.resize(512);
			auto& paletteSlots = build.paletteSlots;
			paletteSlots.clear();
			SReplayInfo replayInfo;
			replayInfo.commands = commands.size();
			replayInfo.retirable = pendingHud;
			std::size_t spanIndex = 0;

			for (const auto& command : commands)
			{
				const UINT draw = static_cast<UINT>(draws.size());
				const auto clipped = dispatchArea(command.clipped, command.view);

				while (draw >= spans[spanIndex].end)
				{
					++spanIndex;
				}

				const auto addIndex = [&](UINT tile)
				{
					indices[counts[tile]++] = draw;
				};
				visitTiles(spans[spanIndex], clipped, addIndex);

				if (splitColumns && command.mode != ESpriteMode::EffectMatrix)
					visitTiles(spans.back(), clipped, addIndex);

				UINT colorOffset = 0;

				if (command.palette != nullptr)
				{
					auto& palette = *command.palette;

					// A remembered slot is valid only if this batch has packed this exact palette there.

					if (palette.buildSlot >= paletteSlots.size() || paletteSlots[palette.buildSlot] != &palette)
					{
						palette.buildSlot = paletteSlots.size();
						paletteSlots.push_back(&palette);
						colors.insert(colors.end(), palette.values.begin(), palette.values.end());
					}

					colorOffset = static_cast<UINT>((palette.buildSlot + 1) * palette.values.size());
				}

				SConstants data{ dispatchArea(command.placed, command.view), clipped, { static_cast<UINT>(command.mode), command.factor, command.placed == command.clipped ? 0u : 1u, static_cast<std::int64_t>(command.placed.x) + command.placed.width - 1 >= command.view.width ? 1u : 0u }, { command.image != nullptr ? command.image->offset : 0u, colorOffset, 0, 0 }, { }, { }, { } };
				// Run clipping uses the original local zero even when dispatch uses root coordinates.
				data.masks[3] = pendingHud ? static_cast<UINT>(command.view.x) : 0u;

				if (command.mode == ESpriteMode::DrawArea)
				{
					const bool highColor = target.pixelBytes == 2;
					const auto& colour = command.effectColour;
					data.offsets[2] = highColor ? g16BitPixelConverter->PackColor(colour[0], colour[1], colour[2]) : g32BitPixelConverter->PackColor(colour[0], colour[1], colour[2]);
					data.offsets[3] = highColor ? 1u : command.effectHud ? 2u
					                                                     : 0u;
					data.masks[0] = highColor ? Rgb565::RedMaskUnsigned : Rgb888::RedMaskUnsigned;
					data.masks[1] = highColor ? (g16BitPixelConverter->UsesRgb565() ? Rgb565::PairedGreenMask : Rgb555::PairedGreenMask) : Rgb888::GreenMaskUnsigned;
					data.masks[2] = highColor ? 0x1Fu : IntegerRange::UInt8Maximum;
					++replayInfo.drawArea.total;
					replayInfo.drawArea.highColor += highColor;
					replayInfo.drawArea.hud += command.effectHud;
				}
				else if (command.mode == ESpriteMode::Darken)
				{
					data.offsets[3] = command.effectHud ? 2u : 0u;
					++replayInfo.darken;
				}
				else if (command.mode == ESpriteMode::ColouredGlyph || command.mode == ESpriteMode::UnicodeText)
				{
					data.offsets[3] = command.effectHud ? 2u : 0u;
					++replayInfo.textCommands;
				}
				else if (command.mode == ESpriteMode::BitmapTile)
				{
					++replayInfo.batchedTileFills;
				}
				else if (command.mode == ESpriteMode::BitmapImage || command.mode == ESpriteMode::BitmapComposite)
				{
					++replayInfo.batchedBitmapImages;
					replayInfo.minimapCopies += command.factor == static_cast<UINT>(EBitmapImageMode::MinimapCopy);
					replayInfo.minimapFrameBlends += command.factor == static_cast<UINT>(EBitmapImageMode::Composite);
					replayInfo.colourKeyedCopies += command.factor == static_cast<UINT>(EBitmapImageMode::ColourKeyed);
				}
				else
				{
					data.offsets[3] = command.effectHud ? 2u : 0u;
					replayInfo.hudSprites += command.effectHud;
					replayInfo.doubleByteNormal += command.mode == ESpriteMode::DoubleByteNormal;
					replayInfo.hudShadedAlpha += command.effectHud && command.mode == ESpriteMode::ShadedAlpha;
					replayInfo.timeMasks += command.mode == ESpriteMode::TimeMask || command.mode == ESpriteMode::ShadowTimeMask;

					for (UINT i = 0; i < 3; ++i)
					{
						data.masks[i] = g32BitPixelConverter->GetChannelMask(i);
						data.rightShifts[i] = g32BitPixelConverter->GetChannelRightShift(i);
						data.leftShifts[i] = g32BitPixelConverter->GetChannelLeftShift(i);
					}
				}

				draws.push_back(data);
			}

			buildBufferGrows += build.RetainedBytes() > retainedBefore;

			phases.Next(EPhase::Inputs);

			if (!UpdateInput(inputs[0], colors.data(), static_cast<UINT>(colors.size() * sizeof(UINT)), sizeof(UINT), false) || !UpdateInput(inputs[1], draws.data(), static_cast<UINT>(draws.size() * sizeof(SConstants)), sizeof(SConstants), true) || !UpdateInput(inputs[2], ranges.data(), static_cast<UINT>(inputRangeElements * sizeof(ranges[0])), sizeof(ranges[0]), true) || !UpdateInput(inputs[3], indices.data(), static_cast<UINT>(references * sizeof(UINT)), sizeof(UINT), false))
				return false;

			phases.Next(EPhase::Replay);
			// BOBs replay from their owners. Bitmap snapshots and Unicode masks remain owned until replay.
			auto replayCommands = commands;

			for (auto& command : replayCommands)
			{
				if (command.image != nullptr && command.image->snapshot)
				{
					auto& image = *command.image;

					if (image.replaySlot >= replayInfo.assets.size() || replayInfo.assets[image.replaySlot].owner.get() != &image)
					{
						image.replaySlot = replayInfo.assets.size();
						replayInfo.assets.push_back({ command.image, image.ReplayBytes() });
					}
				}
				else
				{
					command.image.reset();
				}
			}

			auto replay = [root = target.root, view = target.view, hud = pendingHud, recorded = std::move(replayCommands)]()
			{
				if (hud)
				{
					Replay(root, recorded, true);
				}
				else
				{
					CBitmap alias(root, view);
					Replay(&alias, recorded);
				}
			};

			phases.Next(EPhase::Journal);

			if (!bitmaps->Commit(target, dirty, std::move(replay), replayInfo))
				return false;

			phases.Next(EPhase::Dispatch);
			drawAreaCommands += replayInfo.drawArea.total;
			darkenCommands += replayInfo.darken;
			batchRecorded = true;
			ID3D11ShaderResourceView* empty = nullptr;
			context->PSSetShaderResources(0, 1, &empty);
			ID3D11UnorderedAccessView* output = target.output;
			ID3D11Buffer* constantBuffer = constants.Get();
			context->CSSetUnorderedAccessViews(0, 1, &output, nullptr);
			context->CSSetConstantBuffers(0, 1, &constantBuffer);
			ID3D11ShaderResourceView* resources[] = { imagePools[0].view.Get(), inputs[0].view.Get(), inputs[1].view.Get(), inputs[2].view.Get(), inputs[3].view.Get(), imagePools[1].view.Get() };
			context->CSSetShaderResources(0, 6, resources);

			// Dispatch boundaries preserve matrix read dependencies. Ordinary spans own independent pixels.

			for (const auto& span : spans)
			{
				const SFrame frame{ span.dirty, { span.tileX, span.tileY, span.columns, static_cast<UINT>(target.view.height) }, { target.view.x, target.view.y, static_cast<int>(span.rangeBase), boundsBase } };
				context->CSSetShader(span.columnMode ? columnShader.Get() : shader.Get(), nullptr, 0);
				context->UpdateSubresource(constants.Get(), 0, nullptr, &frame, 0, 0);
				auto* gpuSample = BeginGpuSample(span.columnMode, span.dirty, span.end - span.first);

				if (span.columnMode)
				{
					context->Dispatch((span.dirty.width + 63) / 64, 1, 1);
					++matrixDispatches;
				}
				else
				{
					context->Dispatch((span.dirty.width + 7) / 8, (span.dirty.height + 7) / 8, 1);
					++pixelDispatches;
					parallelCommands += columnMode && !splitColumns ? span.end - span.first : 0;
				}

				EndGpuSample(gpuSample);
			}

			mixedBatches += columnMode && spans.size() > 1;
			legacyMatrixBatches += legacyColumns && !splitColumns;
			splitColumnBatches += splitColumns;
			independentColumnPixels += splitColumns ? independentPixels : 0;

			Unbind();

			if (columnMode)
				++columnBatches;

			phases.Next(EPhase::Checkpoint);
			bitmaps->CheckpointIfFull();
			phases.Next(EPhase::Cleanup);
			phases.completed = true;

			return true;
		}
	};

	CSpriteRenderer::CSpriteRenderer(ID3D11Device* device, ID3D11DeviceContext* context) : mState(std::make_unique<SState>())
	{
		mState->device = device;
		mState->context = context;
		mState->bitmaps = std::make_unique<CBitmapRenderer>(device, context);
		gSpriteService = this;
	}

	CSpriteRenderer::~CSpriteRenderer()
	{
		Flush("device_release");
		CSoftwareScope scope;
		mState->bitmaps->Checkpoint("device_release");

		if (gSpriteService == this)
			gSpriteService = nullptr;
	}

	bool CSpriteRenderer::Begin(CBitmap* bitmap, bool resetTiming)
	{
		SBitmapTarget target;

		if (mState->disabled || !mState->bitmaps->IsUsable() || mState->device->GetFeatureLevel() < D3D_FEATURE_LEVEL_11_0 || !mState->bitmaps->ResolveDrawTarget(bitmap, target))
			return false;

		const bool hud = target.root == gGuiRoot;

		if (!mState->CanAppend(bitmap, target, hud))
			Flush("target_change");

		if (mState->disabled || !mState->bitmaps->IsUsable())
			return false;

		mState->bitmap = bitmap;
		mState->drawTarget = target;
		mState->restrictedTarget = Read<UINT>(bitmap, BitmapOffset::Depth) == 1 || NXSys2DApp::IsRemasterHudBitmap(bitmap);

		if (resetTiming && !hud)
			mState->bitmaps->BeginPass();

		return true;
	}

	bool CSpriteRenderer::Uses(const CBitmap* bitmap) const
	{

		return bitmap == nullptr || Root(bitmap) == mState->pendingRoot;
	}

	bool CSpriteRenderer::Submit(const void* manager, UINT id, CBitmap* bitmap, std::int32_t x, std::int32_t y, CPalette* palette, ESpriteMode mode, UINT factor, const SColorRGB* effectColour)
	{
		const bool drawArea = mode == ESpriteMode::DrawArea;
		const bool colouredGlyph = mode == ESpriteMode::ColouredGlyph;
		const bool needsPalette = mode != ESpriteMode::Shadow && mode != ESpriteMode::ShadowTimeMask && mode != ESpriteMode::EffectMatrix && !drawArea && !colouredGlyph;

		if (mState->disabled || !mState->bitmaps->IsUsable() || bitmap != mState->bitmap || manager == nullptr || (needsPalette && palette == nullptr) || (drawArea && effectColour == nullptr) || (mode == ESpriteMode::Transparency && factor > 256))
			return false;

		const bool hud = mState->restrictedTarget && Read<UINT>(bitmap, BitmapOffset::Depth) == 2;
		const bool hudMode = mode == ESpriteMode::Normal || mode == ESpriteMode::DoubleByteNormal || mode == ESpriteMode::Shade || mode == ESpriteMode::Alpha || mode == ESpriteMode::ShadedAlpha || mode == ESpriteMode::Transparency || mode == ESpriteMode::TimeMask || mode == ESpriteMode::Shadow || mode == ESpriteMode::ShadowTimeMask || colouredGlyph;

		if (mState->restrictedTarget && !drawArea && (!hud || !hudMode))
			return false;

		// Windows 0049BF5A skips missing IDs and every BOB type except the indexed-byte format.

		if (mode == ESpriteMode::Shade && BobManager_GetBobType(manager, id) != 1)
			return true;

		// Windows 00464314 accepts only double-byte BOBs and copies the complete palette value.

		if (mode == ESpriteMode::DoubleByteNormal && BobManager_GetBobType(manager, id) != 4)
			return true;

		// Windows 0049B939..0049B961 returns for missing IDs and non-shadow BOBs.

		if (mode == ESpriteMode::Shadow && BobManager_GetBobType(manager, id) != 2)
		{
			++mState->noopShadows;

			return true;
		}

		// Windows 00498131..00498150 and 004981CE..004981D4 ignore missing/non-byte masks.

		if (mode == ESpriteMode::EffectMatrix && BobManager_GetBobType(manager, id) != 1)
		{
			++mState->noopMatrices;

			return true;
		}

		if (drawArea)
		{
			const auto type = BobManager_GetBobType(manager, id);

			if (type != 1 && type != 4)
				return true;
		}

		const UINT index = id - Read<UINT>(manager, BobManagerOffset::FirstBobId);

		if (index >= Read<UINT>(manager, BobManagerOffset::BobCount))
			return mode == ESpriteMode::Normal || colouredGlyph || mode == ESpriteMode::ShadedAlpha;

		try
		{
			auto image = mState->Image(manager, index);
			const UINT expected = mode == ESpriteMode::Shadow ? 2 : mode == ESpriteMode::Alpha || mode == ESpriteMode::ShadedAlpha || mode == ESpriteMode::DoubleByteNormal || mode == ESpriteMode::TimeMask ? 4
			                                                                                                                                                                                                 : 1;

			if (image == nullptr || (drawArea ? image->type != 1 && image->type != 4 : image->type != expected))
				return false;

			auto placed = image->rectangle;
			const auto px = static_cast<std::int64_t>(placed.x) + x, py = static_cast<std::int64_t>(placed.y) + y;

			if (px < -1048576 || px > 1048576 || py < -1048576 || py > 1048576)
				return false;

			placed.x = static_cast<std::int32_t>(px);
			placed.y = static_cast<std::int32_t>(py);

			if (!placed.IsTouching(bitmap->GetRectangle()))
				return true;

			auto clipped = placed;
			clipped.CutInside(bitmap->GetRectangle());
			auto colors = needsPalette ? mState->Palette(palette, mode) : nullptr;

			if (needsPalette && colors == nullptr)
				return false;

			SState::SCommand command{ manager, id, x, y, mode, factor, placed, clipped, image, colors };
			command.effectHud = hud;

			if (drawArea)
				command.effectColour = { effectColour->red, effectColour->green, effectColour->blue };

			return mState->Queue(*this, std::move(command));
		}
		catch (const std::bad_alloc&)
		{

			return false;
		}
	}

	bool CSpriteRenderer::DrawArea(const void* manager, UINT id, CBitmap* bitmap, std::int32_t x, std::int32_t y, const SColorRGB* colour, std::int32_t strength)
	{

		return mState->OnTarget(*this, bitmap, [&]()
		                        {

			                        return Submit(manager, id, bitmap, x, y, nullptr, ESpriteMode::DrawArea, static_cast<UINT>(strength), colour);
		                        });
	}

	bool CSpriteRenderer::DrawSprite(const void* manager, UINT id, CBitmap* bitmap, int x, int y, CPalette* palette, ESpriteMode mode, UINT factor)
	{

		return mState->OnTarget(*this, bitmap, [&]()
		                        {

			                        return Submit(manager, id, bitmap, x, y, palette, mode, factor);
		                        },
		                        false);
	}

	bool CSpriteRenderer::UnicodeText(CBitmap* bitmap, const SRectangle& placed, const UINT* pixels, UINT colour)
	{
		if (mState->disabled || !mState->bitmaps->IsUsable())
			return false;

		if (!placed.IsTouching(bitmap->GetRectangle()))
			return true;

		auto clipped = placed;
		clipped.CutInside(bitmap->GetRectangle());
		const auto size = static_cast<std::size_t>(clipped.width) * clipped.height;

		if (size > 4194304)
			return false;

		auto image = std::make_shared<SState::SImage>();
		image->snapshot = true;
		image->pixels.resize(size);
		image->bytes = size * sizeof(SState::SPixel);
		const auto* source = pixels + static_cast<std::size_t>(clipped.y - placed.y) * placed.width + (clipped.x - placed.x);

		for (int y = 0; y < clipped.height; ++y)
		{
			const auto* input = source + static_cast<std::size_t>(y) * placed.width;
			auto* output = image->pixels.data() + static_cast<std::size_t>(y) * clipped.width;

			for (int x = 0; x < clipped.width; ++x)
			{
				const auto alpha = input[x] & 255u;
				output[x].value = alpha == 0 ? 0u : 65536u | alpha;
			}
		}

		return mState->OnTarget(*this, bitmap, [&]()
		                        {

			                        return mState->Queue(*this, { nullptr, 0, 0, 0, ESpriteMode::UnicodeText, colour, clipped, clipped, std::move(image), nullptr });
		                        },
		                        false);
	}

	bool CSpriteRenderer::QueueTile(const CBitmap* source, CBitmap* destination, int x, int y)
	{
		if (gGuiRoot == nullptr || Root(destination) != gGuiRoot || x < -1048576 || y < -1048576 || !mState->bitmaps->CanSnapshotTile(source, destination))
			return false;

		const auto& bounds = destination->GetRectangle();

		if (x >= bounds.width || y >= bounds.height)
			return true;

		try
		{
			auto image = mState->TileImage(source);

			if (image == nullptr)
				return false;

			const SRectangle placed(x, y, image->rectangle.width, image->rectangle.height);
			const int left = (std::max)(x, 0), top = (std::max)(y, 0);
			const SRectangle clipped(left, top, bounds.width - left, bounds.height - top);

			return mState->OnTarget(*this, destination, [&]()
			                        {

				                        return mState->Queue(*this, { nullptr, 0, x, y, ESpriteMode::BitmapTile, 0, placed, clipped, image, nullptr });
			                        },
			                        false);
		}
		catch (const std::bad_alloc&)
		{

			return false;
		}
	}

	bool CSpriteRenderer::QueueBitmapImage(const CBitmap* source, CBitmap* destination, int x, int y, EBitmapImageMode mode, std::uint8_t colourKey)
	{
		if (gGuiRoot == nullptr || Root(destination) != gGuiRoot || Uses(source) || !mState->bitmaps->CanSnapshotImage(source, destination, mode) || x < -1048576 || x > 1048576 || y < -1048576 || y > 1048576)
			return false;

		const auto& bounds = destination->GetRectangle();
		SRectangle clipped(x, y, source->GetRectangle().width, source->GetRectangle().height);

		if (!clipped.IsTouching(bounds))
			return true;

		clipped.CutInside(bounds);

		try
		{
			// Capture pixels and converted palette now, before the source can change or be destroyed.
			auto image = mState->BitmapImage(source, clipped, clipped.x - x, clipped.y - y, mode == EBitmapImageMode::ColourKeyed, colourKey);

			if (image == nullptr)
				return false;

			const auto drawMode = mode == EBitmapImageMode::Composite ? ESpriteMode::BitmapComposite : ESpriteMode::BitmapImage;

			return mState->OnTarget(*this, destination, [&]()
			                        {

				                        return mState->Queue(*this, { nullptr, 0, x, y, drawMode, static_cast<UINT>(mode), clipped, clipped, image, nullptr });
			                        },
			                        false);
		}
		catch (const std::bad_alloc&)
		{

			return false;
		}
	}

	bool CSpriteRenderer::Darken(CBitmap* bitmap, const SRectangle& rectangle, std::uint8_t red, std::uint8_t green, std::uint8_t blue)
	{

		return mState->OnTarget(*this, bitmap, [&]()
		                        {

			                        return SubmitDarken(bitmap, rectangle, red, green, blue);
		                        });
	}

	bool CSpriteRenderer::SubmitDarken(CBitmap* bitmap, const SRectangle& rectangle, std::uint8_t red, std::uint8_t green, std::uint8_t blue)
	{
		if (mState->disabled || !mState->bitmaps->IsUsable() || bitmap != mState->bitmap || rectangle.x < -1048576 || rectangle.x > 1048576 || rectangle.y < -1048576 || rectangle.y > 1048576 || rectangle.width < -1048576 || rectangle.width > 1048576 || rectangle.height < -1048576 || rectangle.height > 1048576)
			return false;

		auto clipped = rectangle;
		clipped.Validate();

		if (!clipped.IsTouching(bitmap->GetRectangle()))
			return true;

		clipped.CutInside(bitmap->GetRectangle());

		if (clipped.width <= 0 || clipped.height <= 0)
			return true;

		const auto depth = Read<UINT>(bitmap, BitmapOffset::Depth);

		if (depth == 1 && g16BitPixelConverter == nullptr)
			return true;

		const UINT mask = depth == 1 ? g16BitPixelConverter->PackColor(red, green, blue) : g32BitPixelConverter->PackColor(red, green, blue);

		try
		{
			SState::SCommand command{ nullptr, 0, 0, 0, ESpriteMode::Darken, mask, clipped, clipped, nullptr, nullptr };
			command.effectHud = depth == 2 && NXSys2DApp::IsRemasterHudBitmap(bitmap);

			return mState->Queue(*this, std::move(command));
		}
		catch (const std::bad_alloc&)
		{

			return false;
		}
	}

	CBitmapRenderer& CSpriteRenderer::Bitmaps()
	{

		return *mState->bitmaps;
	}

	bool CSpriteRenderer::SubmitFill(CBitmap* bitmap, const SRectangle& rectangle, UINT color)
	{
		const auto depth = Read<UINT>(bitmap, BitmapOffset::Depth);

		if (mState->disabled || !mState->bitmaps->IsUsable() || bitmap != mState->bitmap || (depth != 1 && depth != 2) || Read<const void*>(bitmap, BitmapOffset::RawMemory) == nullptr)
			return false;

		// Leave extreme original wraparound cases to the unchanged CPU implementation.

		if (rectangle.x < -1048576 || rectangle.x > 1048576 || rectangle.y < -1048576 || rectangle.y > 1048576 || rectangle.width < -1048576 || rectangle.width > 1048576 || rectangle.height < -1048576 || rectangle.height > 1048576)
			return false;

		auto placed = rectangle;
		placed.Validate();

		if (placed.width <= 0 || placed.height <= 0 || !placed.IsTouching(bitmap->GetRectangle()))
			return true;

		auto clipped = placed;
		clipped.CutInside(bitmap->GetRectangle());

		try
		{
			return mState->Queue(*this, { nullptr, 0, 0, 0, ESpriteMode::SolidFill, color, placed, clipped, nullptr, nullptr });
		}
		catch (const std::bad_alloc&)
		{

			return false;
		}
	}

	bool CSpriteRenderer::SubmitRemap(CBitmap* bitmap, const UINT* table)
	{
		if (mState->disabled || !mState->bitmaps->IsUsable() || mState->restrictedTarget || bitmap != mState->bitmap || table == nullptr)
			return false;

		try
		{
			if (mState->remapPalette == nullptr || std::memcmp(mState->remapPalette->values.data() + 256, table, 1024) != 0)
			{
				auto palette = std::make_shared<SState::SPalette>();
				std::memcpy(palette->values.data() + 256, table, 1024);
				mState->remapPalette = std::move(palette);
			}

			const auto area = bitmap->GetRectangle();
			return mState->Queue(*this, { nullptr, 0, 0, 0, ESpriteMode::PaletteRemap, 0, area, area, nullptr, mState->remapPalette });
		}
		catch (const std::bad_alloc&)
		{

			return false;
		}
	}

	bool CSpriteRenderer::Tracks(const CBitmap* bitmap) const
	{

		return mState->bitmaps->Tracks(bitmap);
	}

	void CSpriteRenderer::CpuAccess(const CBitmap* bitmap, const char* reason)
	{
		CSoftwareScope scope;
		mState->bitmaps->CpuAccess(bitmap, reason);
	}

	void CSpriteRenderer::ReleaseBitmap(const CBitmap* bitmap)
	{
		CSoftwareScope scope;
		mState->bitmaps->ReleaseBitmap(bitmap);
	}

	bool CSpriteRenderer::Copy(const CBitmap* source, CBitmap* destination, int x, int y, bool halfSize)
	{
		CSoftwareScope scope;

		try
		{
			return mState->bitmaps->Copy(source, destination, x, y, halfSize);
		}
		catch (const std::bad_alloc&)
		{
			mState->bitmaps->Recover("copy_memory");

			return false;
		}
	}

	bool CSpriteRenderer::CopyWrapped(const CBitmap* source, CBitmap* destination, const SRectangle& window, bool zoomDrawing)
	{
		CSoftwareScope scope;

		try
		{
			return mState->bitmaps->CopyWrapped(source, destination, window, zoomDrawing);
		}
		catch (const std::bad_alloc&)
		{
			mState->bitmaps->Recover("wrapped_copy_memory");

			return false;
		}
	}

	bool CSpriteRenderer::Tile(const CBitmap* source, CBitmap* destination, int x, int y)
	{
		CSoftwareScope scope;

		try
		{
			return mState->bitmaps->Tile(source, destination, x, y);
		}
		catch (const std::bad_alloc&)
		{
			mState->bitmaps->Recover("tile_memory");

			return false;
		}
	}

	bool CSpriteRenderer::DrawBitmapImage(const CBitmap* source, CBitmap* destination, int x, int y, EBitmapImageMode mode, std::uint8_t colourKey)
	{
		CSoftwareScope scope;

		try
		{
			return mState->bitmaps->DrawBitmapImage(source, destination, x, y, mode, colourKey);
		}
		catch (const std::bad_alloc&)
		{
			mState->bitmaps->Recover("hud_image_memory");

			return false;
		}
	}

	bool CSpriteRenderer::ClearHud(CBitmap* bitmap, UINT colour)
	{
		CSoftwareScope scope;

		try
		{
			return mState->bitmaps->ClearHud(bitmap, colour);
		}
		catch (const std::bad_alloc&)
		{
			mState->bitmaps->Recover("hud_clear_memory");

			return false;
		}
	}

	ID3D11ShaderResourceView* CSpriteRenderer::GetBitmapImage(CBitmap* bitmap, bool allowHud)
	{
		Flush("gpu_present");
		CSoftwareScope scope;

		try
		{
			return mState->bitmaps->GetImage(bitmap, allowHud);
		}
		catch (const std::bad_alloc&)
		{
			mState->bitmaps->Recover("present_memory");

			return nullptr;
		}
	}

	void CSpriteRenderer::Flush(const char* reason)
	{
		if (mState->commands.empty())
		{

			return;
		}

		const CFramePhaseScope profile(EFramePhase::Sprites);
		CSoftwareScope scope;
		gPendingSprites = false;
		mState->batchRecorded = false;
		mState->flushReason = reason;
		const auto started = GetTickCount64();
		bool success = false;

		try
		{
			success = mState->Render();
		}
		catch (const std::bad_alloc&)
		{
			mState->Unbind();
		}

		if (!success)
		{
			mState->bitmaps->Recover(reason);

			if (!mState->batchRecorded)
				SState::Replay(mState->pendingBitmap, mState->commands, mState->pendingHud);

			mState->disabled = true;
			Logging::Event(Logging::ECategory::Renderer, "sprite_software_fallback", "sprites=%zu; hardware sprites disabled for this device", mState->commands.size());
		}

		mState->disabled = mState->disabled || !mState->bitmaps->IsUsable();
		mState->build.paletteSlots.clear();

		if (mState->build.RetainedBytes() > SState::SBuildBuffers::RetainedLimit)
		{
			mState->build = { };
			++mState->buildBufferTrims;
		}

		if (Logging::Enabled(Logging::ECategory::Renderer))
		{
			const auto finished = GetTickCount64();

			if (mState->summaryStart == 0)
				mState->summaryStart = started;

			++mState->batches;

			if (mState->pendingHud)
			{
				++mState->hudBatches;
				mState->groupedHudCommands += mState->commands.size();
				const auto& firstView = mState->commands.front().view;
				mState->mixedViewHudBatches += std::any_of(mState->commands.begin() + 1, mState->commands.end(), [&](const auto& command)
				                                           {

					                                           return !(command.view == firstView);
				                                           });
			}

			const auto fills = static_cast<std::uint64_t>(std::count_if(mState->commands.begin(), mState->commands.end(), [](const auto& command)
			                                                            {

				                                                            return command.mode == ESpriteMode::SolidFill;
			                                                            }));
			const auto matrices = static_cast<std::uint64_t>(std::count_if(mState->commands.begin(), mState->commands.end(), [](const auto& command)
			                                                               {

				                                                               return command.mode == ESpriteMode::EffectMatrix;
			                                                               }));
			mState->fills += fills;
			mState->matrixCommands += matrices;
			const auto remaps = static_cast<std::uint64_t>(std::count_if(mState->commands.begin(), mState->commands.end(), [](const auto& command)
			                                                             {

				                                                             return command.mode == ESpriteMode::PaletteRemap;
			                                                             }));
			mState->remaps += remaps;
			mState->sprites += mState->commands.size() - fills - matrices - remaps;
			mState->maxBatchCommands = (std::max)(mState->maxBatchCommands, static_cast<std::uint64_t>(mState->commands.size()));

			if (std::strcmp(reason, "pass_end") == 0)
			{
				++mState->passEnds;
			}
			else
			{
				++mState->queueBreaks;
			}

			mState->renderMilliseconds += finished - started;
			auto* barrier = &mState->barrierSummaries.back();

			for (std::size_t i = 0; i + 1 < mState->barrierSummaries.size(); ++i)
			{
				auto& entry = mState->barrierSummaries[i];

				if (entry.reason == nullptr || std::strcmp(entry.reason, reason) == 0)
				{
					entry.reason = reason;
					barrier = &entry;
					break;
				}
			}

			if (barrier->reason == nullptr)
				barrier->reason = "other";

			++barrier->batches;
			barrier->commands += mState->commands.size();
			barrier->submitMilliseconds += finished - started;

			if (mState->diagnosticBatches++ < 8 || mState->disabled)
				Logging::Event(Logging::ECategory::Renderer, "sprite_hardware_batch", "revision=36 reason=%s commands=%zu fills=%llu matrices=%llu submit_ms=%llu success=%u disabled=%u", reason, mState->commands.size(), static_cast<unsigned long long>(fills), static_cast<unsigned long long>(matrices), static_cast<unsigned long long>(finished - started), static_cast<unsigned>(success), static_cast<unsigned>(mState->disabled));

			if (finished - mState->summaryStart >= 5000)
			{
				mState->ReportProfiles();
				Logging::Event(Logging::ECategory::Renderer, "sprite_hardware_summary", "revision=36 batches=%llu hud_batches=%llu hud_mixed_view_batches=%llu hud_batch_commands=%llu sprites=%llu fills=%llu matrices=%llu column_batches=%llu remaps=%llu draw_area_commands=%llu darken_commands=%llu noop_matrices=%llu queue_breaks=%llu pass_ends=%llu max_batch_commands=%llu noop_shadows=%llu sprite_uploads=%llu sprite_upload_bytes=%llu pool_resets=%llu pool_capacity_bytes=%zu pool_used_bytes=%zu cached_bytes=%zu render_submit_ms=%llu input_buffer_grows=%llu input_buffer_updates=%llu input_upload_bytes=%llu bitmap_cache_bytes=%zu", static_cast<unsigned long long>(mState->batches), static_cast<unsigned long long>(mState->hudBatches), static_cast<unsigned long long>(mState->mixedViewHudBatches), static_cast<unsigned long long>(mState->groupedHudCommands), static_cast<unsigned long long>(mState->sprites), static_cast<unsigned long long>(mState->fills), static_cast<unsigned long long>(mState->matrixCommands), static_cast<unsigned long long>(mState->columnBatches), static_cast<unsigned long long>(mState->remaps), static_cast<unsigned long long>(mState->drawAreaCommands), static_cast<unsigned long long>(mState->darkenCommands), static_cast<unsigned long long>(mState->noopMatrices), static_cast<unsigned long long>(mState->queueBreaks), static_cast<unsigned long long>(mState->passEnds), static_cast<unsigned long long>(mState->maxBatchCommands), static_cast<unsigned long long>(mState->noopShadows), static_cast<unsigned long long>(mState->uploads), static_cast<unsigned long long>(mState->uploadBytes), static_cast<unsigned long long>(mState->poolResets), mState->imagePools[0].capacity + mState->imagePools[1].capacity, mState->imagePools[0].used + mState->imagePools[1].used, mState->cacheBytes, static_cast<unsigned long long>(mState->renderMilliseconds), static_cast<unsigned long long>(mState->inputBufferGrows), static_cast<unsigned long long>(mState->inputBufferUpdates), static_cast<unsigned long long>(mState->inputUploadBytes), mState->bitmapCacheBytes);

				for (std::size_t i = 0; i < mState->imagePools.size(); ++i)
				{
					auto& pool = mState->imagePools[i];
					Logging::Event(Logging::ECategory::Renderer, "sprite_image_pool_summary", "revision=36 kind=%s uploads=%llu upload_bytes=%llu resets=%llu capacity_bytes=%zu used_bytes=%zu growth_copies=%llu growth_copy_bytes=%llu", i == 0 ? "sprites" : "snapshots", static_cast<unsigned long long>(pool.uploads), static_cast<unsigned long long>(pool.uploadBytes), static_cast<unsigned long long>(pool.resets), pool.capacity, pool.used, static_cast<unsigned long long>(pool.growthCopies), static_cast<unsigned long long>(pool.growthCopyBytes));
					pool.uploads = pool.uploadBytes = pool.resets = pool.growthCopies = pool.growthCopyBytes = 0;
				}

				Logging::Event(Logging::ECategory::Renderer, "sprite_hud_budget_summary", "revision=36 shared_image_reuses=%llu command_limits=%llu tile_limits=%llu image_limits=%llu replay_limits=%llu", static_cast<unsigned long long>(mState->sharedImageReuses), static_cast<unsigned long long>(mState->hudLimits[0]), static_cast<unsigned long long>(mState->hudLimits[1]), static_cast<unsigned long long>(mState->hudLimits[2]), static_cast<unsigned long long>(mState->hudLimits[3]));
				mState->sharedImageReuses = 0;
				mState->hudLimits = { };

				Logging::Event(Logging::ECategory::Renderer, "sprite_snapshot_transfer_summary", "revision=36 source_creates=%llu source_evictions=%llu full_uploads=%llu delta_uploads=%llu unchanged_reuses=%llu gpu_copies=%llu update_calls=%llu upload_bytes_saved=%llu source_bytes=%zu source_count=%zu", static_cast<unsigned long long>(mState->snapshotSourceCreates), static_cast<unsigned long long>(mState->snapshotSourceEvictions), static_cast<unsigned long long>(mState->snapshotFullUploads), static_cast<unsigned long long>(mState->snapshotDeltaUploads), static_cast<unsigned long long>(mState->snapshotSourceReuses), static_cast<unsigned long long>(mState->snapshotSourceCopies), static_cast<unsigned long long>(mState->snapshotUpdateCalls), static_cast<unsigned long long>(mState->snapshotUploadBytesSaved), mState->snapshotSourceBytes, mState->snapshotSources.size());
				mState->snapshotSourceCreates = mState->snapshotSourceEvictions = mState->snapshotFullUploads = mState->snapshotDeltaUploads = 0;
				mState->snapshotSourceReuses = mState->snapshotSourceCopies = mState->snapshotUpdateCalls = mState->snapshotUploadBytesSaved = 0;
				Logging::Event(Logging::ECategory::Renderer, "sprite_snapshot_slot_summary", "revision=36 reused_slots=%llu avoided_copy_bytes=%llu", static_cast<unsigned long long>(mState->snapshotSlotReuses), static_cast<unsigned long long>(mState->snapshotSlotBytes));
				mState->snapshotSlotReuses = mState->snapshotSlotBytes = 0;

				Logging::Event(Logging::ECategory::Renderer, "sprite_span_summary", "revision=36 mixed_batches=%llu pixel_dispatches=%llu matrix_dispatches=%llu parallel_commands_in_mixed=%llu legacy_matrix_batches=%llu split_column_batches=%llu independent_pixels=%llu", static_cast<unsigned long long>(mState->mixedBatches), static_cast<unsigned long long>(mState->pixelDispatches), static_cast<unsigned long long>(mState->matrixDispatches), static_cast<unsigned long long>(mState->parallelCommands), static_cast<unsigned long long>(mState->legacyMatrixBatches), static_cast<unsigned long long>(mState->splitColumnBatches), static_cast<unsigned long long>(mState->independentColumnPixels));
				mState->mixedBatches = mState->pixelDispatches = mState->matrixDispatches = mState->parallelCommands = mState->legacyMatrixBatches = mState->splitColumnBatches = mState->independentColumnPixels = 0;
				Logging::Event(Logging::ECategory::Renderer, "sprite_build_buffer_summary", "revision=36 growth_batches=%llu trims=%llu retained_bytes=%zu", static_cast<unsigned long long>(mState->buildBufferGrows), static_cast<unsigned long long>(mState->buildBufferTrims), mState->build.RetainedBytes());
				mState->buildBufferGrows = mState->buildBufferTrims = 0;

				for (auto& entry : mState->barrierSummaries)
				{
					if (entry.batches != 0)
						Logging::Event(Logging::ECategory::Renderer, "sprite_hardware_barrier_summary", "revision=36 reason=%s batches=%llu commands=%llu submit_ms=%llu", entry.reason, static_cast<unsigned long long>(entry.batches), static_cast<unsigned long long>(entry.commands), static_cast<unsigned long long>(entry.submitMilliseconds));

					entry.batches = entry.commands = entry.submitMilliseconds = 0;
				}

				mState->summaryStart = finished;
				mState->batches = mState->sprites = mState->uploads = mState->renderMilliseconds = 0;
				mState->hudBatches = mState->mixedViewHudBatches = mState->groupedHudCommands = 0;
				mState->fills = mState->queueBreaks = mState->passEnds = mState->maxBatchCommands = 0;
				mState->uploadBytes = mState->poolResets = mState->noopShadows = 0;
				mState->inputBufferGrows = mState->inputBufferUpdates = mState->inputUploadBytes = 0;
				mState->noopMatrices = mState->matrixCommands = mState->columnBatches = mState->remaps = mState->drawAreaCommands = mState->darkenCommands = 0;
			}
		}

		mState->commands.clear();
		mState->pendingRoot = nullptr;
		mState->pendingBitmap = nullptr;
		mState->pendingHud = false;
		mState->pendingTileReferences = 0;
		mState->pendingImages.clear();
		mState->pendingImageBytes = { };
		mState->pendingReplayBytes = 0;
	}

	bool CSpriteRenderer::DefersHudBatch() const
	{

		return mState->pendingHud;
	}

	void CSpriteRenderer::FinishPass()
	{
		if (!DefersHudBatch())
			Flush("pass_end");
	}

	void CSpriteRenderer::Invalidate(const void* manager)
	{
		Flush("owner_change");
		CSoftwareScope scope;
		mState->bitmaps->Checkpoint("owner_change");
		auto found = mState->images.find(manager);

		if (found != mState->images.end())
		{
			for (const auto& image : found->second)
			{
				mState->cacheBytes -= image.second->bytes;
			}

			mState->images.erase(found);
		}
	}

	void CSpriteRenderer::LogShadeFallback(const void* manager, UINT id, CBitmap* bitmap, int x, int y, CPalette* palette, UINT factor)
	{
		if (!Logging::Enabled(Logging::ECategory::Renderer) || mState->disabled || !mState->bitmaps->IsUsable() || mState->shadeFallbackSamples >= 24 || manager == nullptr || bitmap == nullptr)
		{

			return;
		}

		++mState->shadeFallbackSamples;
		const auto depth = Read<UINT>(bitmap, BitmapOffset::Depth);
		const auto* bounds = static_cast<const SRectangle*>(BobManager_GetBobAreaRectanglePtr(manager, id));
		const SRectangle missing(0, 0, 0, 0);
		const auto& bob = bounds != nullptr ? *bounds : missing;
		SBitmapTarget target;
		const char* reason = depth != 2 ? "depth" : palette == nullptr                                ? "palette"
		                                        : !mState->bitmaps->ResolveDrawTarget(bitmap, target) ? "target"
		                                                                                              : "image_or_submission";
		Logging::Event(Logging::ECategory::Renderer, "sprite_shade_cpu", "revision=36 reason=%s id=%u type=%u depth=%u brightness=%u x=%d y=%d bob=%d,%d,%d,%d target=%dx%d active_target=%u same_root=%u", reason, id, BobManager_GetBobType(manager, id), depth, factor, x, y, bob.x, bob.y, bob.width, bob.height, bitmap->GetRectangle().width, bitmap->GetRectangle().height, bitmap == mState->bitmap, Root(bitmap) == mState->drawTarget.root);
	}

	static CSpriteRenderer* EffectRenderer()
	{
		if (gActiveSprites != nullptr)
			return gActiveSprites;

		if (gSpriteService != nullptr)
			return gSpriteService;

		auto* application = NXSys2DApp::CApplication::sTheObjectPtr;
		auto* display = application != nullptr ? application->GetDisplay() : nullptr;

		return display != nullptr ? display->GetSpriteRenderer() : nullptr;
	}

	bool SubmitHardwareSprite(const void* manager, UINT id, CBitmap* bitmap, std::int32_t x, std::int32_t y, CPalette* palette, ESpriteMode mode, UINT factor)
	{
		if (gReplayingSprites)
			return false;

		if (gActiveSprites != nullptr && gActiveSprites->Submit(manager, id, bitmap, x, y, palette, mode, factor))
			return true;

		if (bitmap == nullptr || !IsHardwareRendererSelected())
			return false;

		auto* renderer = EffectRenderer();

		if (Read<UINT>(bitmap, BitmapOffset::Depth) != 2)
		{
			if (renderer != nullptr && mode == ESpriteMode::Shade)
				renderer->LogShadeFallback(manager, id, bitmap, x, y, palette, factor);

			return false;
		}

		auto* application = NXSys2DApp::CApplication::sTheObjectPtr;
		auto* display = application != nullptr ? application->GetDisplay() : nullptr;

		// Scratch bitmaps are consumed by the CPU and can lose their HUD designation before replay.

		const bool hud = display != nullptr && Root(bitmap) == display->GetHudBitmap();
		const bool residentSprite = renderer != nullptr && (mode == ESpriteMode::Shade || mode == ESpriteMode::DoubleByteNormal) && renderer->Tracks(bitmap) && !NXSys2DApp::IsRemasterHudBitmap(bitmap);
		const bool handled = renderer != nullptr && (hud || residentSprite) && renderer->DrawSprite(manager, id, bitmap, x, y, palette, mode, factor);

		if (!handled && renderer != nullptr && mode == ESpriteMode::Shade)
			renderer->LogShadeFallback(manager, id, bitmap, x, y, palette, factor);

		return handled;
	}

	bool SubmitHardwareColouredGlyph(const void* manager, UINT id, CBitmap* bitmap, int x, int y, const SColorRGB* colour)
	{
		if (gReplayingSprites || gActiveSprites == nullptr || colour == nullptr || Read<UINT>(bitmap, BitmapOffset::Depth) != 2)
			return false;

		return gActiveSprites->Submit(manager, id, bitmap, x, y, nullptr, ESpriteMode::ColouredGlyph, colour->GetGolorsAsLong());
	}

	bool SubmitHardwareUnicodeText(CBitmap* bitmap, const SRectangle& placed, const UINT* pixels, const SColorRGB& colour)
	{
		if (gReplayingSprites || Read<UINT>(bitmap, BitmapOffset::Depth) != 2 || !IsHardwareRendererSelected())
			return false;

		auto* renderer = EffectRenderer();

		try
		{
			return renderer != nullptr && renderer->UnicodeText(bitmap, placed, pixels, colour.GetGolorsAsLong());
		}
		catch (const std::bad_alloc&)
		{

			return false;
		}
	}

	bool SubmitHardwareDrawArea(const void* manager, UINT id, CBitmap* bitmap, std::int32_t x, std::int32_t y, const SColorRGB* colour, std::int32_t strength)
	{
		if (gReplayingSprites || bitmap == nullptr || manager == nullptr || (gActiveSprites == nullptr && !IsHardwareRendererSelected()))
			return false;

		// Windows 0049CE57 and 0049C8CE skip indexed destinations without writing pixels.

		if (Read<UINT>(bitmap, BitmapOffset::Depth) == 0)
			return true;

		auto* renderer = EffectRenderer();

		return renderer != nullptr && renderer->DrawArea(manager, id, bitmap, x, y, colour, strength);
	}

	bool SubmitHardwareDarken(CBitmap* bitmap, const SRectangle& rectangle, std::uint8_t red, std::uint8_t green, std::uint8_t blue)
	{
		if (gReplayingSprites || (gActiveSprites == nullptr && !IsHardwareRendererSelected()))
			return false;

		if (Read<UINT>(bitmap, BitmapOffset::Depth) == 0)
			return true;

		auto* renderer = EffectRenderer();

		return renderer != nullptr && renderer->Darken(bitmap, rectangle, red, green, blue);
	}

	bool SubmitHardwareFill(CBitmap* bitmap, const SRectangle& rectangle, UINT color)
	{
		if (gReplayingSprites)
			return false;

		if (gActiveSprites != nullptr)
			return gActiveSprites->SubmitFill(bitmap, rectangle, color);

		// Isolated line/circle pixels keep the CPU path outside a batching scope.

		if ((rectangle.width == 1 && rectangle.height == 1) || gSpriteService == nullptr || !gSpriteService->Tracks(bitmap))
			return false;

		CSpritePass pass(bitmap, false);

		return gActiveSprites != nullptr && gActiveSprites->SubmitFill(bitmap, rectangle, color);
	}

	bool SubmitHardwareRemap(CBitmap* bitmap, const UINT* table)
	{
		if (gReplayingSprites)
			return false;

		if (gActiveSprites != nullptr)
			return gActiveSprites->SubmitRemap(bitmap, table);

		if (gSpriteService == nullptr || !gSpriteService->Tracks(bitmap))
			return false;

		CSpritePass pass(bitmap);

		return gActiveSprites != nullptr && gActiveSprites->SubmitRemap(bitmap, table);
	}

	bool TryCopyHardwareBitmap(const CBitmap* source, CBitmap* destination, int x, int y, bool halfSize)
	{
		if (gReplayingSprites || !IsHardwareRendererSelected())
			return false;

		auto* renderer = gSpriteService;

		if (!halfSize && NXSys2DApp::IsRemasterHudBitmap(destination) && (renderer == nullptr || !renderer->Tracks(source)))
			return TryDrawHardwareBitmapImage(source, destination, x, y, EBitmapImageMode::Copy);

		if (renderer == nullptr && halfSize)
		{
			auto* application = NXSys2DApp::CApplication::sTheObjectPtr;
			auto* display = application != nullptr ? application->GetDisplay() : nullptr;

			if (display != nullptr)
				renderer = display->GetSpriteRenderer();
		}

		if (renderer == nullptr)
			return false;

		if (!halfSize && !renderer->Tracks(source) && !renderer->Tracks(destination) && !(gPendingSprites && (renderer->Uses(source) || renderer->Uses(destination))))
			return false;

		renderer->Flush("gpu_copy");

		return renderer->Copy(source, destination, x, y, halfSize);
	}

	bool TryCopyHardwareWrappedBitmap(const CBitmap* source, CBitmap* destination, const SRectangle& window, bool zoomDrawing)
	{
		auto* renderer = gSpriteService;

		if (gReplayingSprites || renderer == nullptr || !IsHardwareRendererSelected())
			return false;

		if (!renderer->Tracks(source) && !renderer->Tracks(destination) && !(gPendingSprites && (renderer->Uses(source) || renderer->Uses(destination))))
			return false;

		renderer->Flush("gpu_copy");

		return renderer->CopyWrapped(source, destination, window, zoomDrawing);
	}

	bool TryTileHardwareBitmap(const CBitmap* source, CBitmap* destination, int x, int y)
	{
		if (gReplayingSprites || !IsHardwareRendererSelected())
			return false;

		auto* renderer = EffectRenderer();

		if (renderer == nullptr)
			return false;

		if (renderer->QueueTile(source, destination, x, y))
			return true;

		renderer->Flush("gpu_tile");

		return renderer->Tile(source, destination, x, y);
	}

	bool TryDrawHardwareBitmapImage(const CBitmap* source, CBitmap* destination, int x, int y, EBitmapImageMode mode, std::uint8_t colourKey)
	{
		if (gReplayingSprites || !IsHardwareRendererSelected())
			return false;

		const bool hud = NXSys2DApp::IsRemasterHudBitmap(destination);

		if (!hud && (mode != EBitmapImageMode::ColourKeyed || (gSpriteService == nullptr || !gSpriteService->Tracks(destination))))
			return false;

		auto* renderer = EffectRenderer();

		if (renderer == nullptr)
			return false;

		if (renderer->QueueBitmapImage(source, destination, x, y, mode, colourKey))
			return true;

		renderer->Flush("gpu_hud_image");

		return renderer->DrawBitmapImage(source, destination, x, y, mode, colourKey);
	}

	bool TryClearHardwareHud(CBitmap* bitmap, UINT colour)
	{
		if (gReplayingSprites || !IsHardwareRendererSelected())
			return false;

		auto* renderer = EffectRenderer();

		if (renderer == nullptr)
			return false;

		renderer->Flush("gpu_hud_clear");

		return renderer->ClearHud(bitmap, colour);
	}

	void FlushHardwareSprites(const CBitmap* bitmap, const char* reason)
	{
		if (gReplayingSprites)
		{

			return;
		}

		if (gPendingSprites && gSpriteService != nullptr && gSpriteService->Uses(bitmap))
			gSpriteService->Flush(reason);

		if (gSpriteService != nullptr)
			gSpriteService->CpuAccess(bitmap, reason);
	}

	void ReleaseHardwareBitmap(const CBitmap* bitmap)
	{
		if (gReplayingSprites)
		{

			return;
		}

		if (gPendingSprites && gSpriteService != nullptr && gSpriteService->Uses(bitmap) && (bitmap->GetSourceBitmap() == nullptr || !gSpriteService->DefersHudBatch()))
			gSpriteService->Flush("bitmap_lifetime");

		if (gSpriteService != nullptr)
			gSpriteService->ReleaseBitmap(bitmap);
	}

	void InvalidateHardwareSprites(const void* manager)
	{
		if (gSpriteService != nullptr)
			gSpriteService->Invalidate(manager);
	}

	CSpritePass::CSpritePass(CBitmap* bitmap, bool resetTiming, bool onlyResident)
	{
		if (gReplayingSprites || gActiveSprites != nullptr || !IsHardwareRendererSelected())
			return;

		if (onlyResident && (gSpriteService == nullptr || !gSpriteService->Tracks(bitmap)))
			return;

		auto* application = NXSys2DApp::CApplication::sTheObjectPtr;
		auto* display = application != nullptr ? application->GetDisplay() : nullptr;

		if (display == nullptr)
		{

			return;
		}

		mRenderer = display->GetSpriteRenderer();

		if (mRenderer != nullptr && mRenderer->Begin(bitmap, resetTiming))
		{
			gActiveSprites = mRenderer;
		}
		else
		{
			mRenderer = nullptr;
		}
	}

	CSpritePass::~CSpritePass()
	{
		if (mRenderer != nullptr)
		{
			mRenderer->FinishPass();
			gActiveSprites = nullptr;
		}
	}

	CHardwareGuiFrame::CHardwareGuiFrame(CBitmap* bitmap)
	{
		if (gReplayingSprites || gActiveSprites != nullptr || gGuiRoot != nullptr)
		{

			return;
		}

		if (gSpriteService != nullptr)
			gSpriteService->Bitmaps().BeginPass();

		if (IsHardwareRendererSelected() && NXSys2DApp::IsRemasterHudBitmap(bitmap))
		{
			gGuiRoot = Root(bitmap);
			mOwnsFrame = true;
		}
	}

	CHardwareGuiFrame::~CHardwareGuiFrame()
	{
		if (!mOwnsFrame)
		{

			return;
		}

		if (gSpriteService != nullptr)
			gSpriteService->Flush("hud_frame_end");

		gGuiRoot = nullptr;
	}
}