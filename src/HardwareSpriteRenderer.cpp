#include "HardwareSpriteRenderer.h"
#include "HardwareBitmapRenderer.h"
#include "HardwareTerrainRenderer.h"
#include "GuiToolsBase.h"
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
#include "gSpriteShaderCS.h"
#include "gSpriteShaderCSBinned.h"
#include "gSpriteShaderCSCoarse.h"
#include "gSpriteShaderCSFused.h"
#include "gSpriteShaderCSMatrix.h"
#include <wrl/client.h>
#include <algorithm>
#include <array>
#include <cstring>
#include <new>
#include <limits>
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

		constexpr std::size_t SnapshotWorkingSet = 32u * 1024u * 1024u;

		bool RepresentableRectangle(const SRectangle& rectangle)
		{
			const auto axis = [](int start, int extent)
			{
				const auto end = static_cast<std::int64_t>(start) + extent;

				return extent != (std::numeric_limits<int>::min)() && end >= (std::numeric_limits<int>::min)() && end <= (std::numeric_limits<int>::max)();
			};

			return axis(rectangle.x, rectangle.width) && axis(rectangle.y, rectangle.height);
		}

		static_assert(static_cast<std::uint32_t>(ESpriteMode::SolidFill) == 7);
		static_assert(static_cast<std::uint32_t>(ESpriteMode::EffectMatrix) == 8);
		static_assert(static_cast<std::uint32_t>(ESpriteMode::PaletteRemap) == 9);
		static_assert(static_cast<std::uint32_t>(ESpriteMode::DrawArea) == 10);
		static_assert(static_cast<std::uint32_t>(ESpriteMode::Darken) == 11);
		static_assert(static_cast<std::uint32_t>(ESpriteMode::BitmapImage) == 17);
		static_assert(static_cast<std::uint32_t>(ESpriteMode::BitmapComposite) == 18);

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
			std::uint64_t backgroundGeneration = 0;
			bool snapshot = false;
			const CBitmap* uploadKey = nullptr;
			std::size_t replaySlot = 0;
			std::uint64_t generation = 0;
			std::uint32_t offset = 0;
			std::size_t bytes;
			// Exclusive end of all source reads through each destination row.
			std::vector<UINT> matrixReach;
			SRectangle matrixBounds{ 0, 0, 0, 0 };

			void PrepareMatrixReach()
			{
				matrixReach.resize(rectangle.height);
				int left = rectangle.width, right = 0, top = rectangle.height, bottom = 0;
				UINT reach = 0;

				for (int y = 0; y < rectangle.height; ++y)
				{
					UINT rowOffset = 0;
					const auto* row = pixels.data() + static_cast<std::size_t>(y) * rectangle.width;

					for (int x = 0; x < rectangle.width; ++x)
					{
						// 0049827D copies within the same column. Transparent
						// pixels and zero displacements cannot change the image.
						const auto delta = row[x].value & 255u;

						if ((row[x].value & 65536u) == 0 || !delta)
							continue;

						left = (std::min)(left, x);
						right = (std::max)(right, x + 1);
						rowOffset = (std::max)(rowOffset, delta);
					}

					if (rowOffset)
					{
						top = (std::min)(top, y);
						bottom = y + 1;
					}

					reach = (std::max)(reach, static_cast<UINT>(y + 1) + rowOffset);
					matrixReach[y] = reach;
				}

				if (right > left)
					matrixBounds = SRectangle(left, top, right - left, bottom - top);
			}

			std::size_t MatrixBytes() const
			{

				return matrixReach.capacity() * sizeof(UINT);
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

		// World BOBs replay from their manager, ID and local coordinates.
		// Keep the exact palette version but no projection, GPU image or view.
		struct SReplaySprite
		{
			const void* manager;
			std::uint32_t id;
			std::int32_t x, y;
			ESpriteMode mode;
			std::uint32_t factor;
			std::shared_ptr<SPalette> palette;
			std::array<std::uint8_t, 3> effectColour;
			bool effectHud;
		};

		static const SCommand& Expand(const SCommand& command)
		{

			return command;
		}

		static SCommand Expand(const SReplaySprite& sprite)
		{
			const SRectangle unused(0, 0, 0, 0);

			return { sprite.manager, sprite.id, sprite.x, sprite.y, sprite.mode, sprite.factor, unused, unused, nullptr, sprite.palette, sprite.effectColour, sprite.effectHud };
		}

		struct SConstants
		{
			SRectangle placed, clipped;
			std::uint32_t options[4], offsets[4], masks[4];
		};

		struct SFrame
		{
			SRectangle dirty;
			std::uint32_t tiles[4];
			std::int32_t origin[4];
			std::uint32_t rightShifts[4], leftShifts[4];
		};

		struct SDrawSpan
		{
			std::size_t first, end;
			bool columnMode;
			SRectangle dirty;
			UINT tileX, tileY, columns, rangeBase;
			UINT activeTileBase = 0, activeTileCount = 0;
			bool gpuBins = false;
			bool coarse = false;
			UINT savedDispatches = 0;
			UINT rows = 0;
		};

		struct SBuildBuffers
		{
			std::vector<SDrawSpan> spans;
			std::vector<UINT> counts, indices, colors, passOffsets, drawOrder;
			std::vector<std::array<UINT, 2>> ranges;
			std::vector<SConstants> draws;
			std::vector<const SPalette*> paletteSlots;

			std::size_t RetainedBytes() const
			{

				return spans.capacity() * sizeof(SDrawSpan) + (counts.capacity() + indices.capacity() + colors.capacity() + passOffsets.capacity() + drawOrder.capacity()) * sizeof(UINT) + ranges.capacity() * sizeof(ranges[0]) + draws.capacity() * sizeof(SConstants) + paletteSlots.capacity() * sizeof(const SPalette*);
			}
		};

		struct SInput
		{
			std::vector<std::uint8_t> previous;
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
			Schedule,
			TileLists,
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
			std::uint64_t commands = 0, pixels = 0, dirtyPixels = 0;
		};

		struct SGpuProfile
		{
			std::uint64_t samples = 0, commands = 0, pixels = 0, dirtyPixels = 0;
			double milliseconds = 0, maximumMilliseconds = 0;
		};

		static_assert(sizeof(SConstants) == 80);
		static_assert(offsetof(SConstants, options) == 32);
		static_assert(offsetof(SConstants, offsets) == 48);
		static_assert(sizeof(SFrame) == 80);
		ComPtr<ID3D11Device> device;
		ComPtr<ID3D11DeviceContext> context;
		ComPtr<ID3D11ComputeShader> shader, matrixShader, binnedShader, coarseShader, fusedShader;
		ComPtr<ID3D11Buffer> constants;
		std::array<SImagePool, 2> imagePools;

		// Different passes overwrite unrelated data when they share one baseline.
		enum class EInputStream : std::size_t
		{
			World,
			WorldMatrix,
			WorldRemap,
			Overlay,
			Hud,
			Count
		};

		std::array<std::array<SInput, 4>, static_cast<std::size_t>(EInputStream::Count)> inputSets;
		std::unique_ptr<CBitmapRenderer> bitmaps;
		std::shared_ptr<SPalette> remapPalette;
		bool batchRecorded = false;
		std::unordered_map<const void*, std::unordered_map<std::uint32_t, std::shared_ptr<SImage>>> images;
		bool verifyBackgrounds = false;
		int binMode = 1;
		int fusionMode = 1;
		UINT frameMatrix = 0, frameFused = 0, frameSaved = 0;
		std::uint64_t fusedDispatches = 0, savedDispatches = 0, fusedCommands = 0;
		std::uint64_t presentedFrames = 0;

		bool UseFusion() const noexcept
		{

			return fusedShader && (fusionMode == 1 || (fusionMode == 2 && (presentedFrames / 37) % 2 == 0));
		}

		bool UseCoarseBins() const noexcept
		{
			// Compare in blocks to preserve buffer reuse across consecutive frames.
			// An odd block length shifts the sampling phase on each switch.

			return coarseShader && (binMode == 1 || (binMode == 2 && (presentedFrames / 31) % 2 == 0));
		}

		std::unordered_map<const CBitmap*, std::shared_ptr<SImage>> tileImages;
		std::size_t tileCacheBytes = 0;
		std::unordered_map<const CBitmap*, std::shared_ptr<SImage>> bitmapImages;
		std::size_t bitmapCacheBytes = 0;
		std::unordered_map<const CBitmap*, SSnapshotSource> snapshotSources;
		std::size_t snapshotSourceBytes = 0;
		std::unordered_map<const CPalette*, std::array<std::shared_ptr<SPalette>, 2>> palettes;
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
		std::vector<std::array<UINT, 2>> uploadRanges;
		std::size_t cacheBytes = 0;
		bool disabled = false;
		ULONGLONG summaryStart = 0, renderMilliseconds = 0;
		std::uint64_t batches = 0, sprites = 0, uploads = 0;
		std::uint64_t fills = 0, queueBreaks = 0, passEnds = 0, maxBatchCommands = 0;
		std::uint64_t diagnosticBatches = 0;
		std::uint64_t uploadBytes = 0, poolResets = 0;
		std::uint64_t avoidedInputBytes = 0;
		std::uint64_t inputBufferGrows = 0, inputBufferUpdates = 0, inputUploadBytes = 0;
		std::uint64_t sharedImageReuses = 0;
		std::uint64_t snapshotSourceCreates = 0, snapshotSourceEvictions = 0, snapshotFullUploads = 0, snapshotDeltaUploads = 0;
		std::uint64_t snapshotSourceReuses = 0, snapshotSourceCopies = 0, snapshotUpdateCalls = 0, snapshotUploadBytesSaved = 0;
		std::uint64_t snapshotSlotReuses = 0, snapshotSlotBytes = 0;
		std::array<std::uint64_t, 3> hudLimits{ };
		std::uint64_t noopShadows = 0;
		std::uint64_t noopMatrices = 0, matrixCommands = 0, columnBatches = 0, remaps = 0;
		std::uint64_t drawAreaCommands = 0;
		std::uint64_t mixedBatches = 0, pixelDispatches = 0, matrixDispatches = 0, parallelCommands = 0;
		std::uint64_t sparsePasses = 0, skippedTiles = 0;

		struct SOptimizationProfile
		{
			std::uint64_t gpuBinSpans = 0, directColumns = 0, gpuBinCommands = 0, compactBytes = 0;
			std::uint64_t coarseSpans = 0, coarseCommands = 0, coarseCells = 0, coarseReferences = 0;
			std::array<std::uint64_t, 4> uploaded{ };
			std::uint64_t matrixTrimmedPixels = 0, identityMatrices = 0;
			std::uint64_t paletteHits = 0, paletteMisses = 0, replayBytesSaved = 0;
			std::uint64_t guiSnapshotHits = 0, guiSnapshotMisses = 0, guiSnapshotBytesSaved = 0;
			std::uint64_t guiGenerationHits = 0, guiGenerationChecks = 0, guiGenerationMismatches = 0;
			std::uint64_t unchangedInputs = 0, deltaUpdates = 0, reusedBlocks = 0;
		} optimization;

		std::uint64_t scheduledBatches = 0, originalPassTotal = 0, scheduledPassTotal = 0, peakPasses = 0;
		std::uint64_t darkenCommands = 0;
		std::uint64_t hudBatches = 0, mixedViewHudBatches = 0, groupedHudCommands = 0;
		unsigned shadeFallbackSamples = 0;
		std::array<SBarrierSummary, 16> barrierSummaries{ };
		const char* flushReason = "explicit";
		std::array<SCpuProfile, 4> cpuProfiles;
		static constexpr std::array<const char*, 7> GpuKernels{ "pixels", "matrix", "gpu_bins", "direct_columns", "coarse_bins", "indexed_large", "fused_columns" };
		std::array<SGpuProfile, 2 * GpuKernels.size()> gpuProfiles;
		std::vector<SGpuSample> gpuSamples;
		std::size_t nextGpuSample = 0;
		std::array<std::uint64_t, 2 * GpuKernels.size()> gpuCandidates{ };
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

			Logging::Event(Logging::ECategory::Renderer, "sprite_gpu_profile_unavailable", "revision=42 operation=%s HRESULT=0x%08X; timing disabled", operation, static_cast<unsigned>(result));
		}

		void PollGpuSamples()
		{
			if (!Logging::Enabled(Logging::ECategory::Renderer) || !gpuProfileAvailable)
				return;

			nextGpuSample = 0;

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
				profile.dirtyPixels += sample.dirtyPixels;
				profile.milliseconds += milliseconds;
				profile.maximumMilliseconds = (std::max)(profile.maximumMilliseconds, milliseconds);
			}
		}

		SGpuSample* BeginGpuSample(const SDrawSpan& span)
		{
			if (!Logging::Enabled(Logging::ECategory::Renderer) || !gpuProfileAvailable)
				return nullptr;

			const bool large = !span.columnMode && span.end - span.first > std::numeric_limits<UINT>::digits;
			const std::size_t kernel = span.savedDispatches ? 6u : large ? (span.coarse ? 4u : 5u)
			                                                             : (span.columnMode ? 1u : 0u) + (span.gpuBins ? 2u : 0u);
			const std::size_t group = (pendingHud ? GpuKernels.size() : 0u) + kernel;

			// Sample all large spans of the selected frame. Sampling every 16th
			// dispatch aliases with a repeating pair of small and large world spans.

			if ((large ? presentedFrames : gpuCandidates[group]++) % 16 != 0)
				return nullptr;

			++gpuRequests;

			// A batch can issue many timestamp pairs before the next nonblocking
			// poll. Reuse completed queries and grow only when all slots are busy.

			while (nextGpuSample < gpuSamples.size() && gpuSamples[nextGpuSample].pending)
			{
				++nextGpuSample;
			}

			if (nextGpuSample == gpuSamples.size())
			{
				try
				{
					gpuSamples.emplace_back();
				}
				catch (const std::bad_alloc&)
				{
					++gpuSkipped;

					return nullptr;
				}
			}

			auto& sample = gpuSamples[nextGpuSample++];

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
			sample.commands = span.end - span.first;
			sample.dirtyPixels = static_cast<std::uint64_t>(span.dirty.width) * span.dirty.height;
			sample.pixels = span.activeTileCount ? span.activeTileCount * (span.coarse ? 4096u : 1024u) : sample.dirtyPixels;
			context->Begin(sample.disjoint.Get());
			context->End(sample.start.Get());
			++gpuQueued;

			return &sample;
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

					Logging::Event(Logging::ECategory::Renderer, "sprite_host_phase_summary", "revision=42 target=%s kernel=%s batches=%llu failed_batches=%llu total_ms=%.3f max_batch_ms=%.3f profiler_poll_ms=%.3f initialize_ms=%.3f target_ms=%.3f images_ms=%.3f build_ms=%.3f inputs_ms=%.3f replay_pack_ms=%.3f journal_ms=%.3f dispatch_host_ms=%.3f checkpoint_ms=%.3f cleanup_ms=%.3f schedule_ms=%.3f tile_lists_ms=%.3f", target, kernel, static_cast<unsigned long long>(cpu.batches), static_cast<unsigned long long>(cpu.failedBatches), total, static_cast<double>(cpu.maximumTicks) * factor, times[0], times[1], times[2], times[3], times[4], times[5], times[6], times[7], times[8], times[9], times[10], times[11], times[12]);
					cpu = { };
				}
			}

			for (std::size_t group = 0; group < gpuProfiles.size(); ++group)
			{
				const auto* target = group >= GpuKernels.size() ? "hud" : "world";
				auto& gpu = gpuProfiles[group];

				if (gpu.samples != 0)
				{
					Logging::Event(Logging::ECategory::Renderer, "sprite_gpu_timing_summary", "revision=42 scope=compute_dispatch target=%s kernel=%s samples=%llu commands=%llu pixels=%llu sum_ms=%.6f avg_ms=%.6f max_ms=%.6f dirty_pixels=%llu ns_per_command=%.3f", target, GpuKernels[group % GpuKernels.size()], static_cast<unsigned long long>(gpu.samples), static_cast<unsigned long long>(gpu.commands), static_cast<unsigned long long>(gpu.pixels), gpu.milliseconds, gpu.milliseconds / static_cast<double>(gpu.samples), gpu.maximumMilliseconds, static_cast<unsigned long long>(gpu.dirtyPixels), gpu.milliseconds * 1000000.0 / static_cast<double>(gpu.commands));
					gpu = { };
				}
			}

			const auto pending = std::count_if(gpuSamples.begin(), gpuSamples.end(), [](const auto& sample)
			                                   {

				                                   return sample.pending;
			                                   });
			Logging::Event(Logging::ECategory::Renderer, "sprite_profile_status", "revision=42 cpu_available=%u gpu_available=%u qpc_frequency=%llu gpu_interval_per_class=16 gpu_slots=%zu requested=%llu queued=%llu skipped=%llu dropped=%llu query_errors=%llu pending=%llu cpu_clock_errors=%llu", static_cast<unsigned>(cpuProfileAvailable), static_cast<unsigned>(gpuProfileAvailable), static_cast<unsigned long long>(profileFrequency), gpuSamples.size(), static_cast<unsigned long long>(gpuRequests), static_cast<unsigned long long>(gpuQueued), static_cast<unsigned long long>(gpuSkipped), static_cast<unsigned long long>(gpuDropped), static_cast<unsigned long long>(gpuFailures), static_cast<unsigned long long>(pending), static_cast<unsigned long long>(cpuClockFailures));

			std::uint64_t residentBytes = 0;

			for (const auto& stream : inputSets)
			{
				for (const auto& input : stream)
				{
					residentBytes += input.capacity;
				}
			}

			const auto& stats = optimization;
			Logging::Event(Logging::ECategory::Renderer, "sprite_optimization_summary", "revision=42 gpu_bin_spans=%llu direct_column_spans=%llu gpu_assigned_commands=%llu compact_range_bytes_saved=%llu matrix_trimmed_pixels=%llu identity_matrices=%llu palette_hits=%llu palette_misses=%llu replay_bytes_saved=%llu resident_input_bytes=%llu unchanged_inputs=%llu delta_updates=%llu reused_blocks=%llu palette_upload_bytes=%llu draw_upload_bytes=%llu range_upload_bytes=%llu index_upload_bytes=%llu gui_snapshot_hits=%llu gui_snapshot_misses=%llu gui_snapshot_bytes_saved=%llu gui_generation_hits=%llu gui_generation_checks=%llu gui_generation_mismatches=%llu coarse_spans=%llu coarse_commands=%llu coarse_cells=%llu coarse_references=%llu", stats.gpuBinSpans, stats.directColumns, stats.gpuBinCommands, stats.compactBytes, stats.matrixTrimmedPixels, stats.identityMatrices, stats.paletteHits, stats.paletteMisses, stats.replayBytesSaved, residentBytes, stats.unchangedInputs, stats.deltaUpdates, stats.reusedBlocks, stats.uploaded[0], stats.uploaded[1], stats.uploaded[2], stats.uploaded[3], stats.guiSnapshotHits, stats.guiSnapshotMisses, stats.guiSnapshotBytesSaved, stats.guiGenerationHits, stats.guiGenerationChecks, stats.guiGenerationMismatches, stats.coarseSpans, stats.coarseCommands, stats.coarseCells, stats.coarseReferences);
			optimization = { };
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

		std::size_t ImagePoolBytes() const
		{

			return bitmaps->BufferElements(sizeof(SPixel)) * sizeof(SPixel);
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
				const auto& area = command.clipped;
				const int x = area.x + command.view.x, y = area.y + command.view.y;
				tileReferences = static_cast<std::size_t>((x + area.width - 1) / 32 - x / 32 + 1) * ((y + area.height - 1) / 32 - y / 32 + 1);

				const std::array<bool, 3> limits{ commands.size() >= bitmaps->BufferElements(sizeof(SConstants)), pendingTileReferences + tileReferences > bitmaps->BufferElements(sizeof(UINT)), pendingImageBytes[pool] + imageBytes > ImagePoolBytes() };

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
			sharedImageReuses += hud && image != nullptr && !newImage;
			gPendingSprites = true;

			return true;
		}

		bool UpdateInput(SInput& input, const void* data, UINT bytes, UINT stride, bool structured, std::uint64_t& uploaded)
		{
			if (bytes == 0)
				return true;

			if (bytes > input.capacity)
			{
				UINT elements = 64;

				while (elements < bytes / stride)
				{
					elements *= 2;
				}

				D3D11_BUFFER_DESC description{ };
				description.ByteWidth = (std::min)(elements, bitmaps->BufferElements(stride)) * stride;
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
				resource.Buffer.NumElements = description.ByteWidth / stride;

				if (!Check(device->CreateShaderResourceView(buffer.Get(), &resource, &view), "input_view"))
					return false;

				input.buffer = std::move(buffer);
				input.view = std::move(view);
				input.capacity = description.ByteWidth;
				input.previous.clear();
				++inputBufferGrows;
			}

			// Compare against the bytes actually resident in this stream, including
			// the valid tail of an earlier, longer batch. No hash-only cache hits.
			const auto* source = static_cast<const std::uint8_t*>(data);
			auto& previous = input.previous;
			const auto valid = static_cast<UINT>(previous.size());

			if (bytes > valid && (bytes <= previous.capacity() || bytes <= bitmaps->AvailableCacheBytes()))
			{
				try
				{
					previous.resize(bytes);
				}
				catch (const std::bad_alloc&)
				{
					previous.clear();
				}
			}

			const auto upload = [&](UINT first, UINT end)
			{
				const D3D11_BOX area{ first, 0, 0, end, 1, 1 };
				context->UpdateSubresource(input.buffer.Get(), 0, &area, source + first, 0, 0);
				++inputBufferUpdates;
				inputUploadBytes += end - first;
				uploaded += end - first;

				if (end - first < bytes)
					++optimization.deltaUpdates;
			};

			if (previous.size() < bytes)
			{
				previous.clear();
				upload(0, bytes);

				return true;
			}

			if (valid >= bytes && std::memcmp(source, previous.data(), bytes) == 0)
			{
				++optimization.unchangedInputs;
				avoidedInputBytes += bytes;

				return true;
			}

			if (valid == 0)
			{
				std::memcpy(previous.data(), source, bytes);
				upload(0, bytes);

				return true;
			}

			// Coalesce nearby dirty blocks to avoid a driver call for every
			// animated sprite. All comparisons and upload boxes align to elements.
			const UINT block = (std::max)(16u, 1024u / stride) * stride;
			constexpr UINT mergeGap = 4096;
			UINT first = bytes, end = 0, sent = 0;

			for (UINT offset = 0; offset < bytes;)
			{
				const UINT size = (std::min)(block, bytes - offset);

				if (offset + size <= valid && std::memcmp(source + offset, previous.data() + offset, size) == 0)
				{
					++optimization.reusedBlocks;
				}
				else
				{
					if (first != bytes && offset - end >= mergeGap)
					{
						upload(first, end);
						sent += end - first;
						first = bytes;
					}

					first = (std::min)(first, offset);
					end = offset + size;
					std::memcpy(previous.data() + offset, source + offset, size);
				}

				offset += size;
			}

			if (first != bytes)
			{
				upload(first, end);
				sent += end - first;
			}

			avoidedInputBytes += bytes - sent;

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

			if (rectangle.width <= 0 || rectangle.height <= 0 || static_cast<std::uint64_t>(rectangle.width) * rectangle.height > bitmaps->BufferElements(sizeof(SPixel)) || (static_cast<std::uint64_t>(firstLine) + rectangle.height) * 4 > lines->GetSize() || (image->type != 1 && image->type != 2 && image->type != 4))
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

			if (image->bytes > bitmaps->AvailableCacheBytes())
			{
				images.clear();
				cacheBytes = 0;
			}

			images[manager][index] = image;
			cacheBytes += image->bytes;

			return image;
		}

		// The source has already passed the snapshot ownership and overlap
		// checks. Synchronize its first pixel once and honor the parent pitch.
		// Compare the actual colors and coverage, including in-place palette
		// changes. Only allocate a new snapshot at the first differing pixel.
		bool ReadGuiSnapshot(const CBitmap* source, const void* input, const SRectangle& bounds, const UINT* table, bool tile, std::uint8_t key, const SImage* cached, std::vector<SPixel>& pixels)
		{
			if (input == nullptr || bounds.width <= 0 || bounds.height <= 0)
				return false;

			const auto size = static_cast<std::size_t>(bounds.width) * bounds.height;
			const bool compare = cached != nullptr && cached->rectangle == bounds && cached->pixels.size() == size;

			if (!compare)
				pixels.resize(size);

			std::size_t position = 0;

			for (int row = 0; row < bounds.height; ++row)
			{
				const auto start = static_cast<std::size_t>(row) * source->GetRowPixelCount();

				for (int column = 0; column < bounds.width; ++column, ++position)
				{
					const auto offset = start + column;
					const auto index = table ? static_cast<const std::uint8_t*>(input)[offset] : 0;
					const SPixel pixel{ table ? table[index] : static_cast<const UINT*>(input)[offset], tile ? 0 : (!table || index != key ? 1 : 0) };

					if (pixels.empty())
					{
						const auto& previous = cached->pixels[position];

						if (previous.value == pixel.value && previous.runX == pixel.runX)
							continue;

						pixels.resize(size);
						std::copy_n(cached->pixels.data(), position, pixels.data());
					}

					pixels[position] = pixel;
				}
			}

			if (pixels.empty())
			{
				++optimization.guiSnapshotHits;
				optimization.guiSnapshotBytesSaved += size * sizeof(SPixel);
			}
			else
			{
				++optimization.guiSnapshotMisses;
			}

			return true;
		}

		std::shared_ptr<SImage> TileImage(const CBitmap* source)
		{
			NRemaster::Rendering::CFramePhaseScope snapshotProfile(NRemaster::Rendering::EFramePhase::GuiSnapshot);
			const auto& bounds = source->GetRectangle();
			const auto size = static_cast<std::size_t>(bounds.width) * bounds.height;
			const auto bytes = size * sizeof(SPixel);

			if (bytes > ImagePoolBytes())
				return nullptr;

			const bool indexed = source->GetDepth() == 0;
			const auto* table = indexed ? source->GetTrueColorTablePtr() : nullptr;

			if (indexed && table == nullptr)
				return nullptr;

			// Indexed sources can change through their palette even when their data is immutable.
			const auto generation = indexed ? 0 : NC2GuiToolsBase::CGuiBaseDataManager::BackgroundGeneration(source);
			auto found = tileImages.find(source);
			const bool unchanged = generation != 0 && found != tileImages.end() && found->second->backgroundGeneration == generation && found->second->rectangle == bounds;

			if (unchanged && !verifyBackgrounds)
			{
				++optimization.guiGenerationHits;
				++optimization.guiSnapshotHits;
				optimization.guiSnapshotBytesSaved += bytes;

				return found->second;
			}

			const auto* tileData = source->GetUnclippedPixelPtr(0, 0);
			std::vector<SPixel> pixels;

			if (!ReadGuiSnapshot(source, tileData, bounds, table, true, 0, found == tileImages.end() ? nullptr : found->second.get(), pixels))
				return nullptr;

			if (unchanged)
			{
				++optimization.guiGenerationChecks;

				if (!pixels.empty())
					++optimization.guiGenerationMismatches;
			}

			if (pixels.empty() && generation != 0)
				found->second->backgroundGeneration = generation;

			if (pixels.empty())
				return found->second;

			auto image = std::make_shared<SImage>();
			image->rectangle = bounds;
			image->snapshot = true;
			image->uploadKey = source;
			image->type = 0;
			image->bytes = bytes;
			image->pixels = std::move(pixels);
			image->backgroundGeneration = generation;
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

			if (bytes > bitmaps->AvailableCacheBytes())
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
			NRemaster::Rendering::CFramePhaseScope snapshotProfile(NRemaster::Rendering::EFramePhase::GuiSnapshot);
			CSoftwareScope scope;
			const auto size = static_cast<std::size_t>(area.width) * area.height;
			const auto bytes = size * sizeof(SPixel);

			if (bytes > ImagePoolBytes())
				return nullptr;

			const auto* table = keyed ? source->GetTrueColorTablePtr() : nullptr;

			if (keyed && table == nullptr)
				return nullptr;

			const SRectangle bounds(0, 0, area.width, area.height);
			const auto* input = source->GetUnclippedPixelPtr(sourceX, sourceY);
			auto found = bitmapImages.find(source);
			std::vector<SPixel> pixels;

			if (!ReadGuiSnapshot(source, input, bounds, table, false, colourKey, found == bitmapImages.end() ? nullptr : found->second.get(), pixels))
				return nullptr;

			if (pixels.empty())
				return found->second;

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

			if (bytes > bitmaps->AvailableCacheBytes())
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
			// Raw colors can change through GetColorData(), independently of the
			// true-color table. Validate both in place before reusing a snapshot.
			const bool shade = mode == ESpriteMode::Shade;
			const auto* colors = source->GetColorData();
			const auto* table = shade ? nullptr : Palette_GetTrueColorTablePtr(source);

			if (!shade && table == nullptr)
				return nullptr;

			const auto found = palettes.find(source);

			if (found != palettes.end())
			{
				const auto& cached = found->second[shade];

				if (cached && std::memcmp(cached->values.data(), colors, 1024) == 0 && (shade || std::memcmp(cached->values.data() + 256, table, 1024) == 0))
				{
					++optimization.paletteHits;

					return cached;
				}
			}

			++optimization.paletteMisses;
			auto palette = std::make_shared<SPalette>(*source);
			std::memcpy(palette->values.data(), colors, 1024);

			if (!shade)
			{
				auto* copy = const_cast<UINT*>(Palette_GetTrueColorTablePtr(&palette->palette));

				if (copy == nullptr)
					return nullptr;

				std::memcpy(palette->values.data() + 256, table, 1024);
				std::memcpy(copy, table, 1024);
			}

			if (bitmaps->AvailableCacheBytes() < sizeof(SPalette))
				palettes.clear();

			palettes[source][shade] = palette;

			return palette;
		}

		bool Initialize()
		{
			if (shader != nullptr && matrixShader != nullptr)
				return true;

			D3D11_BUFFER_DESC description{ };
			description.ByteWidth = sizeof(SFrame);
			description.BindFlags = D3D11_BIND_CONSTANT_BUFFER;

			if (!Check(device->CreateBuffer(&description, nullptr, &constants), "constants") || !Check(device->CreateComputeShader(gSpriteShaderCS, sizeof(gSpriteShaderCS), nullptr, &shader), "shader"))
				return false;

			if (!Check(device->CreateComputeShader(gSpriteShaderCSMatrix, sizeof(gSpriteShaderCSMatrix), nullptr, &matrixShader), "matrix_shader"))
				return false;

			// A missing optional kernel still permits the indexed GPU path.

			if (FAILED(device->CreateComputeShader(gSpriteShaderCSBinned, sizeof(gSpriteShaderCSBinned), nullptr, &binnedShader)))
				Logging::Event(Logging::ECategory::Renderer, "sprite_binning_unavailable", "using indexed tile lists");

			if (FAILED(device->CreateComputeShader(gSpriteShaderCSCoarse, sizeof(gSpriteShaderCSCoarse), nullptr, &coarseShader)))
				Logging::Event(Logging::ECategory::Renderer, "sprite_coarse_unavailable", "using indexed tile lists");

			if (fusionMode != 0 && FAILED(device->CreateComputeShader(gSpriteShaderCSFused, sizeof(gSpriteShaderCSFused), nullptr, &fusedShader)))
				Logging::Event(Logging::ECategory::Renderer, "sprite_fusion_unavailable", "using separate matrix passes");

			Logging::Event(Logging::ECategory::Renderer, "sprite_hardware_ready", "revision=42 matrix_scheduler=4; resident root surfaces, ordered copies and palette remaps; checkpoint only for CPU access or verification");

			return true;
		}

		static void ReplayDarken(CBitmap* bitmap, const SCommand& command)
		{
			const auto& rectangle = command.clipped;
			const auto pixelBytes = bitmap->GetBytesPerPixel();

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

		template <class Record>
		static void Replay(CBitmap* destination, const std::vector<Record>& commands, bool hud = false)
		{
			std::optional<CBitmap> alias;
			SRectangle currentView(0, 0, 0, 0);

			for (const auto& record : commands)
			{
				const auto& command = Expand(record);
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
						if (bitmap->GetDepth() == 1)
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

				if (source.bytes > bitmaps->AvailableCacheBytes())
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
			auto& ranges = uploadRanges;
			ranges.clear();
			std::size_t changedBytes = 0;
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

					if (!ranges.empty() && ranges.back()[1] == left)
					{
						ranges.back()[1] = right;
					}
					else
					{
						ranges.push_back({ left, right });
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
			else if (!ranges.empty())
			{
				for (const auto& range : ranges)
				{
					const D3D11_BOX area{ range[0], 0, 0, range[1], 1, 1 };
					const auto* pixels = reinterpret_cast<const std::byte*>(image->pixels.data()) + range[0];
					context->UpdateSubresource(source.buffer.Get(), 0, &area, pixels, 0, 0);
				}

				uploadedBytes = changedBytes;
				++snapshotDeltaUploads;
				snapshotUpdateCalls += ranges.size();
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

				if (image->bytes > ImagePoolBytes() - required[poolIndex])
					return false;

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

				if (unique[poolIndex].empty())
					continue;

				if (pool.buffer == nullptr || pool.used + missing[poolIndex] > pool.capacity)
				{
					const auto initial = poolIndex == 0 ? 4u * 1024u * 1024u : SnapshotWorkingSet;
					std::size_t capacity = (std::max)(pool.capacity, static_cast<std::size_t>(initial));
					// Stable sprites retain their accumulated set. Snapshots wrap without growing for old versions.
					const auto resident = pool.used + missing[poolIndex];
					const bool keepResident = poolIndex == 0 && resident <= ImagePoolBytes() && resident <= bitmaps->AvailableCacheBytes();
					const auto needed = keepResident ? resident : required[poolIndex];

					while (capacity < needed)
					{
						capacity = (std::min)(ImagePoolBytes(), capacity * 2);
					}

					if (capacity > pool.capacity && capacity > bitmaps->AvailableCacheBytes())
						capacity = (std::max)(needed, pool.capacity);

					const bool preserve = poolIndex == 0 && pool.buffer != nullptr && resident <= capacity;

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

					if (image.uploadKey != nullptr && (snapshotSources.count(image.uploadKey) != 0 || image.bytes <= bitmaps->AvailableCacheBytes()))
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

		// Even passes compose pixels, odd passes displace pixels vertically. Track both
		// reads and writes so no operation can move across an earlier conflicting one.
		bool ScheduleMatrixPasses(const SRectangle& dirty, std::size_t originalPasses)
		{
			const UINT left = dirty.x / 32, top = dirty.y / 32;
			const UINT width = (dirty.x + dirty.width - 1) / 32 - left + 1;
			const UINT height = (dirty.y + dirty.height - 1) / 32 - top + 1;
			const auto tileCount = static_cast<std::size_t>(width) * height;

			// Reuse scratch space until the final tile lists are built.
			auto& lastPass = build.counts;
			auto& passForDraw = build.indices;
			lastPass.assign(tileCount, 0);

			if (passForDraw.size() < commands.size())
				passForDraw.resize(commands.size());

			auto& offsets = build.passOffsets;
			// The first matrix may start at pass 1. Each change of mode adds at most one pass.
			offsets.assign(originalPasses + 1, 0);
			UINT passCount = 0;

			for (std::size_t i = 0; i < commands.size(); ++i)
			{
				const auto& command = commands[i];
				const auto& rect = command.clipped;
				const bool matrix = command.mode == ESpriteMode::EffectMatrix;
				const UINT x0 = rect.x / 32 - left, x1 = (rect.x + rect.width - 1) / 32 - left;
				const UINT y0 = rect.y / 32 - top;
				int bottom = rect.y + rect.height;

				if (matrix)
				{
					// Windows 0049827D reads at Y + an unsigned byte. A source below
					// the dirty rectangle cannot be written by any draw in this batch.
					const auto& reach = command.image->matrixReach;
					const auto row = static_cast<std::size_t>(bottom - command.placed.y - 1);
					const int sourceEnd = row < reach.size() ? command.placed.y + reach[row] : bottom + 255;
					bottom = (std::min)(dirty.y + dirty.height, (std::max)(bottom, sourceEnd));
				}

				const UINT y1 = (bottom - 1) / 32 - top;
				UINT pass = 0;

				for (UINT y = y0; y <= y1; ++y)
				{
					for (UINT x = x0; x <= x1; ++x)
					{
						pass = (std::max)(pass, lastPass[y * width + x]);
					}
				}

				if ((pass & 1u) != static_cast<UINT>(matrix))
					++pass;

				for (UINT y = y0; y <= y1; ++y)
				{
					std::fill_n(lastPass.data() + y * width + x0, x1 - x0 + 1, pass);
				}

				passForDraw[i] = pass;
				++offsets[pass];
				passCount = (std::max)(passCount, pass + 1);
			}

			const auto activePasses = passCount - (offsets[0] == 0 ? 1u : 0u);

			if (activePasses >= originalPasses)
				return false;

			// A stable scatter preserves order inside each pass. Replay keeps the
			// original command stream and all image and palette ownership.
			UINT next = 0;

			for (UINT pass = 0; pass < passCount; ++pass)
			{
				const auto count = offsets[pass];
				offsets[pass] = next;
				next += count;
			}

			build.drawOrder.resize(commands.size());

			for (UINT i = 0; i < commands.size(); ++i)
			{
				build.drawOrder[offsets[passForDraw[i]]++] = i;
			}

			return true;
		}

		// Once the indices are complete, counts is free for scratch use. Compact
		// occupied ranges first, then append their origins. Neither write can
		// overtake the next unread span because two entries must fit per tile.
		std::size_t PackActiveTiles()
		{
			auto& ranges = build.ranges;
			std::size_t output = 0;

			for (auto& span : build.spans)
			{
				if (span.gpuBins)
					continue;

				const auto& area = span.dirty;
				const UINT tileSize = span.coarse ? 64u : 32u;
				const UINT tiles = span.columns * span.rows;
				const auto source = span.rangeBase;
				span.rangeBase = static_cast<UINT>(output);
				UINT active = 0;

				if (!span.columnMode)
				{
					for (UINT tile = 0; tile < tiles; ++tile)
					{
						if (ranges[source + tile][1])
							build.counts[active++] = tile;
					}
				}

				if (!active || active > D3D11_CS_DISPATCH_MAX_THREAD_GROUPS_PER_DIMENSION / 4 || active * 2ull * tileSize * tileSize > static_cast<std::uint64_t>(area.width) * area.height)
				{
					if (output != source)
						std::memmove(ranges.data() + output, ranges.data() + source, tiles * sizeof(ranges[0]));

					output += tiles;
					continue;
				}

				for (UINT i = 0; i < active; ++i)
				{
					ranges[output++] = ranges[source + build.counts[i]];
				}

				span.activeTileBase = static_cast<UINT>(output);
				span.activeTileCount = active;

				for (UINT i = 0; i < active; ++i)
				{
					const UINT tile = build.counts[i];
					ranges[output++] = { (span.tileX + tile % span.columns) * tileSize, (span.tileY + tile / span.columns) * tileSize };
				}

				++sparsePasses;
				skippedTiles += tiles - active;
				optimization.compactBytes += (tiles - active) * sizeof(ranges[0]);
			}

			return output;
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
			bool previousMatrix = false;
			bool compactReplay = !pendingHud;
			std::size_t originalPasses = 0;

			for (const auto& command : commands)
			{
				const auto clipped = dispatchArea(command.clipped, command.view);
				const auto right = (std::max)(dirty.x + dirty.width, clipped.x + clipped.width);
				const auto bottom = (std::max)(dirty.y + dirty.height, clipped.y + clipped.height);
				dirty.x = (std::min)(dirty.x, clipped.x);
				dirty.y = (std::min)(dirty.y, clipped.y);
				dirty.width = right - dirty.x;
				dirty.height = bottom - dirty.y;
				const bool matrix = command.mode == ESpriteMode::EffectMatrix;
				originalPasses += originalPasses == 0 || matrix != previousMatrix;
				previousMatrix = matrix;
				columnMode |= matrix;
				compactReplay &= command.manager != nullptr && command.image != nullptr && !command.image->snapshot;
			}

			if (dirty.width <= 0 || dirty.height <= 0)
				return false;

			phases.group += columnMode ? 1u : 0u;

			const auto rangeCapacity = bitmaps->BufferElements(sizeof(build.ranges[0]));

			if (commands.size() > bitmaps->BufferElements(sizeof(SConstants)))
				return false;

			// With at most two runs neither can merge. Otherwise order disjoint
			// work by dependencies and keep the original order if it is already optimal.
			phases.Next(EPhase::Schedule);
			const bool scheduled = columnMode && !pendingHud && originalPasses > 2 && ScheduleMatrixPasses(dirty, originalPasses);
			phases.Next(EPhase::TileLists);
			const auto drawAt = [&](std::size_t index) -> const SCommand&
			{

				return commands[scheduled ? build.drawOrder[index] : index];
			};
			// Keep the large leading and trailing pixel runs on the 2D kernels.
			// Fold only complete matrix/pixel/matrix sequences in scheduled order.
			std::size_t fusionEnd = columnMode && !pendingHud && originalPasses > 2 && UseFusion() ? commands.size() : 0;

			while (fusionEnd && drawAt(fusionEnd - 1).mode != ESpriteMode::EffectMatrix)
			{
				--fusionEnd;
			}

			auto& spans = build.spans;
			spans.clear();
			std::size_t rangeElements = 0;
			bool hasCoarse = false;

			for (std::size_t first = 0; first < commands.size();)
			{
				const bool columns = drawAt(first).mode == ESpriteMode::EffectMatrix;
				std::size_t end = first + 1;
				auto area = dispatchArea(drawAt(first).clipped, drawAt(first).view);
				std::uint64_t coverage = static_cast<std::uint64_t>(area.width) * (columns ? 1 : area.height);

				while (end < commands.size() && (drawAt(end).mode == ESpriteMode::EffectMatrix) == columns)
				{
					const auto next = dispatchArea(drawAt(end).clipped, drawAt(end).view);
					coverage += static_cast<std::uint64_t>(next.width) * (columns ? 1 : next.height);
					const int right = (std::max)(area.x + area.width, next.x + next.width);
					const int bottom = (std::max)(area.y + area.height, next.y + next.height);
					area.x = (std::min)(area.x, next.x);
					area.y = (std::min)(area.y, next.y);
					area.width = right - area.x;
					area.height = bottom - area.y;
					++end;
				}

				UINT saved = 0;

				if (columns && end < fusionEnd)
				{
					// CSFused stores four columns of 1024 rows in 16 KiB. If the
					// next pair does not fit, leave both runs on the existing path.
					auto candidate = area;

					for (auto i = end; i < fusionEnd; ++i)
					{
						const auto& draw = drawAt(i);
						const auto& next = draw.clipped;
						const int bottom = (std::max)(candidate.y + candidate.height, next.y + next.height);
						candidate.y = (std::min)(candidate.y, next.y);
						candidate.height = bottom - candidate.y;

						if (candidate.height > 1024)
							break;

						const int right = (std::max)(candidate.x + candidate.width, next.x + next.width);
						candidate.x = (std::min)(candidate.x, next.x);
						candidate.width = right - candidate.x;

						if (draw.mode == ESpriteMode::EffectMatrix && (i + 1 == fusionEnd || drawAt(i + 1).mode != ESpriteMode::EffectMatrix))
						{
							area = candidate;
							end = i + 1;
							saved += 2;
						}
					}
				}

				// Compact spans fit in one GPU mask. For larger spans build
				// ordered candidates per 64x64 cell and filter 16x16 tiles on
				// the GPU. Matrix dependencies still use the original 32x32 grid.
				const bool coarse = !columns && end - first > std::numeric_limits<UINT>::digits && UseCoarseBins();
				const UINT shift = coarse ? 6u : 5u;
				const UINT tileX = static_cast<UINT>(area.x) >> shift, tileY = static_cast<UINT>(area.y) >> shift;
				const UINT width = (static_cast<UINT>(area.x + area.width - 1) >> shift) - tileX + 1;
				const UINT height = columns ? 1u : (static_cast<UINT>(area.y + area.height - 1) >> shift) - tileY + 1;
				const auto footprint = static_cast<std::uint64_t>(area.width) * area.height;
				const bool gpuBins = columns ? !saved && (end - first) * static_cast<std::uint64_t>(area.width) <= 2 * coverage
				                             : binnedShader && end - first <= std::numeric_limits<UINT>::digits && footprint <= 2 * coverage;
				const auto elements = gpuBins ? 0 : static_cast<std::size_t>(width) * height;

				if (elements > rangeCapacity - rangeElements)
					return false;

				spans.push_back({ first, end, columns, area, tileX, tileY, width, static_cast<UINT>(rangeElements) });
				spans.back().gpuBins = gpuBins;
				spans.back().coarse = coarse;
				spans.back().savedDispatches = saved;
				spans.back().rows = height;

				if (coarse)
				{
					hasCoarse = true;
					++optimization.coarseSpans;
					optimization.coarseCommands += end - first;
					optimization.coarseCells += elements;
				}

				if (gpuBins)
				{
					optimization.gpuBinSpans += !columns;
					optimization.directColumns += columns;
					optimization.gpuBinCommands += end - first;
				}

				rangeElements += elements;
				first = end;
			}

			auto& ranges = build.ranges;

			if (ranges.size() < rangeElements)
				ranges.resize(rangeElements);

			auto& counts = build.counts;
			counts.assign(rangeElements, 0);
			const auto visitTiles = [&](const SDrawSpan& span, const SRectangle& rectangle, const auto& visit)
			{
				const UINT shift = span.coarse ? 6u : 5u;
				const UINT firstY = span.columnMode ? span.tileY : static_cast<UINT>(rectangle.y) >> shift;
				const UINT lastY = span.columnMode ? span.tileY : static_cast<UINT>(rectangle.y + rectangle.height - 1) >> shift;
				const UINT firstX = (static_cast<UINT>(rectangle.x) >> shift) - span.tileX;
				const UINT lastX = (static_cast<UINT>(rectangle.x + rectangle.width - 1) >> shift) - span.tileX;

				for (UINT y = firstY; y <= lastY; ++y)
				{
					const UINT base = span.rangeBase + (y - span.tileY) * span.columns;

					for (UINT x = firstX; x <= lastX; ++x)
					{
						visit(base + x);
					}
				}
			};
			std::uint64_t references = 0;

			for (const auto& span : spans)
			{
				if (span.gpuBins)
					continue;

				const auto previousReferences = references;

				for (std::size_t i = span.first; i < span.end; ++i)
				{
					const auto& command = drawAt(i);

					visitTiles(span, dispatchArea(command.clipped, command.view), [&](UINT tile)
					           {
						           ++counts[tile];
						           ++references;
					           });
				}

				if (span.coarse)
					optimization.coarseReferences += references - previousReferences;
			}

			if (references > bitmaps->BufferElements(sizeof(UINT)))
				return false;

			UINT offset = 0;

			for (std::size_t i = 0; i < counts.size(); ++i)
			{
				ranges[i] = { offset, counts[i] };
				counts[i] = offset;
				offset += ranges[i][1];
			}

			auto& indices = build.indices;

			if (indices.size() < references)
				indices.resize(static_cast<std::size_t>(references));

			phases.Next(EPhase::Build);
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
			SFrame frame{ dirty, { }, { }, { }, { } };
			bool hasShifts = false;

			for (UINT draw = 0; draw < commands.size(); ++draw)
			{
				const auto& command = drawAt(draw);
				const auto clipped = dispatchArea(command.clipped, command.view);

				while (draw >= spans[spanIndex].end)
				{
					++spanIndex;
				}

				const auto addIndex = [&](UINT tile)
				{
					indices[counts[tile]++] = draw;
				};

				if (!spans[spanIndex].gpuBins)
					visitTiles(spans[spanIndex], clipped, addIndex);

				UINT colorOffset = 0;

				if (command.palette != nullptr)
				{
					auto& palette = *command.palette;

					// A remembered slot is valid only if this batch has packed this exact palette there.

					if (palette.buildSlot >= paletteSlots.size() || paletteSlots[palette.buildSlot] != &palette)
					{
						if (colors.size() + palette.values.size() > bitmaps->BufferElements(sizeof(UINT)))
							return false;

						palette.buildSlot = paletteSlots.size();
						paletteSlots.push_back(&palette);
						colors.insert(colors.end(), palette.values.begin(), palette.values.end());
					}

					colorOffset = static_cast<UINT>((palette.buildSlot + 1) * palette.values.size());
				}

				SConstants data{ dispatchArea(command.placed, command.view), clipped, { static_cast<UINT>(command.mode), command.factor, command.placed == command.clipped ? 0u : 1u, static_cast<std::int64_t>(command.placed.x) + command.placed.width - 1 >= command.view.width ? 1u : 0u }, { command.image != nullptr ? command.image->offset : 0u, colorOffset, 0, 0 }, { } };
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

					if (command.mode == ESpriteMode::Shade)
					{
						for (UINT i = 0; i < 3; ++i)
						{
							data.masks[i] = g32BitPixelConverter->GetChannelMask(i);

							if (!hasShifts)
							{
								frame.rightShifts[i] = g32BitPixelConverter->GetChannelRightShift(i);
								frame.leftShifts[i] = g32BitPixelConverter->GetChannelLeftShift(i);
							}
						}

						hasShifts = true;
					}
				}

				draws.push_back(data);
			}

			phases.Next(EPhase::TileLists);
			const auto inputRangeElements = scheduled || hasCoarse ? PackActiveTiles() : rangeElements;
			buildBufferGrows += build.RetainedBytes() > retainedBefore;

			phases.Next(EPhase::Inputs);
			auto stream = EInputStream::World;

			if (pendingHud)
			{
				stream = EInputStream::Hud;
			}
			else if (columnMode)
			{
				stream = EInputStream::WorldMatrix;
			}
			else if (commands.front().mode == ESpriteMode::PaletteRemap)
			{
				stream = EInputStream::WorldRemap;
			}
			else if (pendingRestricted)
			{
				stream = EInputStream::Overlay;
			}

			auto& inputs = inputSets[static_cast<std::size_t>(stream)];

			if (!UpdateInput(inputs[0], colors.data(), static_cast<UINT>(colors.size() * sizeof(UINT)), sizeof(UINT), false, optimization.uploaded[0]))
				return false;

			if (!UpdateInput(inputs[1], draws.data(), static_cast<UINT>(draws.size() * sizeof(SConstants)), sizeof(SConstants), true, optimization.uploaded[1]))
				return false;

			if (!UpdateInput(inputs[2], ranges.data(), static_cast<UINT>(inputRangeElements * sizeof(ranges[0])), sizeof(ranges[0]), true, optimization.uploaded[2]))
				return false;

			if (!UpdateInput(inputs[3], indices.data(), static_cast<UINT>(references * sizeof(UINT)), sizeof(UINT), false, optimization.uploaded[3]))
				return false;

			phases.Next(EPhase::Replay);
			std::function<void()> replay;

			if (compactReplay)
			{
				std::vector<SReplaySprite> recorded;
				recorded.reserve(commands.size());

				for (const auto& command : commands)
				{
					recorded.push_back({ command.manager, command.id, command.x, command.y, command.mode, command.factor, command.palette, command.effectColour, command.effectHud });
				}

				optimization.replayBytesSaved += commands.size() * (sizeof(SCommand) - sizeof(SReplaySprite));
				replay = [root = target.root, view = target.view, recorded = std::move(recorded)]()
				{
					CBitmap alias(root, view);
					Replay(&alias, recorded);
				};
			}
			else
			{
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

				replay = [root = target.root, view = target.view, hud = pendingHud, recorded = std::move(replayCommands)]()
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
			}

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
				frame.dirty = span.dirty;
				frame.tiles[0] = span.gpuBins ? static_cast<UINT>(span.first) : span.tileX;
				frame.tiles[1] = span.gpuBins ? static_cast<UINT>(span.end - span.first) : span.tileY;
				frame.tiles[2] = span.gpuBins ? 0u : span.columns;
				frame.tiles[3] = static_cast<UINT>(target.view.height);
				frame.origin[0] = target.view.x;
				frame.origin[1] = target.view.y;
				frame.origin[2] = static_cast<int>(span.rangeBase);
				frame.origin[3] = span.activeTileCount ? static_cast<int>(span.activeTileBase + 1) : 0;
				auto* kernel = span.columnMode ? matrixShader.Get() : shader.Get();

				if (span.savedDispatches)
				{
					kernel = fusedShader.Get();
				}
				else if (span.coarse)
				{
					kernel = coarseShader.Get();
				}
				else if (!span.columnMode && span.gpuBins)
				{
					kernel = binnedShader.Get();
				}

				context->CSSetShader(kernel, nullptr, 0);
				context->UpdateSubresource(constants.Get(), 0, nullptr, &frame, 0, 0);
				auto* gpuSample = BeginGpuSample(span);

				if (span.savedDispatches)
				{
					// Align four-column groups to the 32-column index grid.
					context->Dispatch((span.dirty.width + (span.dirty.x & 3) + 3) / 4, 1, 1);
					++frameFused;
					frameSaved += span.savedDispatches;
					++fusedDispatches;
					savedDispatches += span.savedDispatches;
					fusedCommands += span.end - span.first;
				}
				else if (span.columnMode)
				{
					context->Dispatch((span.dirty.width + 63) / 64, 1, 1);
					++frameMatrix;
					++matrixDispatches;
				}
				else
				{
					if (span.gpuBins)
					{
						context->Dispatch((span.dirty.width + 15) / 16, (span.dirty.height + 15) / 16, 1);
					}
					else if (span.coarse && !span.activeTileCount)
					{
						context->Dispatch(span.columns * 4, span.rows * 4, 1);
					}
					else if (span.activeTileCount)
					{
						context->Dispatch(span.activeTileCount * 4, 4, 1);
					}
					else
					{
						context->Dispatch((span.dirty.width + 7) / 8, (span.dirty.height + 7) / 8, 1);
					}

					++pixelDispatches;
					parallelCommands += columnMode ? span.end - span.first : 0;
				}

				EndGpuSample(gpuSample);
			}

			if (columnMode)
			{
				scheduledBatches += scheduled;
				originalPassTotal += originalPasses;
				scheduledPassTotal += spans.size();
				peakPasses = (std::max<std::uint64_t>)(peakPasses, spans.size());
				mixedBatches += spans.size() > 1;
			}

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
		auto* properties = NMasterPropertyManager::CPropertyManager::sTheObjectPtr;
		mState->verifyBackgrounds = properties != nullptr && properties->Property_GetIntegerValue("gfx_renderer_verify") != 0;
		const int bins = properties ? properties->Property_GetIntegerValue("gfx_sprite_bins", 1) : 1;
		mState->binMode = bins == 0 || bins == 2 ? bins : 1;
		const int fusion = properties ? properties->Property_GetIntegerValue("gfx_matrix_fusion", 1) : 1;
		mState->fusionMode = fusion == 0 || fusion == 2 ? fusion : 1;
		Logging::Event(Logging::ECategory::Renderer, "sprite_bin_mode", "revision=42 mode=%d matrix_fusion=%d", mState->binMode, mState->fusionMode);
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
		mState->restrictedTarget = bitmap->GetDepth() == 1 || NXSys2DApp::IsRemasterHudBitmap(bitmap);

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

		const bool hud = mState->restrictedTarget && bitmap->GetDepth() == 2;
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

			if (px < (std::numeric_limits<int>::min)() || px + placed.width > (std::numeric_limits<int>::max)() || py < (std::numeric_limits<int>::min)() || py + placed.height > (std::numeric_limits<int>::max)())
				return false;

			placed.x = static_cast<std::int32_t>(px);
			placed.y = static_cast<std::int32_t>(py);

			if (!placed.IsTouching(bitmap->GetRectangle()))
				return true;

			auto clipped = placed;
			clipped.CutInside(bitmap->GetRectangle());

			if (mode == ESpriteMode::EffectMatrix && image->matrixReach.empty() && static_cast<std::size_t>(placed.height) * sizeof(UINT) <= mState->bitmaps->AvailableCacheBytes())
			{
				image->PrepareMatrixReach();
				mState->cacheBytes += image->MatrixBytes();
			}

			if (mode == ESpriteMode::EffectMatrix && !image->matrixReach.empty())
			{
				auto active = image->matrixBounds;
				active.x += placed.x;
				active.y += placed.y;
				const auto pixels = static_cast<std::uint64_t>(clipped.width) * clipped.height;

				if (!active.width || !active.IsTouching(clipped))
				{
					++mState->optimization.identityMatrices;
					mState->optimization.matrixTrimmedPixels += pixels;

					return true;
				}

				clipped.CutInside(active);
				mState->optimization.matrixTrimmedPixels += pixels - static_cast<std::uint64_t>(clipped.width) * clipped.height;
			}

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

		if (size > mState->bitmaps->BufferElements(sizeof(SState::SPixel)))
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
		if (gGuiRoot == nullptr || Root(destination) != gGuiRoot || !mState->bitmaps->CanSnapshotTile(source, destination))
			return false;

		const auto& bounds = destination->GetRectangle();

		if (x >= bounds.width || y >= bounds.height)
			return true;

		try
		{
			if (x < 0)
				x %= source->GetRectangle().width;

			if (y < 0)
				y %= source->GetRectangle().height;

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
		if (gGuiRoot == nullptr || Root(destination) != gGuiRoot || Uses(source) || !mState->bitmaps->CanSnapshotImage(source, destination, mode))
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
		if (mState->disabled || !mState->bitmaps->IsUsable() || bitmap != mState->bitmap || !RepresentableRectangle(rectangle))
			return false;

		auto clipped = rectangle;
		clipped.Validate();

		if (!clipped.IsTouching(bitmap->GetRectangle()))
			return true;

		clipped.CutInside(bitmap->GetRectangle());

		if (clipped.width <= 0 || clipped.height <= 0)
			return true;

		const auto depth = bitmap->GetDepth();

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
		const auto depth = bitmap->GetDepth();

		if (mState->disabled || !mState->bitmaps->IsUsable() || bitmap != mState->bitmap || (depth != 1 && depth != 2) || bitmap->GetStorageAddress() == nullptr)
			return false;

		// Leave extreme original wraparound cases to the unchanged CPU implementation.

		if (!RepresentableRectangle(rectangle))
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
		// Queued commands and journal entries retain their own immutable images.
		// Stop retaining cache entries when the original bitmap goes away.
		const auto releaseImage = [bitmap](auto& cache, std::size_t& bytes)
		{
			const auto found = cache.find(bitmap);

			if (found != cache.end())
			{
				bytes -= found->second->bytes;
				cache.erase(found);
			}
		};
		releaseImage(mState->tileImages, mState->tileCacheBytes);
		releaseImage(mState->bitmapImages, mState->bitmapCacheBytes);
		const auto found = mState->snapshotSources.find(bitmap);

		if (found != mState->snapshotSources.end())
		{
			mState->snapshotSourceBytes -= found->second.bytes;
			mState->snapshotSources.erase(found);
			++mState->snapshotSourceEvictions;
		}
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

		if (mState->build.RetainedBytes() > mState->bitmaps->AvailableCacheBytes())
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
				Logging::Event(Logging::ECategory::Renderer, "sprite_hardware_batch", "revision=42 reason=%s commands=%zu fills=%llu matrices=%llu submit_ms=%llu success=%u disabled=%u", reason, mState->commands.size(), static_cast<unsigned long long>(fills), static_cast<unsigned long long>(matrices), static_cast<unsigned long long>(finished - started), static_cast<unsigned>(success), static_cast<unsigned>(mState->disabled));

			if (finished - mState->summaryStart >= 5000)
			{
				mState->ReportProfiles();
				Logging::Event(Logging::ECategory::Renderer, "sprite_hardware_summary", "revision=42 batches=%llu hud_batches=%llu hud_mixed_view_batches=%llu hud_batch_commands=%llu sprites=%llu fills=%llu matrices=%llu column_batches=%llu remaps=%llu draw_area_commands=%llu darken_commands=%llu noop_matrices=%llu queue_breaks=%llu pass_ends=%llu max_batch_commands=%llu noop_shadows=%llu sprite_uploads=%llu sprite_upload_bytes=%llu pool_resets=%llu pool_capacity_bytes=%zu pool_used_bytes=%zu cached_bytes=%zu render_submit_ms=%llu input_buffer_grows=%llu input_buffer_updates=%llu input_upload_bytes=%llu bitmap_cache_bytes=%zu", static_cast<unsigned long long>(mState->batches), static_cast<unsigned long long>(mState->hudBatches), static_cast<unsigned long long>(mState->mixedViewHudBatches), static_cast<unsigned long long>(mState->groupedHudCommands), static_cast<unsigned long long>(mState->sprites), static_cast<unsigned long long>(mState->fills), static_cast<unsigned long long>(mState->matrixCommands), static_cast<unsigned long long>(mState->columnBatches), static_cast<unsigned long long>(mState->remaps), static_cast<unsigned long long>(mState->drawAreaCommands), static_cast<unsigned long long>(mState->darkenCommands), static_cast<unsigned long long>(mState->noopMatrices), static_cast<unsigned long long>(mState->queueBreaks), static_cast<unsigned long long>(mState->passEnds), static_cast<unsigned long long>(mState->maxBatchCommands), static_cast<unsigned long long>(mState->noopShadows), static_cast<unsigned long long>(mState->uploads), static_cast<unsigned long long>(mState->uploadBytes), static_cast<unsigned long long>(mState->poolResets), mState->imagePools[0].capacity + mState->imagePools[1].capacity, mState->imagePools[0].used + mState->imagePools[1].used, mState->cacheBytes, static_cast<unsigned long long>(mState->renderMilliseconds), static_cast<unsigned long long>(mState->inputBufferGrows), static_cast<unsigned long long>(mState->inputBufferUpdates), static_cast<unsigned long long>(mState->inputUploadBytes), mState->bitmapCacheBytes);

				for (std::size_t i = 0; i < mState->imagePools.size(); ++i)
				{
					auto& pool = mState->imagePools[i];
					Logging::Event(Logging::ECategory::Renderer, "sprite_image_pool_summary", "revision=42 kind=%s uploads=%llu upload_bytes=%llu resets=%llu capacity_bytes=%zu used_bytes=%zu growth_copies=%llu growth_copy_bytes=%llu", i == 0 ? "sprites" : "snapshots", static_cast<unsigned long long>(pool.uploads), static_cast<unsigned long long>(pool.uploadBytes), static_cast<unsigned long long>(pool.resets), pool.capacity, pool.used, static_cast<unsigned long long>(pool.growthCopies), static_cast<unsigned long long>(pool.growthCopyBytes));
					pool.uploads = pool.uploadBytes = pool.resets = pool.growthCopies = pool.growthCopyBytes = 0;
				}

				Logging::Event(Logging::ECategory::Renderer, "sprite_hud_budget_summary", "revision=42 shared_image_reuses=%llu command_limits=%llu tile_limits=%llu image_limits=%llu", static_cast<unsigned long long>(mState->sharedImageReuses), static_cast<unsigned long long>(mState->hudLimits[0]), static_cast<unsigned long long>(mState->hudLimits[1]), static_cast<unsigned long long>(mState->hudLimits[2]));
				mState->sharedImageReuses = 0;
				mState->hudLimits = { };

				Logging::Event(Logging::ECategory::Renderer, "sprite_snapshot_transfer_summary", "revision=42 source_creates=%llu source_evictions=%llu full_uploads=%llu delta_uploads=%llu unchanged_reuses=%llu gpu_copies=%llu update_calls=%llu upload_bytes_saved=%llu source_bytes=%zu source_count=%zu", static_cast<unsigned long long>(mState->snapshotSourceCreates), static_cast<unsigned long long>(mState->snapshotSourceEvictions), static_cast<unsigned long long>(mState->snapshotFullUploads), static_cast<unsigned long long>(mState->snapshotDeltaUploads), static_cast<unsigned long long>(mState->snapshotSourceReuses), static_cast<unsigned long long>(mState->snapshotSourceCopies), static_cast<unsigned long long>(mState->snapshotUpdateCalls), static_cast<unsigned long long>(mState->snapshotUploadBytesSaved), mState->snapshotSourceBytes, mState->snapshotSources.size());
				mState->snapshotSourceCreates = mState->snapshotSourceEvictions = mState->snapshotFullUploads = mState->snapshotDeltaUploads = 0;
				mState->snapshotSourceReuses = mState->snapshotSourceCopies = mState->snapshotUpdateCalls = mState->snapshotUploadBytesSaved = 0;
				Logging::Event(Logging::ECategory::Renderer, "sprite_snapshot_slot_summary", "revision=42 reused_slots=%llu avoided_copy_bytes=%llu", static_cast<unsigned long long>(mState->snapshotSlotReuses), static_cast<unsigned long long>(mState->snapshotSlotBytes));
				mState->snapshotSlotReuses = mState->snapshotSlotBytes = 0;

				Logging::Event(Logging::ECategory::Renderer, "sprite_matrix_schedule_summary", "scheduled_batches=%llu original_passes=%llu scheduled_passes=%llu peak_passes=%llu matrix_only_dispatches=%llu fused_dispatches=%llu fused_commands=%llu saved_dispatches=%llu sparse_passes=%llu skipped_tiles=%llu", static_cast<unsigned long long>(mState->scheduledBatches), static_cast<unsigned long long>(mState->originalPassTotal), static_cast<unsigned long long>(mState->scheduledPassTotal), static_cast<unsigned long long>(mState->peakPasses), static_cast<unsigned long long>(mState->matrixDispatches), mState->fusedDispatches, mState->fusedCommands, mState->savedDispatches, static_cast<unsigned long long>(mState->sparsePasses), static_cast<unsigned long long>(mState->skippedTiles));
				mState->sparsePasses = mState->skippedTiles = 0;
				mState->fusedDispatches = mState->fusedCommands = mState->savedDispatches = 0;
				mState->scheduledBatches = mState->originalPassTotal = mState->scheduledPassTotal = mState->peakPasses = 0;
				Logging::Event(Logging::ECategory::Renderer, "sprite_span_summary", "revision=42 mixed_batches=%llu pixel_dispatches=%llu matrix_dispatches=%llu parallel_commands_in_mixed=%llu", static_cast<unsigned long long>(mState->mixedBatches), static_cast<unsigned long long>(mState->pixelDispatches), static_cast<unsigned long long>(mState->matrixDispatches), static_cast<unsigned long long>(mState->parallelCommands));
				mState->mixedBatches = mState->pixelDispatches = mState->matrixDispatches = mState->parallelCommands = 0;
				Logging::Event(Logging::ECategory::Renderer, "sprite_build_buffer_summary", "revision=42 growth_batches=%llu trims=%llu retained_bytes=%zu", static_cast<unsigned long long>(mState->buildBufferGrows), static_cast<unsigned long long>(mState->buildBufferTrims), mState->build.RetainedBytes());
				mState->buildBufferGrows = mState->buildBufferTrims = 0;

				for (auto& entry : mState->barrierSummaries)
				{
					if (entry.batches != 0)
						Logging::Event(Logging::ECategory::Renderer, "sprite_hardware_barrier_summary", "revision=42 reason=%s batches=%llu commands=%llu submit_ms=%llu", entry.reason, static_cast<unsigned long long>(entry.batches), static_cast<unsigned long long>(entry.commands), static_cast<unsigned long long>(entry.submitMilliseconds));

					entry.batches = entry.commands = entry.submitMilliseconds = 0;
				}

				mState->summaryStart = finished;
				mState->batches = mState->sprites = mState->uploads = mState->renderMilliseconds = 0;
				mState->hudBatches = mState->mixedViewHudBatches = mState->groupedHudCommands = 0;
				mState->fills = mState->queueBreaks = mState->passEnds = mState->maxBatchCommands = 0;
				mState->uploadBytes = mState->poolResets = mState->noopShadows = 0;
				Logging::Event(Logging::ECategory::Renderer, "sprite_residency_summary", "revision=42 avoided_input_bytes=%llu", static_cast<unsigned long long>(mState->avoidedInputBytes));
				mState->avoidedInputBytes = 0;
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
	}

	bool CSpriteRenderer::DefersHudBatch() const
	{

		return mState->pendingHud;
	}

	void CSpriteRenderer::FinishPresentedFrame(SPresentProfile& profile) noexcept
	{
		profile.spriteBins = mState->UseCoarseBins() ? 1 : 0;
		profile.matrixFusion = mState->UseFusion() ? 1 : 0;
		profile.matrixDispatches = mState->frameMatrix;
		profile.fusedDispatches = mState->frameFused;
		profile.savedDispatches = mState->frameSaved;
		mState->frameMatrix = mState->frameFused = mState->frameSaved = 0;
		++mState->presentedFrames;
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
				mState->cacheBytes -= image.second->bytes + image.second->MatrixBytes();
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
		const auto depth = bitmap->GetDepth();
		const auto* bounds = static_cast<const SRectangle*>(BobManager_GetBobAreaRectanglePtr(manager, id));
		const SRectangle missing(0, 0, 0, 0);
		const auto& bob = bounds != nullptr ? *bounds : missing;
		SBitmapTarget target;
		const char* reason = depth != 2 ? "depth" : palette == nullptr                                ? "palette"
		                                        : !mState->bitmaps->ResolveDrawTarget(bitmap, target) ? "target"
		                                                                                              : "image_or_submission";
		Logging::Event(Logging::ECategory::Renderer, "sprite_shade_cpu", "revision=42 reason=%s id=%u type=%u depth=%d brightness=%u x=%d y=%d bob=%d,%d,%d,%d target=%dx%d active_target=%u same_root=%u", reason, id, BobManager_GetBobType(manager, id), depth, factor, x, y, bob.x, bob.y, bob.width, bob.height, bitmap->GetRectangle().width, bitmap->GetRectangle().height, bitmap == mState->bitmap, Root(bitmap) == mState->drawTarget.root);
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

		if (bitmap->GetDepth() != 2)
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
		if (gReplayingSprites || gActiveSprites == nullptr || colour == nullptr || bitmap->GetDepth() != 2)
			return false;

		return gActiveSprites->Submit(manager, id, bitmap, x, y, nullptr, ESpriteMode::ColouredGlyph, colour->GetGolorsAsLong());
	}

	bool SubmitHardwareUnicodeText(CBitmap* bitmap, const SRectangle& placed, const UINT* pixels, const SColorRGB& colour)
	{
		if (gReplayingSprites || bitmap->GetDepth() != 2 || !IsHardwareRendererSelected())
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

		if (bitmap->GetDepth() == 0)
			return true;

		auto* renderer = EffectRenderer();

		return renderer != nullptr && renderer->DrawArea(manager, id, bitmap, x, y, colour, strength);
	}

	bool SubmitHardwareDarken(CBitmap* bitmap, const SRectangle& rectangle, std::uint8_t red, std::uint8_t green, std::uint8_t blue)
	{
		if (gReplayingSprites || (gActiveSprites == nullptr && !IsHardwareRendererSelected()))
			return false;

		if (bitmap->GetDepth() == 0)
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