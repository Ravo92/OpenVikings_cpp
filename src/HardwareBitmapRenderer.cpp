#include "HardwareBitmapRenderer.h"
#include "HardwareSpriteRenderer.h"
#include "MasterPropertyManager.h"
#include "RemasterLog.h"
#include "RendererFrameProfile.h"
#include "X2DApplication.h"
#include "X2DDisplay.h"
#include "XBitmap.h"
#include "XPaletteAccess.h"

#include <d3d11.h>
#include "gHalfSizeShaderCS.h"
#include "gTileShaderCS.h"
#include "gHudCompositeShaderCS.h"
#include <dxgi1_4.h>
#include <wrl/client.h>
#include <algorithm>
#include <array>
#include <cstring>
#include <new>
#include <limits>
#include <unordered_map>
#include <vector>

namespace NRemaster::Rendering
{
	namespace
	{
		using Microsoft::WRL::ComPtr;
		using namespace NXBasics;
		constexpr ULONGLONG VideoMemorySampleMilliseconds = 1000;
		constexpr ULONGLONG SlowCheckpointMilliseconds = 50;
		constexpr std::size_t JournalLimit = 8192;
		constexpr std::size_t JournalBackpressure = 4 * JournalLimit;
		constexpr std::size_t PresentationCommandLimit = 2 * JournalBackpressure;
		constexpr std::size_t JournalByteLimit = 8u * 1024u * 1024u;
		constexpr std::size_t JournalByteBackpressure = 4 * JournalByteLimit;
		constexpr std::size_t CoalescedJournalLimit = 2 * JournalLimit;
		constexpr std::size_t CoalescedJournalByteLimit = 2 * JournalByteLimit;

		// The Windows half-size loops sample even source coordinates.
		struct SHalfSizeRegion
		{
			int sourceX, sourceY, destinationX, destinationY;
			UINT width, height;
			UINT sharedRoot, packedPairs;
		};

		static_assert(sizeof(SHalfSizeRegion) == 32);

		struct STileRegion
		{
			UINT sourceX, sourceY, destinationX, destinationY;
			UINT tileWidth, tileHeight, width, height;
			UINT phaseX, phaseY, indexed, padding;
			std::array<UINT, 256> palette;
		};

		static_assert(sizeof(STileRegion) == 1072 && offsetof(STileRegion, palette) == 48);

		struct SHudCompositeRegion
		{
			UINT x, y, width, height;
			UINT colourKey, padding[3];
			std::array<UINT, 256> palette;
		};

		static_assert(sizeof(SHudCompositeRegion) == 1056 && offsetof(SHudCompositeRegion, palette) == 32);

		template <class Pixel>
		bool CaptureTilePalette(const Pixel* original, Pixel* snapshot, STileRegion& region)
		{
			if (original == nullptr || snapshot == nullptr)
				return false;

			std::copy_n(original, region.palette.size(), snapshot);
			std::copy_n(snapshot, region.palette.size(), region.palette.begin());

			return true;
		}

		bool Verify()
		{
			auto* properties = NMasterPropertyManager::CPropertyManager::sTheObjectPtr;

			return properties != nullptr && properties->Property_GetIntegerValue("gfx_renderer_verify") != 0;
		}

		const CBitmap* Root(const CBitmap* bitmap)
		{
			while (bitmap != nullptr && bitmap->GetSourceBitmap() != nullptr)
			{
				bitmap = bitmap->GetSourceBitmap();
			}

			return bitmap;
		}

		bool Resolve(const CBitmap* bitmap, SBitmapTarget& target, bool allowNarrow = false, bool allowHud = false)
		{
			if (bitmap == nullptr || (!allowHud && NXSys2DApp::IsRemasterHudBitmap(bitmap)))
				return false;

			const auto depth = bitmap->GetDepth();

			if (depth < 0 || depth > 2 || (!allowNarrow && depth != 2))
				return false;

			const UINT pixelBytes = 1u << depth;
			const auto& rectangle = bitmap->GetRectangle();
			std::int64_t x = 0, y = 0;
			const CBitmap* root = bitmap;

			while (root->GetSourceBitmap() != nullptr)
			{
				x += root->GetSourceX();
				y += root->GetSourceY();
				root = root->GetSourceBitmap();
			}

			const auto& bounds = root->GetRectangle();

			if (rectangle.x != 0 || rectangle.y != 0 || rectangle.width <= 0 || rectangle.height <= 0 || bounds.x != 0 || bounds.y != 0 || bounds.width <= 0 || bounds.height <= 0 || bounds.width > D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION || bounds.height > D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION || x < 0 || y < 0 || x + rectangle.width > bounds.width || y + rectangle.height > bounds.height)
				return false;

			const UINT rowPixels = static_cast<UINT>(bounds.width);
			const UINT pitch = rowPixels * pixelBytes;

			if (root->GetDepth() != depth || root->GetRowPixelCount() != rowPixels || bitmap->GetRowPixelCount() != rowPixels ||
			    root->GetRowByteCount() != pitch || bitmap->GetRowByteCount() != pitch)
				return false;

			const auto* pixels = root->GetStorageAddress();

			if (pixels == nullptr || bitmap->GetStorageAddress() != pixels + y * pitch + x * pixelBytes)
				return false;

			target.root = const_cast<CBitmap*>(root);
			target.view = SRectangle(static_cast<int>(x), static_cast<int>(y), rectangle.width, rectangle.height);
			target.pixelBytes = pixelBytes;

			return true;
		}

		bool StorageOverlaps(const SBitmapTarget& from, const SBitmapTarget& to)
		{
			const auto fromAddress = reinterpret_cast<std::uintptr_t>(from.root->GetStorageAddress());
			const auto toAddress = reinterpret_cast<std::uintptr_t>(to.root->GetStorageAddress());
			const auto fromBytes = static_cast<std::size_t>(from.root->GetRectangle().width) * from.root->GetRectangle().height * from.pixelBytes;
			const auto toBytes = static_cast<std::size_t>(to.root->GetRectangle().width) * to.root->GetRectangle().height * to.pixelBytes;

			return fromAddress <= toAddress ? toAddress - fromAddress < fromBytes : fromAddress - toAddress < toBytes;
		}

		SRectangle Combine(const SRectangle& first, const SRectangle& second)
		{
			if (first.width == 0 || first.height == 0)
				return second;

			const auto x = (std::min)(first.x, second.x), y = (std::min)(first.y, second.y);

			return SRectangle(x, y, (std::max)(first.x + first.width, second.x + second.width) - x, (std::max)(first.y + first.height, second.y + second.height) - y);
		}

		struct SDirtyRegions
		{
			struct SRegion
			{
				SRectangle area{ 0, 0, 0, 0 };
			};

			std::array<SRegion, 64> regions;
			std::size_t count = 0;
			bool coalesced = false;

			void Clear()
			{
				count = 0;
				coalesced = false;
			}

			bool Push(const SRectangle& area)
			{
				if (area.width <= 0 || area.height <= 0)
					return true;

				if (count == regions.size())
					return false;

				regions[count++].area = area;

				return true;
			}

			bool AppendAdjacent(SRectangle area)
			{
				for (std::size_t i = 0; i < count;)
				{
					const auto& other = regions[i].area;
					const bool horizontal = area.y == other.y && area.height == other.height && (area.x + area.width == other.x || other.x + other.width == area.x);
					const bool vertical = area.x == other.x && area.width == other.width && (area.y + area.height == other.y || other.y + other.height == area.y);

					if (horizontal || vertical)
					{
						area = Combine(area, other);
						regions[i] = regions[--count];
						i = 0;
					}
					else
					{
						++i;
					}
				}

				return Push(area);
			}

			bool Add(const SRectangle& area)
			{
				SDirtyRegions fragments, remaining;
				fragments.Push(area);

				// Subtract existing coverage before inserting, so each staged pixel has one owner.

				for (std::size_t i = 0; i < count && fragments.count != 0; ++i)
				{
					const auto& covered = regions[i].area;
					remaining.count = 0;

					for (std::size_t part = 0; part < fragments.count; ++part)
					{
						const auto& rect = fragments.regions[part].area;
						const int right = rect.x + rect.width, bottom = rect.y + rect.height;
						const int x0 = (std::max)(rect.x, covered.x), x1 = (std::min)(right, covered.x + covered.width);
						const int y0 = (std::max)(rect.y, covered.y), y1 = (std::min)(bottom, covered.y + covered.height);

						if (x0 >= x1 || y0 >= y1)
						{
							if (!remaining.Push(rect))
								return false;
						}
						else if (!remaining.Push({ rect.x, rect.y, rect.width, y0 - rect.y }) || !remaining.Push({ rect.x, y1, rect.width, bottom - y1 }) || !remaining.Push({ rect.x, y0, x0 - rect.x, y1 - y0 }) || !remaining.Push({ x1, y0, right - x1, y1 - y0 }))
						{
							return false;
						}
					}

					std::copy_n(remaining.regions.begin(), remaining.count, fragments.regions.begin());
					fragments.count = remaining.count;
				}

				for (std::size_t i = 0; i < fragments.count; ++i)
				{
					if (!AppendAdjacent(fragments.regions[i].area))
						return false;
				}

				return true;
			}

			// Keep disjoint rectangles even when exact subtraction exhausts the table.
			// Expand the cheapest existing region and absorb every overlap it creates.
			void MergeCoverage(SRectangle area)
			{
				const auto pixels = [](const SRectangle& rect)
				{

					return static_cast<std::uint64_t>(rect.width) * rect.height;
				};
				std::size_t best = 0;
				auto cost = pixels(Combine(area, regions[0].area)) - pixels(regions[0].area);

				for (std::size_t i = 1; i < count; ++i)
				{
					const auto& other = regions[i].area;
					const auto added = pixels(Combine(area, other)) - pixels(other);

					if (added < cost)
					{
						best = i;
						cost = added;
					}
				}

				area = Combine(area, regions[best].area);
				regions[best] = regions[--count];

				for (std::size_t i = 0; i < count;)
				{
					const auto& other = regions[i].area;

					if (area.x < other.x + other.width && other.x < area.x + area.width && area.y < other.y + other.height && other.y < area.y + area.height)
					{
						area = Combine(area, other);
						regions[i] = regions[--count];
						i = 0;
					}
					else
					{
						++i;
					}
				}

				Push(area);
				coalesced = true;
			}

			template <class Visit>
			void ForEach(const SRectangle& bounds, const Visit& visit) const
			{
				if (count <= 1)
				{
					visit(bounds);

					return;
				}

				for (std::size_t i = 0; i < count; ++i)
				{
					visit(regions[i].area);
				}
			}

			std::uint64_t Pixels(const SRectangle& bounds) const
			{
				std::uint64_t pixels = 0;
				ForEach(bounds, [&](const SRectangle& area)
				        {
					        pixels += static_cast<std::uint64_t>(area.width) * area.height;
				        });

				return pixels;
			}
		};

		template <class Pixel>
		std::uint64_t PublishRow(void* destination, const UINT* source, int width, bool verify)
		{
			auto* pixels = static_cast<Pixel*>(destination);

			if (!verify)
			{
				if constexpr (sizeof(Pixel) == sizeof(UINT))
				{
					std::memcpy(pixels, source, static_cast<std::size_t>(width) * sizeof(UINT));
				}
				else
				{
					for (int x = 0; x < width; ++x)
					{
						pixels[x] = static_cast<Pixel>(source[x]);
					}
				}

				return 0;
			}

			std::uint64_t mismatches = 0;

			for (int x = 0; x < width; ++x)
			{
				mismatches += pixels[x] != source[x] ? 1u : 0u;
			}

			return mismatches;
		}

		template <class Pixel>
		std::uint64_t PublishMappedArea(void* destination, std::size_t pitch, const D3D11_MAPPED_SUBRESOURCE& mapped, const SRectangle& area, bool verify)
		{
			auto* pixels = static_cast<std::byte*>(destination);
			const auto* source = static_cast<const std::byte*>(mapped.pData);

			if constexpr (sizeof(Pixel) == sizeof(UINT))
			{
				const auto widthBytes = static_cast<std::size_t>(area.width) * sizeof(UINT);

				if (!verify && pitch == widthBytes && mapped.RowPitch == widthBytes)
				{
					std::memcpy(pixels, source, widthBytes * area.height);

					return 0;
				}
			}

			std::uint64_t mismatches = 0;

			for (int y = 0; y < area.height; ++y)
			{
				mismatches += PublishRow<Pixel>(pixels + static_cast<std::size_t>(y) * pitch, reinterpret_cast<const UINT*>(source + static_cast<std::size_t>(y) * mapped.RowPitch), area.width, verify);
			}

			return mismatches;
		}
	}

	struct CBitmapRenderer::SState
	{
		enum class ESurfaceRole : std::size_t
		{
			Other,
			MainWorld,
			WorldComposition,
			Hud,
			HudScratch,
			FrameCapture,
			StaticTerrain,
			ZoomDrawing,
			Count
		};

		static ESurfaceRole GetRole(const CBitmap* root)
		{
			const auto* application = NXSys2DApp::CApplication::sTheObjectPtr;
			const auto* display = application != nullptr ? application->GetDisplay() : nullptr;

			if (display == nullptr)
				return ESurfaceRole::Other;

			if (display->IsHardwareFrameBitmap(root))
				return ESurfaceRole::FrameCapture;

			if (display->GetWorldComposition() == root)
				return ESurfaceRole::WorldComposition;

			if (display->GetHudBitmap() == root)
				return ESurfaceRole::Hud;

			if (display->IsHudBitmap(root))
				return ESurfaceRole::HudScratch;

			return display->IsMainWorldBitmap(root) ? ESurfaceRole::MainWorld : ESurfaceRole::Other;
		}

		struct SSurface
		{
			CBitmap* root;
			ComPtr<ID3D11Texture2D> texture;
			ComPtr<ID3D11UnorderedAccessView> output;
			ComPtr<ID3D11ShaderResourceView> image;
			ComPtr<ID3D11Texture2D> pendingStaging;
			ComPtr<ID3D11Texture2D> checkpointStaging;
			std::vector<UINT> checkpointPixels;
			SRectangle dirty{ 0, 0, 0, 0 };
			SRectangle pendingDirty{ 0, 0, 0, 0 };
			SDirtyRegions dirtyRegions, pendingRegions;
			std::uint64_t pendingPixels = 0;
			std::uint64_t lastUse = 0;
			std::size_t bytes = 0;
			UINT pixelBytes = 0;
			ESurfaceRole role = ESurfaceRole::Other;
			bool valid = false, referenced = false;
			bool pendingReferenced = false, deferredCopy = false;

			void AddDirty(const SRectangle& area)
			{
				const auto previous = dirty;
				dirty = Combine(dirty, area);

				if (role != ESurfaceRole::StaticTerrain || (dirtyRegions.count == 0 && dirty == previous))
					return;

				if (area == dirty)
				{
					dirtyRegions.Clear();

					return;
				}

				// Earlier damage may have arrived before the terrain role was identified.

				if (dirtyRegions.count == 0)
					dirtyRegions.Push(previous);

				if (!dirtyRegions.Add(area))
					dirtyRegions.MergeCoverage(area);
			}
		};

		struct SJournalAsset
		{
			SReplayAsset data;
			std::size_t references = 0;
		};

		struct SReplayOperation
		{
			std::function<void()> replay;
			CBitmap* target;
			SReplayInfo info;
			std::size_t baseBytes;

			void operator()() const
			{
				replay();
			}
		};

		struct SJournal
		{
			std::vector<SReplayOperation> operations;
			std::unordered_map<const void*, SJournalAsset> assets;
			std::size_t commands = 0, bytes = 0, terrain = 0, darken = 0, hudSprites = 0;
			std::size_t textCommands = 0, hudShadedAlpha = 0, batchedTileFills = 0, doubleByteNormal = 0, batchedBitmapImages = 0;
			std::size_t minimapCopies = 0, minimapFrameBlends = 0, colourKeyedCopies = 0, hudClears = 0, timeMasks = 0;
			SDrawAreaCounts drawArea;
			std::size_t halfSizeCopies = 0, narrowHalfSizeCopies = 0, sharedHalfSizeCopies = 0, tileFills = 0;
			std::size_t wrappedCopyGroups = 0;

			void Count(const SReplayInfo& info, bool add)
			{
				const auto adjust = [add](std::size_t& value, std::size_t amount)
				{
					if (add)
					{
						value += amount;
					}
					else
					{
						value -= amount;
					}
				};
				adjust(commands, info.commands);
				adjust(terrain, info.terrain);
				adjust(darken, info.darken);
				adjust(hudSprites, info.hudSprites);
				adjust(textCommands, info.textCommands);
				adjust(hudShadedAlpha, info.hudShadedAlpha);
				adjust(timeMasks, info.timeMasks);
				adjust(batchedTileFills, info.batchedTileFills);
				adjust(doubleByteNormal, info.doubleByteNormal);
				adjust(batchedBitmapImages, info.batchedBitmapImages);
				adjust(minimapCopies, info.minimapCopies);
				adjust(minimapFrameBlends, info.minimapFrameBlends);
				adjust(colourKeyedCopies, info.colourKeyedCopies);
				adjust(hudClears, info.hudClears);
				adjust(halfSizeCopies, info.halfSizeCopies);
				adjust(narrowHalfSizeCopies, info.narrowHalfSizeCopies);
				adjust(sharedHalfSizeCopies, info.sharedHalfSizeCopies);
				adjust(wrappedCopyGroups, info.wrappedCopyGroups);
				adjust(drawArea.total, info.drawArea.total);
				adjust(drawArea.hud, info.drawArea.hud);
				adjust(drawArea.highColor, info.drawArea.highColor);
			}

			bool ReplacesBeforeRead(const CBitmap* root) const
			{
				for (const auto& operation : operations)
				{
					if (operation.info.sourceRoot == root)
						return false;

					if (operation.target == root)
						return operation.info.replacesTarget;
				}

				return false;
			}

			void Clear()
			{
				operations.clear();
				assets.clear();
				commands = bytes = terrain = darken = hudSprites = textCommands = hudShadedAlpha = batchedTileFills = doubleByteNormal = batchedBitmapImages = 0;
				minimapCopies = minimapFrameBlends = colourKeyedCopies = hudClears = timeMasks = 0;
				drawArea = { };
				halfSizeCopies = narrowHalfSizeCopies = sharedHalfSizeCopies = tileFills = 0;
				wrappedCopyGroups = 0;
			}
		};

		struct SReadback
		{
			SSurface* surface;
			SRectangle area;
		};

		struct SReason
		{
			const char* name = nullptr;
			std::uint64_t count = 0, collectMilliseconds = 0;
			std::uint64_t maxCollectMilliseconds = 0, slowPasses = 0;
		};

		struct SMappedReadback
		{
			SSurface* surface;
			SSurface* destination;
			D3D11_MAPPED_SUBRESOURCE data;
		};

		struct SFrameSnapshot
		{
			SSurface* source = nullptr;
			SSurface* target = nullptr;
		};

		struct SRootReadbackProfile
		{
			std::uint64_t stagedPixels = 0, elidedPixels = 0, skippedPixels = 0, readbackPixels = 0, reusedCpuPixels = 0, redirectedPixels = 0;
			std::uint64_t copyTicks = 0, unmapTicks = 0;
		};

		struct SSparseProfile
		{
			std::uint64_t snapshots = 0, regions = 0, boundsPixels = 0, stagedPixels = 0, coalesced = 0, denseMerges = 0;
			std::uint64_t published = 0, verified = 0;
		};

		struct SAsyncProfile
		{
			std::uint64_t polls = 0, notReady = 0, mapRetries = 0, queriesCreated = 0, queriesReused = 0, copiedPixels = 0, deferredPixels = 0, deferredWaits = 0;
			std::uint64_t pollTicks = 0, queueTicks = 0, mapTicks = 0, publishTicks = 0, releaseTicks = 0;

			static std::uint64_t Start()
			{
				LARGE_INTEGER value{ };

				return Logging::Enabled(Logging::ECategory::Renderer) && QueryPerformanceCounter(&value) ? static_cast<std::uint64_t>(value.QuadPart) : 0;
			}

			static void Mark(std::uint64_t& started, std::uint64_t& total)
			{
				if (started == 0)
				{

					return;
				}

				LARGE_INTEGER value{ };
				const auto now = QueryPerformanceCounter(&value) ? static_cast<std::uint64_t>(value.QuadPart) : 0;

				if (now >= started)
					total += now - started;

				started = now;
			}
		};

		struct SJournalPressureProfile
		{
			std::size_t peakCommands = 0, peakBytes = 0;
			std::uint64_t extendedGroups = 0, lateCopies = 0, latePixels = 0;
			std::uint64_t commandTrips = 0, byteTrips = 0, presentationQueues = 0, midFrameQueues = 0;
			std::uint64_t drains = 0, completedDrains = 0, blockingMaps = 0, syncFallbacks = 0, drainTicks = 0;
		};

		ComPtr<ID3D11Device> device;
		ComPtr<ID3D11DeviceContext> context;
		ComPtr<IDXGIAdapter3> videoMemoryAdapter;
		ComPtr<ID3D11ComputeShader> halfSizeShader;
		ComPtr<ID3D11Buffer> halfSizeConstants;
		ComPtr<ID3D11Texture2D> halfSizeSnapshot;
		ComPtr<ID3D11ShaderResourceView> halfSizeSnapshotView;
		ComPtr<ID3D11ComputeShader> tileShader;
		ComPtr<ID3D11Buffer> tileConstants;
		ComPtr<ID3D11ComputeShader> hudCompositeShader;
		ComPtr<ID3D11Buffer> hudCompositeConstants;
		ComPtr<ID3D11Texture2D> hudCompositeSource;
		ComPtr<ID3D11ShaderResourceView> hudCompositeImage;
		std::unordered_map<const CBitmap*, std::unique_ptr<SSurface>> surfaces;
		SJournal journal, pending;
		ComPtr<ID3D11Query> pendingReady, idleCheckpointQuery;
		std::vector<SMappedReadback> asyncMaps;
		SFrameSnapshot pendingFrame;
		SAsyncProfile asyncProfile;
		SJournalPressureProfile journalPressure;
		SSparseProfile sparseProfile;
		std::array<SRootReadbackProfile, static_cast<std::size_t>(ESurfaceRole::Count)> asyncRoots;
		std::size_t surfaceBytes = 0, surfaceLimit = 0, peakSurfaceBytes = 0;
		DXGI_QUERY_VIDEO_MEMORY_INFO videoMemory{ };
		std::size_t adaptiveSurfaceLimit = 0;
		std::size_t availableCacheBytes = (std::numeric_limits<std::size_t>::max)();
		UINT bufferBytes = D3D11_REQ_RESOURCE_SIZE_IN_MEGABYTES_EXPRESSION_A_TERM * 1024u * 1024u;
		ULONGLONG nextVideoMemorySample = 0;
		std::uint64_t surfaceUse = 0, budgetPressure = 0, budgetCheckpoints = 0, cleanEvictions = 0, syncedEvictions = 0, oversizedRequests = 0;
		bool usable = true;
		bool asyncAvailable = true;
		ULONGLONG fieldWait = 0, summaryAt = 0, slowReportAt = 0;
		std::uint64_t uploads = 0, copies = 0, commits = 0, checkpoints = 0, readbacks = 0, uploadPixels = 0, readbackPixels = 0, recoveries = 0;
		std::uint64_t halfSizeCopies = 0, tileFills = 0, hudSprites = 0;
		std::uint64_t textCommands = 0, hudShadedAlpha = 0, batchedTileFills = 0, doubleByteNormal = 0, batchedBitmapImages = 0;
		std::uint64_t minimapCopies = 0, minimapFrameBlends = 0, colourKeyedCopies = 0, hudClears = 0, timeMasks = 0;
		std::uint64_t asyncQueued = 0, asyncPublished = 0, asyncMerged = 0;
		std::uint64_t sharedImageReuses = 0;
		std::uint64_t retiredOperations = 0, retiredCommands = 0, retiredBytes = 0, skippedBaselineRoots = 0, skippedBaselinePixels = 0;
		std::uint64_t fullCopyReplacements = 0, retiredCopyOperations = 0;
		std::uint64_t wrappedCopyGroups = 0, wrappedCopyRegions = 0, zoomCopyGroups = 0;
		std::array<std::uint64_t, 2> stagingCreates{ }, stagingReuses{ };
		std::uint64_t cpuBufferGrows = 0, checkpointPrepareMilliseconds = 0, checkpointSubmitMilliseconds = 0, checkpointCollectMilliseconds = 0;
		std::array<SReason, 16> reasons{ };

		bool Check(HRESULT result, const char* operation)
		{
			if (SUCCEEDED(result))
				return true;

			Logging::Event(Logging::ECategory::Renderer, "bitmap_hardware_failed", "revision=38 operation=%s HRESULT=0x%08X", operation, static_cast<unsigned>(result));

			return false;
		}

		void Unbind()
		{
			ID3D11ShaderResourceView* empty[5]{ };
			ID3D11UnorderedAccessView* output = nullptr;
			context->PSSetShaderResources(0, 1, empty);
			context->CSSetShaderResources(0, 5, empty);
			context->CSSetUnorderedAccessViews(0, 1, &output, nullptr);
		}

		void InitializeHalfSize()
		{
			D3D11_BUFFER_DESC description{ };
			description.ByteWidth = sizeof(SHalfSizeRegion);
			description.BindFlags = D3D11_BIND_CONSTANT_BUFFER;

			if (!Check(device->CreateBuffer(&description, nullptr, &halfSizeConstants), "half_size_constants"))
			{

				return;
			}

			Check(device->CreateComputeShader(gHalfSizeShaderCS, sizeof(gHalfSizeShaderCS), nullptr, &halfSizeShader), "half_size_shader");
		}

		void InitializeTile()
		{
			D3D11_BUFFER_DESC description{ };
			description.ByteWidth = sizeof(STileRegion);
			description.BindFlags = D3D11_BIND_CONSTANT_BUFFER;

			if (Check(device->CreateBuffer(&description, nullptr, &tileConstants), "tile_constants"))
				Check(device->CreateComputeShader(gTileShaderCS, sizeof(gTileShaderCS), nullptr, &tileShader), "tile_shader");
		}

		void InitializeHudComposite()
		{
			D3D11_BUFFER_DESC description{ };
			description.ByteWidth = sizeof(SHudCompositeRegion);
			description.BindFlags = D3D11_BIND_CONSTANT_BUFFER;

			if (Check(device->CreateBuffer(&description, nullptr, &hudCompositeConstants), "hud_composite_constants"))
				Check(device->CreateComputeShader(gHudCompositeShaderCS, sizeof(gHudCompositeShaderCS), nullptr, &hudCompositeShader), "hud_composite_shader");
		}

		bool PrepareHudCompositeSource(UINT width, UINT height)
		{
			D3D11_TEXTURE2D_DESC description{ };

			if (hudCompositeImage != nullptr)
			{
				hudCompositeSource->GetDesc(&description);

				if (description.Width == width && description.Height == height)
					return true;
			}

			hudCompositeImage.Reset();
			hudCompositeSource.Reset();
			description = { };
			description.Width = width;
			description.Height = height;
			description.MipLevels = description.ArraySize = description.SampleDesc.Count = 1;
			description.Format = DXGI_FORMAT_R32_UINT;
			description.BindFlags = D3D11_BIND_SHADER_RESOURCE;

			return Check(device->CreateTexture2D(&description, nullptr, &hudCompositeSource), "hud_composite_source") && Check(device->CreateShaderResourceView(hudCompositeSource.Get(), nullptr, &hudCompositeImage), "hud_composite_view");
		}

		void DispatchHudComposite(const SBitmapTarget& target, const SHudCompositeRegion& region, const UINT* pixels)
		{
			context->UpdateSubresource(hudCompositeSource.Get(), 0, nullptr, pixels, region.width * sizeof(UINT), 0);
			context->UpdateSubresource(hudCompositeConstants.Get(), 0, nullptr, &region, 0, 0);
			context->CSSetShader(hudCompositeShader.Get(), nullptr, 0);
			auto* constants = hudCompositeConstants.Get();
			auto* image = hudCompositeImage.Get();
			context->CSSetConstantBuffers(0, 1, &constants);
			context->CSSetShaderResources(0, 1, &image);
			context->CSSetUnorderedAccessViews(0, 1, &target.output, nullptr);
			context->Dispatch((region.width + 7) / 8, (region.height + 7) / 8, 1);
			Unbind();
			constants = nullptr;
			context->CSSetConstantBuffers(0, 1, &constants);
			context->CSSetShader(nullptr, nullptr, 0);
		}

		bool PrepareHalfSizeSnapshot(const SRectangle& view)
		{
			D3D11_TEXTURE2D_DESC description{ };

			if (halfSizeSnapshotView != nullptr)
			{
				halfSizeSnapshot->GetDesc(&description);

				if (description.Width == static_cast<UINT>(view.width) && description.Height == static_cast<UINT>(view.height))
					return true;
			}

			halfSizeSnapshotView.Reset();
			halfSizeSnapshot.Reset();
			description = { };
			description.Width = view.width;
			description.Height = view.height;
			description.MipLevels = description.ArraySize = description.SampleDesc.Count = 1;
			description.Format = DXGI_FORMAT_R32_UINT;
			description.BindFlags = D3D11_BIND_SHADER_RESOURCE;

			return Check(device->CreateTexture2D(&description, nullptr, &halfSizeSnapshot), "half_size_snapshot") && Check(device->CreateShaderResourceView(halfSizeSnapshot.Get(), nullptr, &halfSizeSnapshotView), "half_size_snapshot_view");
		}

		void DispatchHalfSize(const SBitmapTarget& from, const SBitmapTarget& to, const SRectangle& area, bool packedPairs)
		{
			const bool sharedRoot = from.root == to.root;
			auto* image = from.image;

			if (sharedRoot)
			{
				const D3D11_BOX box{ static_cast<UINT>(from.view.x), static_cast<UINT>(from.view.y), 0, static_cast<UINT>(from.view.x + from.view.width), static_cast<UINT>(from.view.y + from.view.height), 1 };
				context->CopySubresourceRegion(halfSizeSnapshot.Get(), 0, 0, 0, 0, from.texture, 0, &box);
				image = halfSizeSnapshotView.Get();
			}

			const SHalfSizeRegion region{ from.view.x, from.view.y, to.view.x, to.view.y, static_cast<UINT>(area.width), static_cast<UINT>(area.height), sharedRoot, packedPairs };
			ID3D11Buffer* constants = halfSizeConstants.Get();
			context->UpdateSubresource(constants, 0, nullptr, &region, 0, 0);
			context->CSSetShader(halfSizeShader.Get(), nullptr, 0);
			context->CSSetConstantBuffers(0, 1, &constants);
			context->CSSetShaderResources(0, 1, &image);
			context->CSSetUnorderedAccessViews(0, 1, &to.output, nullptr);
			context->Dispatch((region.width + 7) / 8, (region.height + 7) / 8, 1);
			Unbind();
			constants = nullptr;
			context->CSSetConstantBuffers(0, 1, &constants);
			context->CSSetShader(nullptr, nullptr, 0);
		}

		void ClearPending()
		{
			pendingFrame = { };
			pending.Clear();
			pendingReady.Reset();

			for (auto& entry : surfaces)
			{
				entry.second->pendingReferenced = false;
				entry.second->deferredCopy = false;
				entry.second->pendingDirty = SRectangle(0, 0, 0, 0);
				entry.second->pendingRegions.Clear();
				entry.second->pendingPixels = 0;
			}
		}

		void ClearJournal()
		{
			ClearPending();
			journal.Clear();

			for (auto& entry : surfaces)
			{
				entry.second->referenced = false;
				entry.second->dirty = SRectangle(0, 0, 0, 0);
				entry.second->dirtyRegions.Clear();
			}
		}

		void RetireOverwritten(CBitmap* root)
		{
			// Only the last operation's successful full replacement authorizes removal.
			const auto last = journal.operations.size() - 1;
			std::size_t first = last;

			while (first != 0)
			{
				const auto& previous = journal.operations[first - 1];

				if (previous.info.sourceRoot == root || (previous.target == root && !previous.info.retirable))
					break;

				--first;
			}

			const auto before = journal.bytes;
			const auto tail = journal.operations.begin() + last;
			const auto end = std::remove_if(journal.operations.begin() + first, tail, [&](const auto& operation)
			                                {
				                                if (operation.target != root || !operation.info.retirable)
					                                return false;

				                                journal.Count(operation.info, false);
				                                journal.bytes -= operation.baseBytes;

				                                for (const auto& asset : operation.info.assets)
				                                {
					                                auto found = journal.assets.find(asset.owner.get());

					                                if (--found->second.references == 0)
					                                {
						                                journal.bytes -= found->second.data.bytes;
						                                journal.assets.erase(found);
					                                }
				                                }

				                                ++retiredOperations;
				                                retiredCommands += operation.info.commands;
				                                retiredCopyOperations += operation.info.sourceRoot != nullptr;

				                                return true;
			                                });
			journal.operations.erase(end, tail);
			retiredBytes += before - journal.bytes;
		}

		void Replay()
		{
			for (const auto& operation : pending.operations)
			{
				operation();
			}

			for (const auto& operation : journal.operations)
			{
				operation();
			}
		}

		bool PrepareReadbackTexture(SSurface& surface, bool asynchronous)
		{
			auto& staging = asynchronous ? surface.pendingStaging : surface.checkpointStaging;
			const auto kind = asynchronous ? 1u : 0u;

			if (staging != nullptr)
			{
				++stagingReuses[kind];

				return true;
			}

			D3D11_TEXTURE2D_DESC description{ };
			surface.texture->GetDesc(&description);
			description.BindFlags = 0;
			description.Usage = D3D11_USAGE_STAGING;
			description.CPUAccessFlags = D3D11_CPU_ACCESS_READ;

			if (!Check(device->CreateTexture2D(&description, nullptr, &staging), asynchronous ? "async_checkpoint_staging" : "checkpoint_staging"))
				return false;

			++stagingCreates[kind];

			return true;
		}

		SFrameSnapshot FindFrameSnapshot() const
		{
			const auto begin = journal.operations.rbegin(), end = journal.operations.rend();
			const auto capture = std::find_if(begin, end, [](const auto& operation)
			                                  {

				                                  return operation.info.frameCapture;
			                                  });

			if (capture == end || std::any_of(begin, capture, [&](const auto& operation)
			                                  {

				                                  return operation.target == capture->target || operation.target == capture->info.sourceRoot;
			                                  }))
				return { };

			// A later write could have changed the captured version before the checkpoint.
			auto* source = surfaces.at(capture->info.sourceRoot).get();
			auto* target = surfaces.at(capture->target).get();

			if (source->dirty.width != 0 && (!(source->dirty == source->root->GetRectangle()) || source->dirtyRegions.count > 1))
				return { };

			return { source, target };
		}

		bool QueueCheckpoint(bool atPresentation)
		{
			const CFramePhaseScope frameProfile(EFramePhase::ReadbackQueue);
			auto started = SAsyncProfile::Start();
			const bool verify = Verify();
			const auto frame = verify ? SFrameSnapshot{ } : FindFrameSnapshot();
			auto ready = std::move(idleCheckpointQuery);

			if (ready == nullptr)
			{
				D3D11_QUERY_DESC query{ D3D11_QUERY_EVENT, 0 };

				if (!Check(device->CreateQuery(&query, &ready), "async_checkpoint_query"))
					return false;

				++asyncProfile.queriesCreated;
			}
			else
			{
				++asyncProfile.queriesReused;
			}

			for (auto& entry : surfaces)
			{
				auto& surface = *entry.second;
				const auto& area = surface.dirty;

				if (area.width == 0 || area.height == 0 || &surface == frame.target)
					continue;

				// Predict full replacements only at presentation. Keep the entire old
				// journal until the next journal proves this prediction for every root.
				const bool transient = surface.role == ESurfaceRole::MainWorld || surface.role == ESurfaceRole::WorldComposition || surface.role == ESurfaceRole::Hud || surface.role == ESurfaceRole::ZoomDrawing;
				surface.deferredCopy = atPresentation && !verify && transient && area == surface.root->GetRectangle() && journal.ReplacesBeforeRead(surface.root);

				if (!surface.deferredCopy && !PrepareReadbackTexture(surface, true))
					return false;
			}

			Unbind();

			for (auto& entry : surfaces)
			{
				auto& surface = *entry.second;
				const auto bounds = surface.dirty;
				surface.pendingRegions.Clear();
				surface.pendingPixels = 0;

				if (bounds.width != 0 && bounds.height != 0)
				{
					const auto pixels = static_cast<std::uint64_t>(bounds.width) * bounds.height;
					auto& profile = asyncRoots[static_cast<std::size_t>(surface.role)];
					surface.pendingPixels = pixels;

					if (&surface == frame.target || surface.deferredCopy)
					{
						profile.elidedPixels += pixels;

						if (surface.deferredCopy)
							asyncProfile.deferredPixels += pixels;
					}
					else
					{
						if (surface.role == ESurfaceRole::StaticTerrain)
						{
							const auto& dirty = surface.dirtyRegions;
							sparseProfile.coalesced += dirty.coalesced;
							const auto coverage = dirty.Pixels(bounds);
							sparseProfile.denseMerges += dirty.coalesced && coverage == pixels;

							if (coverage < pixels)
							{
								surface.pendingRegions = dirty;
								surface.pendingPixels = coverage;
								++sparseProfile.snapshots;
								sparseProfile.regions += dirty.count;
								sparseProfile.boundsPixels += pixels;
								sparseProfile.stagedPixels += coverage;
							}
						}

						// Use one staging texture. Each region keeps its offset within the bounding box.
						surface.pendingRegions.ForEach(bounds, [&](const SRectangle& area)
						                               {
							                               const D3D11_BOX box{ static_cast<UINT>(area.x), static_cast<UINT>(area.y), 0, static_cast<UINT>(area.x + area.width), static_cast<UINT>(area.y + area.height), 1 };
							                               context->CopySubresourceRegion(surface.pendingStaging.Get(), 0, area.x - bounds.x, area.y - bounds.y, 0, surface.texture.Get(), 0, &box);
						                               });
						asyncProfile.copiedPixels += surface.pendingPixels;
						profile.stagedPixels += surface.pendingPixels;
					}
				}

				surface.pendingDirty = bounds;
				surface.pendingReferenced = surface.referenced;
				surface.dirty = SRectangle(0, 0, 0, 0);
				surface.dirtyRegions.Clear();
				surface.referenced = false;
			}

			context->End(ready.Get());
			pendingReady = std::move(ready);
			pendingFrame = frame;
			std::swap(journal, pending);
			++asyncQueued;
			SAsyncProfile::Mark(started, asyncProfile.queueTicks);

			return true;
		}

		void LogComparison(const char* reason, const SJournal& older, const SJournal& newer, std::size_t roots, std::uint64_t mismatches)
		{
			Logging::Event(Logging::ECategory::Renderer, "bitmap_compare", "revision=38 reason=%s operations=%zu commands=%zu roots=%zu half_size_copies=%zu half_size_narrow_copies=%zu half_size_shared_root_copies=%zu draw_area_commands=%zu draw_area_hud_commands=%zu draw_area_16bit_commands=%zu terrain_commands=%zu darken_commands=%zu tile_fills=%zu hud_sprite_commands=%zu text_commands=%zu hud_shaded_alpha_commands=%zu minimap_copies=%zu minimap_frame_blends=%zu colour_keyed_copies=%zu hud_clears=%zu time_mask_commands=%zu batched_tile_fills=%zu double_byte_normal_commands=%zu batched_bitmap_images=%zu wrapped_copy_groups=%zu mismatched_pixels=%llu; software result retained", reason, newer.operations.size() + older.operations.size(), newer.commands + older.commands, roots, newer.halfSizeCopies + older.halfSizeCopies, newer.narrowHalfSizeCopies + older.narrowHalfSizeCopies, newer.sharedHalfSizeCopies + older.sharedHalfSizeCopies, newer.drawArea.total + older.drawArea.total, newer.drawArea.hud + older.drawArea.hud, newer.drawArea.highColor + older.drawArea.highColor, newer.terrain + older.terrain, newer.darken + older.darken, newer.tileFills + older.tileFills, newer.hudSprites + older.hudSprites, newer.textCommands + older.textCommands, newer.hudShadedAlpha + older.hudShadedAlpha, newer.minimapCopies + older.minimapCopies, newer.minimapFrameBlends + older.minimapFrameBlends, newer.colourKeyedCopies + older.colourKeyedCopies, newer.hudClears + older.hudClears, newer.timeMasks + older.timeMasks, newer.batchedTileFills + older.batchedTileFills, newer.doubleByteNormal + older.doubleByteNormal, newer.batchedBitmapImages + older.batchedBitmapImages, newer.wrappedCopyGroups + older.wrappedCopyGroups, static_cast<unsigned long long>(mismatches));
		}

		void Summary()
		{
			if (!Logging::Enabled(Logging::ECategory::Renderer))
				return;

			const auto now = GetTickCount64();

			if (summaryAt == 0)
				summaryAt = now;

			if (now - summaryAt < 5000)
			{

				return;
			}

			Logging::Event(Logging::ECategory::Renderer, "bitmap_hardware_summary", "revision=38 surfaces=%zu surface_bytes=%zu journal_commands=%zu pending_commands=%zu async_queued=%llu async_published=%llu async_merged=%llu uploads=%llu copies=%llu half_size_copies=%llu tile_fills=%llu hud_sprite_commands=%llu text_commands=%llu hud_shaded_alpha_commands=%llu minimap_copies=%llu minimap_frame_blends=%llu colour_keyed_copies=%llu hud_clears=%llu time_mask_commands=%llu batched_tile_fills=%llu double_byte_normal_commands=%llu batched_bitmap_images=%llu commits=%llu checkpoints=%llu readbacks=%llu uploaded_pixels=%llu readback_pixels=%llu recoveries=%llu", surfaces.size(), surfaceBytes, journal.commands, pending.commands, static_cast<unsigned long long>(asyncQueued), static_cast<unsigned long long>(asyncPublished), static_cast<unsigned long long>(asyncMerged), static_cast<unsigned long long>(uploads), static_cast<unsigned long long>(copies), static_cast<unsigned long long>(halfSizeCopies), static_cast<unsigned long long>(tileFills), static_cast<unsigned long long>(hudSprites), static_cast<unsigned long long>(textCommands), static_cast<unsigned long long>(hudShadedAlpha), static_cast<unsigned long long>(minimapCopies), static_cast<unsigned long long>(minimapFrameBlends), static_cast<unsigned long long>(colourKeyedCopies), static_cast<unsigned long long>(hudClears), static_cast<unsigned long long>(timeMasks), static_cast<unsigned long long>(batchedTileFills), static_cast<unsigned long long>(doubleByteNormal), static_cast<unsigned long long>(batchedBitmapImages), static_cast<unsigned long long>(commits), static_cast<unsigned long long>(checkpoints), static_cast<unsigned long long>(readbacks), static_cast<unsigned long long>(uploadPixels), static_cast<unsigned long long>(readbackPixels), static_cast<unsigned long long>(recoveries));

			Logging::Event(Logging::ECategory::Renderer, "bitmap_shared_image_summary", "revision=38 journal_images=%zu pending_images=%zu shared_image_reuses=%llu journal_bytes=%zu pending_bytes=%zu", journal.assets.size(), pending.assets.size(), static_cast<unsigned long long>(sharedImageReuses), journal.bytes, pending.bytes);
			sharedImageReuses = 0;

			std::size_t stagingBytes = 0, cpuBytes = 0;

			for (const auto& entry : surfaces)
			{
				const auto& surface = *entry.second;
				stagingBytes += (static_cast<std::size_t>(surface.checkpointStaging != nullptr) + static_cast<std::size_t>(surface.pendingStaging != nullptr)) * surface.bytes;
				cpuBytes += surface.checkpointPixels.capacity() * sizeof(UINT);
			}

			Logging::Event(Logging::ECategory::Renderer, "bitmap_readback_summary", "revision=38 sync_staging_creates=%llu async_staging_creates=%llu sync_staging_reuses=%llu async_staging_reuses=%llu cpu_buffer_grows=%llu prepare_ms=%llu copy_submit_ms=%llu map_copy_ms=%llu retained_staging_bytes=%zu retained_cpu_bytes=%zu", static_cast<unsigned long long>(stagingCreates[0]), static_cast<unsigned long long>(stagingCreates[1]), static_cast<unsigned long long>(stagingReuses[0]), static_cast<unsigned long long>(stagingReuses[1]), static_cast<unsigned long long>(cpuBufferGrows), static_cast<unsigned long long>(checkpointPrepareMilliseconds), static_cast<unsigned long long>(checkpointSubmitMilliseconds), static_cast<unsigned long long>(checkpointCollectMilliseconds), stagingBytes, cpuBytes);
			stagingCreates = stagingReuses = { };
			cpuBufferGrows = checkpointPrepareMilliseconds = checkpointSubmitMilliseconds = checkpointCollectMilliseconds = 0;

			Logging::Event(Logging::ECategory::Renderer, "bitmap_retirement_summary", "revision=38 retired_operations=%llu retired_commands=%llu retired_bytes=%llu skipped_baseline_roots=%llu skipped_baseline_pixels=%llu full_copy_replacements=%llu retired_copy_operations=%llu", static_cast<unsigned long long>(retiredOperations), static_cast<unsigned long long>(retiredCommands), static_cast<unsigned long long>(retiredBytes), static_cast<unsigned long long>(skippedBaselineRoots), static_cast<unsigned long long>(skippedBaselinePixels), static_cast<unsigned long long>(fullCopyReplacements), static_cast<unsigned long long>(retiredCopyOperations));
			retiredOperations = retiredCommands = retiredBytes = skippedBaselineRoots = skippedBaselinePixels = 0;
			fullCopyReplacements = retiredCopyOperations = 0;

			LARGE_INTEGER frequency{ };
			const double milliseconds = QueryPerformanceFrequency(&frequency) && frequency.QuadPart > 0 ? 1000.0 / static_cast<double>(frequency.QuadPart) : 0.0;
			const auto& async = asyncProfile;
			Logging::Event(Logging::ECategory::Renderer, "bitmap_async_summary", "revision=38 polls=%llu not_ready=%llu map_retries=%llu queries_created=%llu queries_reused=%llu copied_pixels=%llu deferred_pixels=%llu deferred_waits=%llu poll_ms=%.3f queue_ms=%.3f map_ms=%.3f publish_ms=%.3f release_ms=%.3f", static_cast<unsigned long long>(async.polls), static_cast<unsigned long long>(async.notReady), static_cast<unsigned long long>(async.mapRetries), static_cast<unsigned long long>(async.queriesCreated), static_cast<unsigned long long>(async.queriesReused), static_cast<unsigned long long>(async.copiedPixels), static_cast<unsigned long long>(async.deferredPixels), static_cast<unsigned long long>(async.deferredWaits), static_cast<double>(async.pollTicks) * milliseconds, static_cast<double>(async.queueTicks) * milliseconds, static_cast<double>(async.mapTicks) * milliseconds, static_cast<double>(async.publishTicks) * milliseconds, static_cast<double>(async.releaseTicks) * milliseconds);
			asyncProfile = { };

			const auto& pressure = journalPressure;
			Logging::Event(Logging::ECategory::Renderer, "bitmap_journal_pressure_summary", "revision=38 peak_commands=%zu peak_bytes=%zu command_trips=%llu byte_trips=%llu presentation_queues=%llu mid_frame_queues=%llu drains=%llu completed_drains=%llu blocking_maps=%llu sync_fallbacks=%llu extended_groups=%llu late_copies=%llu late_pixels=%llu drain_ms=%.3f", pressure.peakCommands, pressure.peakBytes, static_cast<unsigned long long>(pressure.commandTrips), static_cast<unsigned long long>(pressure.byteTrips), static_cast<unsigned long long>(pressure.presentationQueues), static_cast<unsigned long long>(pressure.midFrameQueues), static_cast<unsigned long long>(pressure.drains), static_cast<unsigned long long>(pressure.completedDrains), static_cast<unsigned long long>(pressure.blockingMaps), static_cast<unsigned long long>(pressure.syncFallbacks), static_cast<unsigned long long>(pressure.extendedGroups), static_cast<unsigned long long>(pressure.lateCopies), static_cast<unsigned long long>(pressure.latePixels), static_cast<double>(pressure.drainTicks) * milliseconds);
			journalPressure = { };

			static constexpr const char* roles[] = { "other", "main_world", "world_composition", "hud", "hud_scratch", "frame_capture", "static_terrain", "zoom_drawing" };
			static_assert(std::size(roles) == static_cast<std::size_t>(ESurfaceRole::Count));

			for (std::size_t i = 0; i < asyncRoots.size(); ++i)
			{
				const auto& rootProfile = asyncRoots[i];

				if (rootProfile.stagedPixels != 0 || rootProfile.elidedPixels != 0 || rootProfile.skippedPixels != 0 || rootProfile.readbackPixels != 0 || rootProfile.reusedCpuPixels != 0)
					Logging::Event(Logging::ECategory::Renderer, "bitmap_async_root_summary", "revision=38 role=%s staged_pixels=%llu elided_pixels=%llu skipped_pixels=%llu readback_pixels=%llu cpu_reused_pixels=%llu redirected_pixels=%llu copy_ms=%.3f unmap_ms=%.3f", roles[i], static_cast<unsigned long long>(rootProfile.stagedPixels), static_cast<unsigned long long>(rootProfile.elidedPixels), static_cast<unsigned long long>(rootProfile.skippedPixels), static_cast<unsigned long long>(rootProfile.readbackPixels), static_cast<unsigned long long>(rootProfile.reusedCpuPixels), static_cast<unsigned long long>(rootProfile.redirectedPixels), static_cast<double>(rootProfile.copyTicks) * milliseconds, static_cast<double>(rootProfile.unmapTicks) * milliseconds);
			}

			asyncRoots = { };

			const auto& sparse = sparseProfile;
			Logging::Event(Logging::ECategory::Renderer, "bitmap_sparse_readback_summary", "revision=38 snapshots=%llu regions=%llu bounding_pixels=%llu staged_pixels=%llu avoided_pixels=%llu capacity_fallbacks=%llu coalesced_snapshots=%llu published_snapshots=%llu compared_snapshots=%llu", static_cast<unsigned long long>(sparse.snapshots), static_cast<unsigned long long>(sparse.regions), static_cast<unsigned long long>(sparse.boundsPixels), static_cast<unsigned long long>(sparse.stagedPixels), static_cast<unsigned long long>(sparse.boundsPixels - sparse.stagedPixels), static_cast<unsigned long long>(sparse.denseMerges), static_cast<unsigned long long>(sparse.coalesced), static_cast<unsigned long long>(sparse.published), static_cast<unsigned long long>(sparse.verified));
			sparseProfile = { };

			Logging::Event(Logging::ECategory::Renderer, "bitmap_wrapped_copy_summary", "revision=38 groups=%llu regions=%llu zoom_groups=%llu", static_cast<unsigned long long>(wrappedCopyGroups), static_cast<unsigned long long>(wrappedCopyRegions), static_cast<unsigned long long>(zoomCopyGroups));
			wrappedCopyGroups = wrappedCopyRegions = zoomCopyGroups = 0;

			Logging::Event(Logging::ECategory::Renderer, "bitmap_surface_budget_summary", "revision=38 limit_bytes=%zu resident_bytes=%zu peak_resident_bytes=%zu pressure_events=%llu budget_checkpoints=%llu clean_evictions=%llu synced_evictions=%llu oversized_requests=%llu", surfaceLimit, surfaceBytes, peakSurfaceBytes, static_cast<unsigned long long>(budgetPressure), static_cast<unsigned long long>(budgetCheckpoints), static_cast<unsigned long long>(cleanEvictions), static_cast<unsigned long long>(syncedEvictions), static_cast<unsigned long long>(oversizedRequests));
			Logging::Event(Logging::ECategory::Renderer, "bitmap_video_memory_summary", "revision=38 budget_bytes=%llu usage_bytes=%llu adaptive_limit_bytes=%zu", static_cast<unsigned long long>(videoMemory.Budget), static_cast<unsigned long long>(videoMemory.CurrentUsage), adaptiveSurfaceLimit);
			peakSurfaceBytes = surfaceBytes;
			budgetPressure = budgetCheckpoints = cleanEvictions = syncedEvictions = oversizedRequests = 0;

			for (auto& reason : reasons)
			{
				if (reason.count != 0)
					Logging::Event(Logging::ECategory::Renderer, "bitmap_checkpoint_summary", "revision=38 reason=%s checkpoints=%llu collect_ms=%llu max_collect_ms=%llu slow_passes=%llu", reason.name, static_cast<unsigned long long>(reason.count), static_cast<unsigned long long>(reason.collectMilliseconds), static_cast<unsigned long long>(reason.maxCollectMilliseconds), static_cast<unsigned long long>(reason.slowPasses));

				reason.count = reason.collectMilliseconds = reason.maxCollectMilliseconds = reason.slowPasses = 0;
			}

			summaryAt = now;
			uploads = copies = halfSizeCopies = tileFills = hudSprites = textCommands = hudShadedAlpha = minimapCopies = minimapFrameBlends = colourKeyedCopies = hudClears = timeMasks = batchedTileFills = doubleByteNormal = batchedBitmapImages = asyncQueued = asyncPublished = asyncMerged = commits = checkpoints = readbacks = uploadPixels = readbackPixels = recoveries = 0;
		}

		void SampleVideoMemoryBudget()
		{
			const auto now = GetTickCount64();

			if (now < nextVideoMemorySample)
			{

				return;
			}

			nextVideoMemorySample = now + VideoMemorySampleMilliseconds;

			// Sample process address space as well as local video memory. A Win32
			// process can run out of virtual addresses long before VRAM is full.
			constexpr auto maximum = (std::numeric_limits<std::size_t>::max)();
			MEMORYSTATUSEX memory{ };
			memory.dwLength = sizeof(memory);
			std::uint64_t freeBytes = maximum;

			if (GlobalMemoryStatusEx(&memory))
				freeBytes = (std::min<std::uint64_t>)({ freeBytes, memory.ullAvailVirtual, memory.ullAvailPageFile, memory.ullAvailPhys });

			if (videoMemoryAdapter == nullptr || FAILED(videoMemoryAdapter->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &videoMemory)))
				videoMemory = { };

			const auto budget = videoMemory.Budget;
			const auto usage = videoMemory.CurrentUsage;

			if (budget != 0 && usage > budget)
			{
				adaptiveSurfaceLimit = surfaceBytes - static_cast<std::size_t>((std::min<std::uint64_t>)(surfaceBytes, usage - budget));
				availableCacheBytes = 0;
			}
			else
			{
				if (budget != 0)
					freeBytes = (std::min<std::uint64_t>)(freeBytes, budget - usage);

				availableCacheBytes = static_cast<std::size_t>(freeBytes);
				adaptiveSurfaceLimit = surfaceBytes + (std::min)(maximum - surfaceBytes, availableCacheBytes);
			}
		}

		std::uint64_t EvictCleanSurfaces(std::size_t remaining, const CBitmap* keepFirst, const CBitmap* keepSecond)
		{
			std::uint64_t evictions = 0;

			while (surfaceBytes > remaining)
			{
				auto oldest = surfaces.end();

				for (auto it = surfaces.begin(); it != surfaces.end(); ++it)
				{
					const auto& surface = *it->second;

					if (surface.root == keepFirst || surface.root == keepSecond || surface.referenced || surface.pendingReferenced)
						continue;

					if (oldest == surfaces.end() || surface.lastUse < oldest->second->lastUse)
						oldest = it;
				}

				if (oldest == surfaces.end())
					break;

				if (evictions == 0)
					Unbind();

				surfaceBytes -= oldest->second->bytes;
				surfaces.erase(oldest);
				++evictions;
			}

			return evictions;
		}

		bool PrepareBudget(const SBitmapTarget& first, const SBitmapTarget* second, CBitmapRenderer& owner)
		{
			const auto bytes = [](const CBitmap* bitmap)
			{

				return static_cast<std::size_t>(bitmap->GetRectangle().width) * bitmap->GetRectangle().height * 4;
			};
			const auto firstBytes = bytes(first.root);
			const auto secondBytes = second != nullptr && second->root != first.root ? bytes(second->root) : 0;
			// Never evict an operand of the current draw. The driver validates
			// individual texture allocations even when DXGI exposes no budget.
			if (secondBytes > (std::numeric_limits<std::size_t>::max)() - firstBytes)
			{
				++oversizedRequests;
				return false;
			}

			surfaceLimit = (std::max)(firstBytes + secondBytes, adaptiveSurfaceLimit);
			std::size_t extra = surfaces.count(first.root) == 0 ? firstBytes : 0;

			if (secondBytes != 0 && surfaces.count(second->root) == 0)
				extra += secondBytes;

			const auto remaining = surfaceLimit - extra;

			if (surfaceBytes > remaining)
			{
				++budgetPressure;
				const auto* secondRoot = second != nullptr ? second->root : nullptr;
				cleanEvictions += EvictCleanSurfaces(remaining, first.root, secondRoot);

				if (surfaceBytes > remaining)
				{
					++budgetCheckpoints;

					if (!owner.Checkpoint("surface_budget"))
						return false;

					syncedEvictions += EvictCleanSurfaces(remaining, first.root, secondRoot);
				}
			}

			return usable && surfaceBytes <= remaining;
		}

		SSurface* Acquire(SBitmapTarget& target, bool discard = false)
		{
			auto found = surfaces.find(target.root);

			if (found == surfaces.end())
			{
				auto surface = std::make_unique<SSurface>();
				surface->root = target.root;
				surface->pixelBytes = target.pixelBytes;
				surface->role = GetRole(target.root);
				const auto& bounds = target.root->GetRectangle();
				surface->bytes = static_cast<std::size_t>(bounds.width) * bounds.height * 4;
				D3D11_TEXTURE2D_DESC description{ };
				description.Width = bounds.width;
				description.Height = bounds.height;
				description.MipLevels = description.ArraySize = description.SampleDesc.Count = 1;
				description.Format = DXGI_FORMAT_R32_UINT;
				description.BindFlags = D3D11_BIND_UNORDERED_ACCESS | D3D11_BIND_SHADER_RESOURCE;

				if (!Check(device->CreateTexture2D(&description, nullptr, &surface->texture), "surface") || !Check(device->CreateUnorderedAccessView(surface->texture.Get(), nullptr, &surface->output), "surface_uav") || !Check(device->CreateShaderResourceView(surface->texture.Get(), nullptr, &surface->image), "surface_srv"))
					return nullptr;

				found = surfaces.emplace(target.root, std::move(surface)).first;
				surfaceBytes += found->second->bytes;
				peakSurfaceBytes = (std::max)(peakSurfaceBytes, surfaceBytes);
			}

			auto& surface = *found->second;
			surface.lastUse = ++surfaceUse;

			if (!surface.valid && !discard)
			{
				Unbind();
				const auto* pixels = target.root->GetUnclippedPixelPtr(0, 0);
				const auto width = static_cast<UINT>(target.root->GetRectangle().width);

				if (surface.pixelBytes == 4)
				{
					context->UpdateSubresource(surface.texture.Get(), 0, nullptr, pixels, width * 4u, 0);
				}
				else
				{
					// R32_UINT is shared by all depths. Preserve narrower pixel values without conversion.
					std::vector<UINT> expanded(surface.bytes / sizeof(UINT));

					if (surface.pixelBytes == 1)
					{
						std::copy_n(static_cast<const std::uint8_t*>(pixels), expanded.size(), expanded.data());
					}
					else
					{
						std::copy_n(static_cast<const std::uint16_t*>(pixels), expanded.size(), expanded.data());
					}

					context->UpdateSubresource(surface.texture.Get(), 0, nullptr, expanded.data(), width * 4u, 0);
				}

				surface.valid = true;
				++uploads;
				uploadPixels += surface.bytes / 4;
			}

			target.texture = surface.texture.Get();
			target.output = surface.output.Get();
			target.image = surface.image.Get();

			return &surface;
		}
	};

	CBitmapRenderer::CBitmapRenderer(ID3D11Device* device, ID3D11DeviceContext* context) : mState(std::make_unique<SState>())
	{
		mState->device = device;
		mState->context = context;

		if (device->GetFeatureLevel() >= D3D_FEATURE_LEVEL_11_0)
		{
			ComPtr<IDXGIDevice> dxgiDevice;
			ComPtr<IDXGIAdapter> adapter;

			if (SUCCEEDED(mState->device.As(&dxgiDevice)) && SUCCEEDED(dxgiDevice->GetAdapter(&adapter)))
			{
				adapter.As(&mState->videoMemoryAdapter);
				DXGI_ADAPTER_DESC description{ };

				if (SUCCEEDED(adapter->GetDesc(&description)))
				{
					// D3D11 resource-size formula, independent of the total residency budget.
					constexpr std::uint64_t maximum = D3D11_REQ_RESOURCE_SIZE_IN_MEGABYTES_EXPRESSION_C_TERM * 1024ull * 1024ull;
					mState->bufferBytes = static_cast<UINT>((std::clamp<std::uint64_t>)(description.DedicatedVideoMemory / 4, mState->bufferBytes, maximum));
				}
			}

			mState->SampleVideoMemoryBudget();
			mState->InitializeHalfSize();
			mState->InitializeTile();
			mState->InitializeHudComposite();
		}
	}

	CBitmapRenderer::~CBitmapRenderer() = default;

	bool CBitmapRenderer::IsUsable() const
	{

		return mState->usable;
	}

	unsigned CBitmapRenderer::BufferElements(unsigned stride) const
	{

		return (std::min)(1u << D3D11_REQ_BUFFER_RESOURCE_TEXEL_COUNT_2_TO_EXP, mState->bufferBytes / stride);
	}

	std::size_t CBitmapRenderer::AvailableCacheBytes() const
	{

		return mState->availableCacheBytes;
	}

	bool CBitmapRenderer::ResolveDrawTarget(const CBitmap* bitmap, SBitmapTarget& target) const
	{

		return Resolve(bitmap, target, true, true) && target.pixelBytes >= 2;
	}

	bool CBitmapRenderer::CanSnapshotTile(const CBitmap* source, const CBitmap* destination) const
	{
		SBitmapTarget from, to;

		return mState->usable && Resolve(source, from, true, true) && Resolve(destination, to, false, true) && (from.pixelBytes == 1 || from.pixelBytes == 4) && !Tracks(source) && !StorageOverlaps(from, to);
	}

	bool CBitmapRenderer::Tracks(const CBitmap* bitmap) const
	{

		return mState->surfaces.count(Root(bitmap)) != 0;
	}

	bool CBitmapRenderer::CanSnapshotImage(const CBitmap* source, const CBitmap* destination, EBitmapImageMode mode) const
	{
		SBitmapTarget from, to;
		const bool keyed = mode == EBitmapImageMode::ColourKeyed;

		return mState->usable && Resolve(source, from, keyed) && Resolve(destination, to, false, true) && from.pixelBytes == (keyed ? 1u : 4u) && !Tracks(source) && !StorageOverlaps(from, to);
	}

	void CBitmapRenderer::BeginPass()
	{
		mState->fieldWait = 0;
		mState->SampleVideoMemoryBudget();
	}

	void CBitmapRenderer::Recover(const char* reason)
	{
		mState->Unbind();
		mState->Replay();
		mState->ClearJournal();

		for (auto& entry : mState->surfaces)
		{
			entry.second->valid = false;
		}

		mState->usable = false;
		++mState->recoveries;
		Logging::Event(Logging::ECategory::Renderer, "bitmap_software_recovery", "revision=38 reason=%s; original software journal replayed", reason);
	}

	bool CBitmapRenderer::Prepare(CBitmap* bitmap, SBitmapTarget& target, bool allowSpecialTarget)
	{
		if (!mState->usable || !Resolve(bitmap, target, allowSpecialTarget, allowSpecialTarget) || !mState->PrepareBudget(target, nullptr, *this))
			return false;

		if (mState->Acquire(target) == nullptr)
		{
			Recover("surface_creation");
			return false;
		}

		return true;
	}

	bool CBitmapRenderer::Commit(const SBitmapTarget& target, const SRectangle& dirty, std::function<void()> replay, const SReplayInfo& info)
	{
		const auto baseBytes = (std::max)(info.commands * 128u, sizeof(SState::SReplayOperation)) + info.extraBytes + info.assets.size() * sizeof(SReplayAsset);
		SState::SReplayOperation operation{ std::move(replay), target.root, info, baseBytes };
		auto bytes = baseBytes;

		// Let the replacement retire old writes before checking publication and journal limits.
		const bool retire = info.replacesTarget && !Verify();

		if (!mState->usable || (!retire && !MaintainJournal(info.commands, bytes, &info.assets)))
			return false;

		auto& journal = mState->journal;
		std::uint64_t sharedReuses = 0;

		// Maintenance can rotate or clear the journal. Account against the resulting group.
		// Insert assets before the callback: allocation failure must leave this draw unrecorded.

		for (const auto& asset : info.assets)
		{
			if (journal.assets.try_emplace(asset.owner.get(), SState::SJournalAsset{ asset, 0 }).second)
			{
				bytes += asset.bytes;
			}
			else
			{
				++sharedReuses;
			}
		}

		journal.operations.push_back(std::move(operation));

		for (const auto& asset : info.assets)
		{
			++journal.assets.at(asset.owner.get()).references;
		}

		mState->sharedImageReuses += sharedReuses;
		journal.Count(info, true);
		journal.bytes += bytes;
		mState->hudSprites += info.hudSprites;
		mState->textCommands += info.textCommands;
		mState->hudShadedAlpha += info.hudShadedAlpha;
		mState->timeMasks += info.timeMasks;
		mState->batchedTileFills += info.batchedTileFills;
		mState->doubleByteNormal += info.doubleByteNormal;
		mState->batchedBitmapImages += info.batchedBitmapImages;
		mState->minimapCopies += info.minimapCopies;
		mState->minimapFrameBlends += info.minimapFrameBlends;
		mState->colourKeyedCopies += info.colourKeyedCopies;
		auto& surface = *mState->surfaces.at(target.root);
		surface.AddDirty(SRectangle(target.view.x + dirty.x, target.view.y + dirty.y, dirty.width, dirty.height));
		surface.referenced = true;

		if (retire)
			mState->RetireOverwritten(target.root);

		++mState->commits;

		return true;
	}

	bool CBitmapRenderer::Copy(const CBitmap* source, CBitmap* destination, int x, int y, bool halfSize)
	{
		SBitmapTarget from, to;

		if (!mState->usable || !Resolve(source, from, halfSize) || !Resolve(destination, to, halfSize, !halfSize))
			return false;

		const bool sharedRoot = from.root == to.root;

		if (sharedRoot && !halfSize)
			return false;

		if (!sharedRoot && StorageOverlaps(from, to))
			return false;

		if (!halfSize && (x >= to.view.width || y >= to.view.height || x <= -from.view.width || y <= -from.view.height))
			return true;

		const SRectangle bounds(0, 0, to.view.width, to.view.height);
		auto area = bounds;

		if (halfSize)
		{
			if (mState->halfSizeShader == nullptr || x != 0 || y != 0)
				return false;

			// The optimized entry calls the general CPU routine when the fast path cannot run.
			area = SRectangle(0, 0, from.view.width / 2, from.view.height / 2);

			if (from.pixelBytes != to.pixelBytes || area.width == 0 || area.height == 0 || !area.IsInside(bounds))
				return true;
		}
		else
		{
			area = SRectangle(x, y, from.view.width, from.view.height);

			if (!area.IsTouching(bounds))
				return true;

			area.CutInside(bounds);
		}

		if (!mState->PrepareBudget(from, &to, *this))
			return false;

		if (sharedRoot && !mState->PrepareHalfSizeSnapshot(from.view))
			return false;

		// Windows 0040CB4C and 0040D1F8/0040D3F8 write complete 32-bit pixels without reading the destination.
		const bool retirable = !sharedRoot && from.pixelBytes == 4 && to.pixelBytes == 4;
		const auto& rootBounds = to.root->GetRectangle();
		const bool replacesTarget = retirable && to.view.x == 0 && to.view.y == 0 && area.x == 0 && area.y == 0 && area.width == rootBounds.width && area.height == rootBounds.height;
		auto* src = mState->Acquire(from);
		auto* dst = mState->Acquire(to, replacesTarget);

		if (src == nullptr || dst == nullptr)
		{
			Recover("copy_surface");
			return false;
		}

		const auto sourceArea = halfSize ? from.view : SRectangle(from.view.x + area.x - x, from.view.y + area.y - y, area.width, area.height);
		const auto destinationArea = halfSize ? to.view : SRectangle(to.view.x + area.x, to.view.y + area.y, area.width, area.height);
		auto replay = [sourceRoot = from.root, destinationRoot = to.root, sourceArea, destinationArea, halfSize]()
		{
			CBitmap input(sourceRoot, sourceArea), output(destinationRoot, destinationArea);

			if (halfSize)
			{
				input.CopyIntoBitmap_HalfSize_Optimized(&output);
			}
			else
			{
				input.CopyIntoBitmap(&output, 0, 0);
			}
		};

		SReplayInfo info;
		info.sourceRoot = from.root;
		info.retirable = retirable;
		info.replacesTarget = replacesTarget;
		info.halfSizeCopies = halfSize;
		info.narrowHalfSizeCopies = halfSize && from.pixelBytes != 4;
		info.sharedHalfSizeCopies = halfSize && sharedRoot;
		info.frameCapture = !halfSize && replacesTarget && src->role == SState::ESurfaceRole::WorldComposition && dst->role == SState::ESurfaceRole::FrameCapture && sourceArea == from.root->GetRectangle();

		if (!Commit(to, area, std::move(replay), info))
			return false;

		src->referenced = true;
		mState->Unbind();

		if (halfSize)
		{
			// Windows 0040D4AD..0040D4E2 uses pair stores only in the aligned 16-bit loop.
			const bool packedPairs = from.pixelBytes == 2 && from.view.width == to.view.width * 2 && from.view.height == to.view.height * 2 && (from.view.width & 63) == 0;
			mState->DispatchHalfSize(from, to, area, packedPairs);
			++mState->halfSizeCopies;
		}
		else
		{
			const D3D11_BOX box{ static_cast<UINT>(sourceArea.x), static_cast<UINT>(sourceArea.y), 0, static_cast<UINT>(sourceArea.x + sourceArea.width), static_cast<UINT>(sourceArea.y + sourceArea.height), 1 };
			mState->context->CopySubresourceRegion(dst->texture.Get(), 0, destinationArea.x, destinationArea.y, 0, src->texture.Get(), 0, &box);
			++mState->copies;
		}

		dst->valid = true;
		mState->fullCopyReplacements += replacesTarget;
		CheckpointIfFull();
		mState->Summary();

		return true;
	}

	bool CBitmapRenderer::CopyWrapped(const CBitmap* source, CBitmap* destination, const SRectangle& window, bool zoomDrawing)
	{
		SBitmapTarget from, to;

		if (!mState->usable || source == destination || !Resolve(source, from) || !Resolve(destination, to) || from.root != source || to.root != destination || !(from.view == to.view) || from.view.width != window.width || from.view.height != window.height || window.x < 0 || window.y < 0 || window.x >= window.width || window.y >= window.height || StorageOverlaps(from, to))
			return false;

		if (!mState->PrepareBudget(from, &to, *this))
			return false;

		auto* src = mState->Acquire(from);
		auto* dst = mState->Acquire(to, true);

		if (src == nullptr || dst == nullptr)
		{
			Recover("wrapped_copy_surface");
			return false;
		}

		struct SRegion
		{
			SRectangle source;
			int x, y;
		};

		// Windows 0048168C copies bottom-right, bottom-left, top-right and top-left in this order.
		const int right = window.width - window.x;
		const int bottom = window.height - window.y;
		const SRegion regions[] = { { { window.x, window.y, right, bottom }, 0, 0 }, { { 0, window.y, window.x, bottom }, right, 0 }, { { window.x, 0, right, window.y }, 0, bottom }, { { 0, 0, window.x, window.y }, right, bottom } };
		auto replay = [sourceRoot = from.root, destinationRoot = to.root, regions]()
		{
			for (const auto& region : regions)
			{
				if (region.source.width == 0 || region.source.height == 0)
					continue;

				CBitmap input(sourceRoot, region.source);
				input.CopyIntoBitmap(destinationRoot, region.x, region.y);
			}
		};

		SReplayInfo info;
		info.commands = (1u + (window.x != 0)) * (1u + (window.y != 0));
		info.extraBytes = sizeof(regions);
		info.sourceRoot = from.root;
		info.retirable = true;
		info.replacesTarget = true;
		info.wrappedCopyGroups = 1;

		if (!Commit(to, to.view, std::move(replay), info))
			return false;

		src->referenced = true;
		src->role = SState::ESurfaceRole::StaticTerrain;

		if (zoomDrawing)
			dst->role = SState::ESurfaceRole::ZoomDrawing;

		mState->Unbind();

		for (const auto& region : regions)
		{
			const auto& area = region.source;

			if (area.width == 0 || area.height == 0)
				continue;

			const D3D11_BOX box{ static_cast<UINT>(area.x), static_cast<UINT>(area.y), 0, static_cast<UINT>(area.x + area.width), static_cast<UINT>(area.y + area.height), 1 };
			mState->context->CopySubresourceRegion(dst->texture.Get(), 0, region.x, region.y, 0, src->texture.Get(), 0, &box);
		}

		dst->valid = true;
		mState->copies += info.commands;
		++mState->fullCopyReplacements;
		++mState->wrappedCopyGroups;
		mState->wrappedCopyRegions += info.commands;
		mState->zoomCopyGroups += zoomDrawing;
		CheckpointIfFull();
		mState->Summary();

		return true;
	}

	bool CBitmapRenderer::Tile(const CBitmap* source, CBitmap* destination, int x, int y)
	{
		SBitmapTarget from, to;

		if (!mState->usable || mState->tileShader == nullptr || !Resolve(source, from, true, true) || !Resolve(destination, to, true, true))
			return false;

		const bool indexed = from.pixelBytes == 1 && to.pixelBytes != 1;

		// Aliased tiles can read earlier writes. The legacy 16/32-bit conversions ignore the placement.

		if ((!indexed && from.pixelBytes != to.pixelBytes) || StorageOverlaps(from, to))
			return false;

		if (x >= to.view.width || y >= to.view.height)
			return true;

		// Skip fully clipped repetitions without overflowing the signed placement.
		if (x < 0)
			x %= from.view.width;

		if (y < 0)
			y %= from.view.height;

		// Windows 0040CABB repeats full tiles from (x, y), then CopyIntoBitmap clips each tile.
		const int left = (std::max)(x, 0), top = (std::max)(y, 0);
		const SRectangle area(left, top, to.view.width - left, to.view.height - top);
		STileRegion region{ static_cast<UINT>(from.view.x), static_cast<UINT>(from.view.y), static_cast<UINT>(to.view.x + left), static_cast<UINT>(to.view.y + top), static_cast<UINT>(from.view.width), static_cast<UINT>(from.view.height), static_cast<UINT>(area.width), static_cast<UINT>(area.height), static_cast<UINT>((left - x) % from.view.width), static_cast<UINT>((top - y) % from.view.height), indexed, 0, { } };
		std::shared_ptr<CPalette> palette;
		SReplayInfo info;
		info.sourceRoot = from.root;

		if (indexed)
		{
			palette = std::make_shared<CPalette>();

			const bool captured = to.pixelBytes == 2 ? CaptureTilePalette(source->GetHighColorTablePtr(), const_cast<std::uint16_t*>(Palette_GetHighColorTablePtr(palette.get())), region)
			                                         : CaptureTilePalette(source->GetTrueColorTablePtr(), const_cast<UINT*>(Palette_GetTrueColorTablePtr(palette.get())), region);

			if (!captured)
				return false;

			info.extraBytes = sizeof(CPalette) + region.palette.size() * to.pixelBytes;
		}

		if (!mState->PrepareBudget(from, &to, *this))
			return false;

		auto* src = mState->Acquire(from);

		if (src == nullptr || mState->Acquire(to) == nullptr)
		{
			Recover("tile_surface");

			return false;
		}

		auto replay = [from, to, x, y, palette = std::move(palette)]()
		{
			CBitmap input(from.root, from.view), output(to.root, to.view);
			input.SetPalettePtr(palette.get());
			output.FillWithBitmap(&input, x, y);
		};

		if (!Commit(to, area, std::move(replay), info))
			return false;

		src->referenced = true;
		mState->Unbind();
		auto* context = mState->context.Get();
		auto* constants = mState->tileConstants.Get();
		context->UpdateSubresource(constants, 0, nullptr, &region, 0, 0);
		context->CSSetShader(mState->tileShader.Get(), nullptr, 0);
		context->CSSetConstantBuffers(0, 1, &constants);
		context->CSSetShaderResources(0, 1, &from.image);
		context->CSSetUnorderedAccessViews(0, 1, &to.output, nullptr);
		context->Dispatch((region.width + 7) / 8, (region.height + 7) / 8, 1);
		mState->Unbind();
		constants = nullptr;
		context->CSSetConstantBuffers(0, 1, &constants);
		context->CSSetShader(nullptr, nullptr, 0);
		++mState->tileFills;
		++mState->journal.tileFills;
		CheckpointIfFull();
		mState->Summary();

		return true;
	}

	bool CBitmapRenderer::DrawBitmapImage(const CBitmap* source, CBitmap* destination, int x, int y, EBitmapImageMode mode, std::uint8_t colourKey)
	{
		const bool composite = mode == EBitmapImageMode::Composite;
		const bool keyed = mode == EBitmapImageMode::ColourKeyed;
		const bool needsShader = composite || keyed;
		SBitmapTarget from, to;

		// Snapshot CPU-owned pixels. A resident source may have newer pixels on the GPU.

		if (!mState->usable || (needsShader && mState->hudCompositeShader == nullptr) || !Resolve(source, from, keyed) || (keyed && from.pixelBytes != 1) || Tracks(source) || !Resolve(destination, to, keyed, true) || StorageOverlaps(from, to))
			return false;

		const SRectangle bounds(0, 0, to.view.width, to.view.height);
		SRectangle area(x, y, from.view.width, from.view.height);

		if (!area.IsTouching(bounds))
			return true;

		area.CutInside(bounds);
		const auto pixelCount = static_cast<std::size_t>(area.width) * area.height;
		const auto byteCount = pixelCount * sizeof(UINT);

		SHudCompositeRegion region{ static_cast<UINT>(to.view.x + area.x), static_cast<UINT>(to.view.y + area.y), static_cast<UINT>(area.width), static_cast<UINT>(area.height), keyed ? static_cast<UINT>(colourKey) : 256u, { }, { } };

		if (keyed)
		{
			if (to.pixelBytes == 1)
			{
				for (UINT index = 0; index < region.palette.size(); ++index)
				{
					region.palette[index] = index;
				}
			}
			else if (to.pixelBytes == 2)
			{
				const auto* table = source->GetHighColorTablePtr();

				if (table == nullptr)
					return false;

				std::copy_n(table, region.palette.size(), region.palette.data());
			}
			else
			{
				const auto* table = source->GetTrueColorTablePtr();

				if (table == nullptr)
					return false;

				std::copy_n(table, region.palette.size(), region.palette.data());
			}
		}

		if (needsShader && !mState->PrepareHudCompositeSource(area.width, area.height))
			return false;

		if (!mState->PrepareBudget(to, nullptr, *this) || mState->Acquire(to) == nullptr)
			return false;

		const auto pixels = std::make_shared<std::vector<UINT>>(pixelCount);
		const int sourceX = area.x - x, sourceY = area.y - y;
		const auto rowBytes = static_cast<UINT>(area.width * sizeof(UINT));

		for (int row = 0; row < area.height; ++row)
		{
			auto* output = pixels->data() + static_cast<std::size_t>(row) * area.width;
			const auto* input = source->GetUnclippedPixelPtr(sourceX, sourceY + row);

			if (keyed)
			{
				std::copy_n(static_cast<const std::uint8_t*>(input), area.width, output);
			}
			else
			{
				std::memcpy(output, input, rowBytes);
			}
		}

		auto replay = [root = to.root, pixelBytes = to.pixelBytes, region, pixels, rowBytes, composite, keyed]()
		{
			for (UINT row = 0; row < region.height; ++row)
			{
				const auto* input = pixels->data() + static_cast<std::size_t>(row) * region.width;
				auto* output = static_cast<std::byte*>(root->GetUnclippedPixelPtr(region.x, region.y + row));

				if (composite)
				{
					for (UINT column = 0; column < region.width; ++column)
					{
						NXSys2DApp::CompositeHudPixel(reinterpret_cast<UINT*>(output)[column], input[column]);
					}
				}
				else if (keyed)
				{
					for (UINT column = 0; column < region.width; ++column)
					{
						const auto index = input[column];

						if (index != region.colourKey)
							std::memcpy(output + column * pixelBytes, &region.palette[index], pixelBytes);
					}
				}
				else
				{
					std::memcpy(output, input, rowBytes);
				}
			}
		};
		SReplayInfo info;
		info.extraBytes = byteCount + sizeof(region);

		if (!Commit(to, area, std::move(replay), info))
			return false;

		mState->Unbind();

		if (needsShader)
		{
			mState->DispatchHudComposite(to, region, pixels->data());

			if (composite)
			{
				++mState->minimapFrameBlends;
				++mState->journal.minimapFrameBlends;
			}
			else
			{
				++mState->colourKeyedCopies;
				++mState->journal.colourKeyedCopies;
			}
		}
		else
		{
			const D3D11_BOX box{ region.x, region.y, 0, region.x + region.width, region.y + region.height, 1 };
			mState->context->UpdateSubresource(to.texture, 0, &box, pixels->data(), rowBytes, 0);

			if (mode == EBitmapImageMode::MinimapCopy)
			{
				++mState->minimapCopies;
				++mState->journal.minimapCopies;
			}
			else
			{
				++mState->copies;
			}
		}

		CheckpointIfFull();
		mState->Summary();

		return true;
	}

	bool CBitmapRenderer::ClearHud(CBitmap* bitmap, UINT colour)
	{
		SBitmapTarget target;

		if (!mState->usable || mState->device->GetFeatureLevel() < D3D_FEATURE_LEVEL_11_0 || !Resolve(bitmap, target, false, true) || target.root != bitmap || !mState->PrepareBudget(target, nullptr, *this))
			return false;

		auto* surface = mState->Acquire(target, true);
		SReplayInfo info;
		info.hudClears = 1;
		info.retirable = true;
		info.replacesTarget = true;

		if (surface == nullptr || !Commit(target, target.view, [bitmap, colour]()
		                                  {
			                                  bitmap->Fill(colour);
		                                  },
		                                  info))
			return false;

		mState->Unbind();
		const UINT values[4] = { colour, 0, 0, 0 };
		mState->context->ClearUnorderedAccessViewUint(target.output, values);
		++mState->hudClears;
		surface->valid = true;
		CheckpointIfFull();
		mState->Summary();

		return true;
	}

	bool CBitmapRenderer::CheckpointIfFull()
	{

		return (mState->journal.commands <= JournalLimit && mState->journal.bytes <= JournalByteLimit) || MaintainJournal(0, 0);
	}

	bool CBitmapRenderer::MaintainJournal(std::size_t commands, std::size_t bytes, const std::vector<SReplayAsset>* assets, bool atPresentation)
	{
		const auto& journal = mState->journal;

		if (assets != nullptr)
		{
			for (const auto& asset : *assets)
			{
				if (journal.assets.count(asset.owner.get()) == 0)
					bytes += asset.bytes;
			}
		}

		const auto totalCommands = journal.commands + commands;
		const auto totalBytes = journal.bytes + bytes;

		if (journal.operations.empty() || (!atPresentation && totalCommands <= JournalLimit && totalBytes <= JournalByteLimit))
			return true;

		const bool verify = Verify();
		const bool asyncNormal = mState->asyncAvailable && !verify;
		const bool commandPressure = totalCommands > JournalBackpressure;
		const bool bytePressure = totalBytes > JournalByteBackpressure;
		// In normal rendering leave room to finish the current frame. The byte
		// ceiling stays in force even for a single unusually expensive submission.
		const bool overHardLimit = bytePressure || (asyncNormal ? totalCommands > PresentationCommandLimit : commandPressure);

		if (asyncNormal && !overHardLimit)
		{
			// Use the completed frame so the next frame can overwrite transient surfaces before publication.

			if (!atPresentation)
				return true;

			if (totalCommands <= CoalescedJournalLimit && totalBytes <= CoalescedJournalByteLimit)
				return FinishPendingCheckpoint(false, true);
		}
		else if (totalCommands <= JournalLimit && totalBytes <= JournalByteLimit)
		{
			return true;
		}

		auto& pressure = mState->journalPressure;
		pressure.peakCommands = (std::max)(pressure.peakCommands, totalCommands);
		pressure.peakBytes = (std::max)(pressure.peakBytes, totalBytes);
		pressure.commandTrips += commandPressure;
		pressure.extendedGroups += commandPressure && !overHardLimit;
		pressure.byteTrips += bytePressure;
		// Under hard pressure, collect the copies already in flight before queuing the newer group.
		const bool drain = asyncNormal && overHardLimit && mState->pendingReady != nullptr;
		auto started = drain ? SState::SAsyncProfile::Start() : 0;
		const bool finished = FinishPendingCheckpoint(drain, atPresentation);

		if (drain)
		{
			++pressure.drains;
			pressure.completedDrains += finished && mState->pendingReady == nullptr;
			SState::SAsyncProfile::Mark(started, pressure.drainTicks);
		}

		if (!finished)
			return false;

		if (mState->pendingReady == nullptr && mState->asyncAvailable)
		{
			if (mState->QueueCheckpoint(atPresentation))
			{
				pressure.presentationQueues += atPresentation;
				pressure.midFrameQueues += !atPresentation;
				return true;
			}

			mState->asyncAvailable = false;
		}

		// Only one snapshot may be pending. Bound the newer replay data while it runs.

		if (!mState->asyncAvailable || overHardLimit)
		{
			++pressure.syncFallbacks;
			return Checkpoint("journal_backpressure");
		}

		return true;
	}

	bool CBitmapRenderer::FinishPendingCheckpoint(bool waitForStaging, bool atPresentation)
	{
		if (mState->pendingReady == nullptr)
			return true;

		const CFramePhaseScope frameProfile(EFramePhase::Readback);
		auto& profile = mState->asyncProfile;
		auto started = SState::SAsyncProfile::Start();
		++profile.polls;
		const auto ready = mState->context->GetData(mState->pendingReady.Get(), nullptr, 0, D3D11_ASYNC_GETDATA_DONOTFLUSH);
		SState::SAsyncProfile::Mark(started, profile.pollTicks);

		if (ready == S_FALSE)
		{
			++profile.notReady;

			if (!waitForStaging)
				return true;
		}

		if (!mState->Check(ready, "async_checkpoint_ready"))
		{
			Recover("async_checkpoint_ready");
			return false;
		}

		auto& maps = mState->asyncMaps;
		maps.clear();
		const bool verify = Verify();
		const auto frame = mState->pendingFrame;

		// If Verify was enabled after queuing, the synchronous merge compares both textures.

		if (verify && frame.target != nullptr)
			return true;

		const bool skipFrame = frame.target != nullptr && mState->journal.ReplacesBeforeRead(frame.target->root);

		// A zoom switch can leave a predicted replacement unused indefinitely.
		// An untouched texture still contains the exact pending version. Stage it
		// after the old event completes, before any map or CPU publication.

		if (atPresentation && !waitForStaging && !verify && ready == S_OK && mState->journal.commands >= JournalLimit)
		{
			bool submitted = false;

			for (auto& entry : mState->surfaces)
			{
				auto& surface = *entry.second;

				if (!surface.deferredCopy || surface.dirty.width != 0 || !surface.valid || !(surface.pendingDirty == surface.root->GetRectangle()))
					continue;

				if (!mState->PrepareReadbackTexture(surface, true))
					continue;

				if (!submitted)
					mState->Unbind();

				mState->context->CopyResource(surface.pendingStaging.Get(), surface.texture.Get());
				submitted = true;
				surface.deferredCopy = false;
				++mState->journalPressure.lateCopies;
				mState->journalPressure.latePixels += surface.pendingPixels;
				profile.copiedPixels += surface.pendingPixels;
				mState->asyncRoots[static_cast<std::size_t>(surface.role)].stagedPixels += surface.pendingPixels;
			}

			if (submitted)
			{
				mState->context->End(mState->pendingReady.Get());
				return true;
			}
		}

		// No Map or partial publication until every unstaged baseline is obsolete.
		// A CPU access, Verify or hard pressure can still merge both journals in Checkpoint.

		for (const auto& entry : mState->surfaces)
		{
			const auto& surface = *entry.second;

			if (surface.deferredCopy && (verify || (&surface == frame.source && !skipFrame) || !mState->journal.ReplacesBeforeRead(surface.root)))
			{
				++profile.deferredWaits;
				return true;
			}
		}

		bool redirectFrame = false;
		std::uint64_t skippedRoots = 0, skippedPixels = 0;
		std::array<std::uint64_t, static_cast<std::size_t>(SState::ESurfaceRole::Count)> skippedByRole{ };

		try
		{
			maps.reserve(mState->surfaces.size());
		}
		catch (const std::bad_alloc&)
		{
			Recover("async_checkpoint_memory");
			return false;
		}

		const UINT mapFlags = waitForStaging ? 0u : static_cast<UINT>(D3D11_MAP_FLAG_DO_NOT_WAIT);

		for (auto& entry : mState->surfaces)
		{
			auto& surface = *entry.second;

			if (surface.pendingDirty.width == 0 || surface.pendingDirty.height == 0)
				continue;

			// The oldest retained use must replace the full root before any read of its old data.
			const bool skip = !verify && (&surface == frame.target ? skipFrame : mState->journal.ReplacesBeforeRead(surface.root));

			if (skip)
			{
				++skippedRoots;
				skippedPixels += surface.pendingPixels;
				skippedByRole[static_cast<std::size_t>(surface.role)] += surface.pendingPixels;
			}

			// If only the frame needs these pixels, publish the full source snapshot straight into it.
			const bool redirect = skip && &surface == frame.source && !skipFrame;

			if (&surface == frame.target || (skip && !redirect))
				continue;

			D3D11_MAPPED_SUBRESOURCE data{ };
			mState->journalPressure.blockingMaps += waitForStaging;
			const auto mapped = mState->context->Map(surface.pendingStaging.Get(), 0, D3D11_MAP_READ, mapFlags, &data);

			if (FAILED(mapped))
			{
				for (const auto& map : maps)
				{
					mState->context->Unmap(map.surface->pendingStaging.Get(), 0);
				}

				maps.clear();
				SState::SAsyncProfile::Mark(started, profile.mapTicks);

				if (mapped == DXGI_ERROR_WAS_STILL_DRAWING)
				{
					++profile.mapRetries;

					return true;
				}

				mState->Check(mapped, "async_checkpoint_map");
				Recover("async_checkpoint_map");
				return false;
			}

			maps.push_back({ &surface, redirect ? frame.target : &surface, data });
			redirectFrame |= redirect;
		}

		SState::SAsyncProfile::Mark(started, profile.mapTicks);

		// The older CPU baseline changes only after every map is available.

		if (verify)
		{
			for (const auto& operation : mState->pending.operations)
			{
				operation();
			}
		}

		std::uint64_t mismatches = 0;

		for (const auto& map : maps)
		{
			auto& surface = *map.surface;
			auto& target = *map.destination;
			const auto& bounds = surface.pendingDirty;
			auto& rootProfile = mState->asyncRoots[static_cast<std::size_t>(target.role)];
			auto copyStarted = started != 0 ? SState::SAsyncProfile::Start() : 0;
			const auto pitch = static_cast<std::size_t>(target.root->GetRectangle().width) * target.pixelBytes;

			surface.pendingRegions.ForEach(bounds, [&](const SRectangle& area)
			                               {
				                               auto* destination = target.root->GetUnclippedPixelPtr(area.x, area.y);
				                               auto data = map.data;
				                               data.pData = static_cast<std::byte*>(data.pData) + static_cast<std::size_t>(area.y - bounds.y) * data.RowPitch + static_cast<std::size_t>(area.x - bounds.x) * sizeof(UINT);

				                               switch (target.pixelBytes)
				                               {
					                               case 1:
						                               mismatches += PublishMappedArea<std::uint8_t>(destination, pitch, data, area, verify);
						                               break;
					                               case 2:
						                               mismatches += PublishMappedArea<std::uint16_t>(destination, pitch, data, area, verify);
						                               break;
					                               case 4:
						                               mismatches += PublishMappedArea<UINT>(destination, pitch, data, area, verify);
						                               break;
				                               }
			                               });

			SState::SAsyncProfile::Mark(copyStarted, rootProfile.copyTicks);
			mState->context->Unmap(surface.pendingStaging.Get(), 0);
			SState::SAsyncProfile::Mark(copyStarted, rootProfile.unmapTicks);
			const auto pixels = surface.pendingPixels;
			rootProfile.readbackPixels += pixels;

			if (surface.pendingRegions.count > 1)
			{
				++mState->sparseProfile.published;
				mState->sparseProfile.verified += verify;
			}

			if (&target != &surface)
				rootProfile.redirectedPixels += pixels;

			++mState->readbacks;
			mState->readbackPixels += pixels;
		}

		if (frame.target != nullptr && !skipFrame && !redirectFrame)
		{
			// The donor is unchanged in the older group or has just been published above.
			auto& rootProfile = mState->asyncRoots[static_cast<std::size_t>(frame.target->role)];
			auto copyStarted = started != 0 ? SState::SAsyncProfile::Start() : 0;
			std::memcpy(frame.target->root->GetUnclippedPixelPtr(0, 0), frame.source->root->GetUnclippedPixelPtr(0, 0), frame.target->bytes);
			SState::SAsyncProfile::Mark(copyStarted, rootProfile.copyTicks);
			rootProfile.reusedCpuPixels += frame.target->bytes / sizeof(UINT);
		}

		if (verify)
			mState->LogComparison("journal_async", mState->pending, { }, maps.size(), mismatches);

		SState::SAsyncProfile::Mark(started, profile.publishTicks);
		maps.clear();
		// A pressure drain can skip the last copy behind the event. Reuse only a confirmed query.

		if (ready == S_OK)
			mState->idleCheckpointQuery = std::move(mState->pendingReady);

		mState->ClearPending();
		SState::SAsyncProfile::Mark(started, profile.releaseTicks);
		mState->skippedBaselineRoots += skippedRoots;
		mState->skippedBaselinePixels += skippedPixels;

		for (std::size_t i = 0; i < skippedByRole.size(); ++i)
		{
			mState->asyncRoots[i].skippedPixels += skippedByRole[i];
		}

		if (mismatches != 0)
		{
			// The software baseline already contains the older operations. Replay only newer work.
			Recover("async_checkpoint_mismatch");
			return false;
		}

		++mState->asyncPublished;

		return true;
	}

	bool CBitmapRenderer::Checkpoint(const char* reason)
	{
		const CFramePhaseScope profile(EFramePhase::Readback);

		if (!FinishPendingCheckpoint())
			return false;

		if (mState->journal.operations.empty() && mState->pending.operations.empty())
			return mState->usable;

		std::vector<SState::SReadback> results;
		const auto started = GetTickCount64();
		mState->Unbind();

		try
		{
			// Prepare every destination before submitting copies or modifying CPU baselines.
			results.reserve(mState->surfaces.size());

			for (auto& entry : mState->surfaces)
			{
				auto& surface = *entry.second;

				const auto area = surface.pendingDirty.width != 0 ? Combine(surface.dirty, surface.pendingDirty) : surface.dirty;

				if (area.width == 0 || area.height == 0)
					continue;

				if (!mState->PrepareReadbackTexture(surface, false))
				{
					Recover(reason);
					return false;
				}

				const auto count = static_cast<std::size_t>(area.width) * area.height;

				if (surface.checkpointPixels.size() < count)
				{
					if (surface.checkpointPixels.capacity() < count)
					{
						const auto capacity = (std::min)(surface.bytes / sizeof(UINT), (std::max)(count, surface.checkpointPixels.capacity() * 2));
						surface.checkpointPixels.reserve(capacity);
						++mState->cpuBufferGrows;
					}

					surface.checkpointPixels.resize(count);
				}

				results.push_back({ &surface, area });
			}

			const auto prepared = GetTickCount64();
			mState->checkpointPrepareMilliseconds += prepared - started;

			// Queue all roots before the first blocking map, allowing their transfers to progress together.

			for (const auto& result : results)
			{
				const auto& area = result.area;
				auto& surface = *result.surface;
				const D3D11_BOX box{ static_cast<UINT>(area.x), static_cast<UINT>(area.y), 0, static_cast<UINT>(area.x + area.width), static_cast<UINT>(area.y + area.height), 1 };
				mState->context->CopySubresourceRegion(surface.checkpointStaging.Get(), 0, 0, 0, 0, surface.texture.Get(), 0, &box);
			}

			const auto submitted = GetTickCount64();
			mState->checkpointSubmitMilliseconds += submitted - prepared;

			// Collect every result before replay or publication: failures can still recover atomically.

			for (const auto& result : results)
			{
				const auto& area = result.area;
				auto& surface = *result.surface;
				D3D11_MAPPED_SUBRESOURCE mapped{ };

				if (!mState->Check(mState->context->Map(surface.checkpointStaging.Get(), 0, D3D11_MAP_READ, 0, &mapped), "checkpoint_map"))
				{
					Recover(reason);
					return false;
				}

				for (int y = 0; y < area.height; ++y)
				{
					std::memcpy(surface.checkpointPixels.data() + static_cast<std::size_t>(y) * area.width, static_cast<const std::byte*>(mapped.pData) + static_cast<std::size_t>(y) * mapped.RowPitch, static_cast<std::size_t>(area.width) * 4);
				}

				mState->context->Unmap(surface.checkpointStaging.Get(), 0);
				++mState->readbacks;
				mState->readbackPixels += static_cast<std::size_t>(area.width) * area.height;
			}

			mState->checkpointCollectMilliseconds += GetTickCount64() - submitted;
		}
		catch (const std::bad_alloc&)
		{
			Recover("checkpoint_memory");
			return false;
		}

		const auto wait = GetTickCount64() - started;
		const auto previousWait = mState->fieldWait;
		mState->fieldWait += wait;
		const bool slowPass = previousWait <= SlowCheckpointMilliseconds && mState->fieldWait > SlowCheckpointMilliseconds;
		auto* statistic = &mState->reasons.back();

		for (std::size_t i = 0; i + 1 < mState->reasons.size(); ++i)
		{
			auto& entry = mState->reasons[i];

			if (entry.name == nullptr || std::strcmp(entry.name, reason) == 0)
			{
				entry.name = reason;
				statistic = &entry;
				break;
			}
		}

		if (statistic->name == nullptr)
			statistic->name = "other";

		++statistic->count;
		statistic->collectMilliseconds += wait;
		statistic->maxCollectMilliseconds = (std::max)(statistic->maxCollectMilliseconds, wait);
		statistic->slowPasses += slowPass;
		const bool verify = Verify();

		if (verify)
			mState->Replay();

		std::uint64_t mismatches = 0;

		for (const auto& result : results)
		{
			for (int y = 0; y < result.area.height; ++y)
			{
				auto* destination = result.surface->root->GetUnclippedPixelPtr(result.area.x, result.area.y + y);
				const auto* source = result.surface->checkpointPixels.data() + static_cast<std::size_t>(y) * result.area.width;

				switch (result.surface->pixelBytes)
				{
					case 1:
						mismatches += PublishRow<std::uint8_t>(destination, source, result.area.width, verify);
						break;
					case 2:
						mismatches += PublishRow<std::uint16_t>(destination, source, result.area.width, verify);
						break;
					case 4:
						mismatches += PublishRow<UINT>(destination, source, result.area.width, verify);
						break;
				}
			}
		}

		if (verify)
			mState->LogComparison(reason, mState->pending, mState->journal, results.size(), mismatches);

		if (mState->pendingReady != nullptr)
			++mState->asyncMerged;

		mState->ClearJournal();
		++mState->checkpoints;

		if (mismatches != 0)
		{
			mState->usable = false;

			for (auto& entry : mState->surfaces)
			{
				entry.second->valid = false;
			}
		}
		else if (slowPass && Logging::Enabled(Logging::ECategory::Renderer))
		{
			// Publication succeeded. Log the latency without changing renderer validity.
			const auto now = GetTickCount64();

			if (mState->slowReportAt == 0 || now - mState->slowReportAt >= 1000)
			{
				mState->slowReportAt = now;
				Logging::Event(Logging::ECategory::Renderer, "bitmap_checkpoint_slow", "revision=38 checkpoint_ms=%llu pass_checkpoint_ms=%llu reason=%s", static_cast<unsigned long long>(wait), static_cast<unsigned long long>(mState->fieldWait), reason);
			}
		}

		mState->Summary();

		return mState->usable;
	}

	void CBitmapRenderer::CpuAccess(const CBitmap* bitmap, const char* reason)
	{
		const auto* root = Root(bitmap);
		auto found = mState->surfaces.find(root);

		if (bitmap == nullptr || (found != mState->surfaces.end() && (found->second->referenced || found->second->pendingReferenced)))
			Checkpoint(reason);

		if (bitmap == nullptr)
		{
			for (auto& entry : mState->surfaces)
			{
				entry.second->valid = false;
			}
		}
		else if (found != mState->surfaces.end())
		{
			found->second->valid = false;
		}
	}

	void CBitmapRenderer::ReleaseBitmap(const CBitmap* bitmap)
	{
		if (Root(bitmap) != bitmap)
		{

			return;
		}

		CpuAccess(bitmap, "bitmap_lifetime");
		auto found = mState->surfaces.find(bitmap);

		if (found != mState->surfaces.end())
		{
			mState->surfaceBytes -= found->second->bytes;
			mState->surfaces.erase(found);
		}
	}

	ID3D11ShaderResourceView* CBitmapRenderer::GetImage(CBitmap* bitmap, bool allowHud)
	{
		const bool verify = Verify();

		if (verify && !Checkpoint("verify_present"))
			return nullptr;

		SBitmapTarget target;

		if (!Prepare(bitmap, target, allowHud) || target.pixelBytes != 4 || target.view.x != 0 || target.view.y != 0 || target.view.width != target.root->GetRectangle().width || target.view.height != target.root->GetRectangle().height)
			return nullptr;

		if (!verify && !MaintainJournal(0, 0, nullptr, true))
			return nullptr;

		mState->Summary();

		return target.image;
	}
}