#include "C2EngineGroundCache.h"
#include "C2EngineDisplayAccess.h"
#include "C2LifetimeAccess.h"
#include "C2ObjectLayout.h"
#include "RemasterLog.h"
#include "RendererFrameProfile.h"
#include "XBitmap.h"
#ifdef _WIN32
#include "HardwareBitmapRenderer.h"
#include "HardwareSpriteRenderer.h"
#include "HardwareTerrainRenderer.h"
#include "X2DApplication.h"
#include "X2DDisplay.h"
#endif

#include <algorithm>
#include <chrono>
#include <memory>
#include <new>
#include <unordered_map>

namespace NC2E2
{
	namespace
	{
		using namespace NRemaster;
		using NC2Lifetime::Read;
		using NXBasics::CBitmap;
		using NXBasics::SRectangle;
		using Clock = std::chrono::steady_clock;
		constexpr int PageSize = 1024;

		struct SPage
		{
			SRectangle area{ 0, 0, 0, 0 }, target{ 0, 0, 0, 0 };
			std::unique_ptr<CBitmap> base, lighting, composite;
			bool baseDirty = true, lightDirty = true, overlayDirty = true;
			bool overlays = false, masked = false;
			int overlayHeight = 0, quadHeight = 0;
			SRectangle overlayPatch{ 0, 0, 0, 0 };
			std::uint64_t lastUse = 0;

			void RequireFullOverlay()
			{
				overlays |= overlayPatch.width > 0;
				overlayPatch.SetVariables(0, 0, 0, 0);
				overlayDirty = true;
			}
		};

		struct SCounters
		{
			unsigned gpuCopies = 0, restored = 0;
			unsigned base = 0, lights = 0, overlays = 0, copies = 0, hits = 0, evictions = 0;
			unsigned patches = 0, patchQuads = 0, patchFallbacks = 0;
			std::uint64_t patchPixels = 0, patchPagePixels = 0, patchTargetPixels = 0;
			double patchMs = 0;
			unsigned maskQuads = 0, overlayQuads = 0, edgeQuads = 0;
			std::uint64_t pixels = 0, reused = 0;
			double baseMs = 0, lightMs = 0, overlayMs = 0, copyMs = 0, edgeMs = 0;
		};

		double Elapsed(Clock::time_point start)
		{

			return std::chrono::duration<double, std::milli>(Clock::now() - start).count();
		}

		struct SMap
		{
			int width = 0, height = 0, columns = 0, rows = 0;
			int stepX = 0, stepY = 0, guardX = 0, guardY = 0;
			std::uint32_t flags = 0, player = 0;
			bool highlight = false, firstDraw = true, preloaded = false;
			std::unique_ptr<CBitmap> scratch;
			std::vector<SPage> pages;
			std::uint64_t bytes = 0, serial = 0, capacity = 0;
			unsigned resident = 0, baseInvalidations = 0, lightInvalidations = 0, overlayInvalidations = 0;

			bool NeedsLighting() const
			{

				return ((flags & 4u) && player < 16) || highlight;
			}

			SPage& Page(int x, int y)
			{

				return pages[static_cast<std::size_t>(y) * columns + x];
			}

			void Invalidate(SRectangle dirty, EGroundLayer layer)
			{
				// Include neighboring macro points used by the height and
				// transition callbacks and the full projected height range.
				const int padX = layer == EGroundLayer::Base ? 5 * guardX : 2 * guardX;
				const int padY = layer == EGroundLayer::Base ? 10 * stepY : 4 * stepY;
				dirty.SetVariables(dirty.x * stepX - padX, dirty.y * stepY - padY - guardY, dirty.width * stepX + 2 * padX, dirty.height * stepY + 2 * padY + guardY);

				// Wrapped macro lookups may also affect the opposite map edge.

				for (int dy = -height; dy <= height; dy += height)
				{
					for (int dx = -width; dx <= width; dx += width)
					{
						SRectangle clip{ dirty.x + dx, dirty.y + dy, dirty.width, dirty.height };
						clip.CutInside({ 0, 0, width, height });

						if (clip.width <= 0 || clip.height <= 0)
							continue;

						for (int y = clip.y / PageSize; y <= (clip.y + clip.height - 1) / PageSize; ++y)
						{
							for (int x = clip.x / PageSize; x <= (clip.x + clip.width - 1) / PageSize; ++x)
							{
								auto& page = Page(x, y);

								if (layer == EGroundLayer::Base && !page.baseDirty)
								{
									page.baseDirty = true;
									++baseInvalidations;
								}

								if (layer != EGroundLayer::Overlays && !page.lightDirty)
								{
									page.lightDirty = true;
									++lightInvalidations;
								}

								overlayInvalidations += !page.overlayDirty;

								if (layer == EGroundLayer::Overlays)
								{
									// Height edits already require a new base. Otherwise the
									// projected height measured on that base remains valid.
									page.overlayHeight = page.baseDirty ? guardY : page.quadHeight;

									if (!page.overlayDirty || page.overlayPatch.width)
									{
										auto patch = clip;
										patch.CutInside(page.area);

										if (page.overlayPatch.width)
										{
											page.overlayPatch.CombineWith(patch);
										}
										else
										{
											page.overlayPatch = patch;
										}
									}
									else
									{
										page.overlays = true;
									}

									page.overlayDirty = true;
								}
								else
								{
									page.RequireFullOverlay();
								}
							}
						}
					}
				}
			}

			static std::uint64_t LayerBytes(const SPage& page)
			{

				return static_cast<std::uint64_t>(page.target.width) * page.target.height * 4;
			}

			void Discard(SPage& page, bool keepBase)
			{
				bytes -= LayerBytes(page) * (unsigned(bool(page.lighting)) + unsigned(bool(page.composite)));

				page.RequireFullOverlay();
				page.composite.reset();
				page.lighting.reset();
				page.lightDirty = true;

				if (!keepBase && page.base)
				{
					--resident;
					bytes -= LayerBytes(page);
					page.base.reset();
					page.baseDirty = true;
				}
			}

			bool Allocate(SPage& page, std::unique_ptr<CBitmap>& layer, SCounters& stats)
			{
				if (layer)
					return true;

				const auto size = LayerBytes(page);

				while (bytes + size > capacity)
				{
					SPage* oldest = nullptr;
					SPage* derived = nullptr;

					for (auto& candidate : pages)
					{
						if (!candidate.base || &candidate == &page)
							continue;

						if (!oldest || candidate.lastUse < oldest->lastUse)
							oldest = &candidate;

						if ((candidate.lighting || candidate.composite) && (!derived || candidate.lastUse < derived->lastUse))
							derived = &candidate;
					}

					if (!oldest)
						return false;

					Discard(derived ? *derived : *oldest, derived != nullptr);
					++stats.evictions;
				}

				auto image = std::make_unique<CBitmap>(page.target.width, page.target.height, 2);

				if (!image->GetStorageAddress())
					return false;

				layer = std::move(image);
				bytes += size;

				return true;
			}

			bool PrepareBase(void* display, SPage& page, SCounters& stats, bool loading = false)
			{
				if (!page.baseDirty)
					return true;

				const auto start = Clock::now();
				const bool present = page.base != nullptr;

				if (!Allocate(page, page.base, stats))
					return false;

				resident += !present;
				SGroundPass pass{ EGroundLayer::Base };
				pass.profileLayer = loading ? "load_base" : nullptr;
				Display_RenderGroundLayer(display, page.target.x, page.target.y, page.base.get(), pass);
				page.quadHeight = pass.quadHeight;
				page.overlayPatch.SetVariables(0, 0, 0, 0);
				page.overlays = pass.hasOverlays;
				page.overlayHeight = pass.overlayHeight;
				page.baseDirty = false;
				page.lightDirty = page.overlayDirty = true;
				++stats.base;
				stats.baseMs += Elapsed(start);

				return true;
			}

#ifdef _WIN32
			bool Copy(Rendering::CSpriteRenderer& sprites, CBitmap* source, CBitmap* target, int x, int y, SCounters& stats)
			{
				sprites.Flush("terrain_cache_copy");
				const bool residentSource = sprites.Tracks(source);

				if (!sprites.Copy(source, target, x, y, false))
					return false;

				stats.restored += !residentSource;
				++stats.gpuCopies;

				return true;
			}

			bool PrepareScratch()
			{
				if (scratch)
					return true;

				const int w = PageSize + guardX, h = PageSize + guardY;
				const auto size = static_cast<std::uint64_t>(w) * h * 4;

				if (bytes + size > capacity)
					return false;

				auto bitmap = std::make_unique<CBitmap>(w, h, 2);

				if (!bitmap->GetStorageAddress())
					return false;

				scratch = std::move(bitmap);
				bytes += size;

				return true;
			}

			bool UpdateOverlayPatch(void* display, SPage& page, CBitmap* ground, SCounters& stats, Rendering::CSpriteRenderer& sprites)
			{
				const auto start = Clock::now();
				const auto& dirty = page.overlayPatch;
				const int x = dirty.x - page.target.x, y = dirty.y - page.target.y;
				const int dx = (std::min)(x, guardX), dy = (std::min)(y, page.quadHeight);
				const int w = dirty.width + dx, h = dirty.height + dy;
				CBitmap input(ground, x - dx, y - dy, w, h);
				CBitmap work(scratch.get(), 0, 0, w, h);

				// Start from the current lit ground so removed roads leave no pixels.
				// A new overlay on an empty page also needs its untouched background.

				if (!page.overlays && !Copy(sprites, ground, page.composite.get(), 0, 0, stats))
					return false;

				if (!Copy(sprites, &input, &work, 0, 0, stats))
					return false;

				SGroundPass pass{ EGroundLayer::OverlayPatch };
				pass.patch.SetVariables(dx, dy, dirty.width, dirty.height);
				Display_RenderGroundLayer(display, dirty.x - dx, dirty.y - dy, &work, pass);
				CBitmap result(scratch.get(), pass.patch);

				if (!Copy(sprites, &result, page.composite.get(), x, y, stats))
					return false;

				page.overlays |= pass.hasOverlays;
				page.overlayHeight = (std::max)(page.overlayHeight, pass.overlayHeight);
				++stats.patches;
				stats.patchQuads += pass.drawn;
				stats.overlayQuads += pass.overlays;
				stats.patchPixels += dirty.width * dirty.height;
				stats.patchTargetPixels += w * h;
				stats.patchPagePixels += LayerBytes(page) / 4;
				const auto elapsed = Elapsed(start);
				stats.patchMs += elapsed;

				if (Logging::Enabled(Logging::ECategory::Renderer))
					Logging::Event(Logging::ECategory::Renderer, "terrain_overlay_patch", "revision=47 frame=%llu display=%p page_x=%d page_y=%d world_x=%d world_y=%d width=%d height=%d guard_x=%d guard_y=%d drawn_quads=%u overlay_quads=%u cpu_ms=%.4f", Rendering::CurrentProfileFrame(), display, page.area.x, page.area.y, dirty.x, dirty.y, dirty.width, dirty.height, dx, dy, pass.drawn, pass.overlays, elapsed);

				return true;
			}

			CBitmap* Resolve(void* display, SPage& page, SCounters& stats, Rendering::CSpriteRenderer& sprites, bool loading = false)
			{
				page.lastUse = ++serial;

				if (!PrepareBase(display, page, stats, loading))
					return nullptr;

				if (page.lightDirty)
				{
					page.masked = false;

					if (NeedsLighting())
					{
						const auto start = Clock::now();

						if (!Allocate(page, page.lighting, stats))
							return nullptr;

						if (!Copy(sprites, page.base.get(), page.lighting.get(), 0, 0, stats))
							return nullptr;

						SGroundPass pass{ EGroundLayer::Lighting };
						pass.profileLayer = loading ? "load_lighting" : nullptr;
						Display_RenderGroundLayer(display, page.target.x, page.target.y, page.lighting.get(), pass);
						page.masked = pass.hasMask;
						stats.maskQuads += pass.masked;
						++stats.lights;
						stats.lightMs += Elapsed(start);
					}

					page.lightDirty = false;
					page.RequireFullOverlay();
				}

				auto* ground = page.masked ? page.lighting.get() : page.base.get();

				if (page.overlayDirty)
				{
					const bool patch = page.overlayPatch.width > 0;
					const bool needsOverlay = page.overlays || patch;
					const auto start = Clock::now();

					if (needsOverlay && !Allocate(page, page.composite, stats))
						return nullptr;

					if (patch && !(page.overlayPatch == page.area) && PrepareScratch())
					{
						if (!UpdateOverlayPatch(display, page, ground, stats, sprites))
							return nullptr;
					}
					else if (needsOverlay)
					{
						stats.patchFallbacks += patch;

						if (!Copy(sprites, ground, page.composite.get(), 0, 0, stats))
							return nullptr;

						SGroundPass pass{ EGroundLayer::Overlays };
						pass.profileLayer = loading ? "load_overlays" : nullptr;
						Display_RenderGroundLayer(display, page.target.x, page.target.y, page.composite.get(), pass);
						page.overlays = pass.hasOverlays;
						page.overlayHeight = pass.overlayHeight;
						stats.overlayQuads += pass.overlays;
						++stats.overlays;
					}

					if (needsOverlay)
						stats.overlayMs += Elapsed(start);

					page.overlayPatch.SetVariables(0, 0, 0, 0);
					page.overlayDirty = false;
				}

				return page.overlays ? page.composite.get() : ground;
			}
#endif

			void Initialize(void* display, int worldWidth, int worldHeight, std::uint64_t budget)
			{
				flags = Read<std::uint32_t>(display, NC2Layout::EngineDisplayOffset::DrawFlags);
				player = Read<std::uint32_t>(display, NC2Layout::EngineDisplayOffset::PlayerId);
				highlight = Read<std::uint8_t>(display, NC2Layout::EngineDisplayOffset::HighlightingEnabled) != 0;
				stepX = Read<int>(display, NC2Layout::DisplayDescriptionOffset::MicroHorizontalPixels);
				stepY = Read<int>(display, NC2Layout::DisplayDescriptionOffset::MicroVerticalPixels);
				guardX = 2 * stepX;
				guardY = 2 * stepY + DED_MapHeightToPixelHeight(display, 255);
				width = worldWidth;
				height = worldHeight;
				columns = (width + PageSize - 1) / PageSize;
				rows = (height + PageSize - 1) / PageSize;
				capacity = budget;
				pages.resize(static_cast<std::size_t>(columns) * rows);

				for (int y = 0; y < rows; ++y)
				{
					for (int x = 0; x < columns; ++x)
					{
						auto& page = Page(x, y);
						const int left = x * PageSize, top = y * PageSize;
						page.area.SetVariables(left, top, (std::min)(PageSize, width - left), (std::min)(PageSize, height - top));
						// Store the clipped edges outside the sampled interior.
						const int dx = (std::min)(guardX, left), dy = (std::min)(guardY, top);
						page.target.SetVariables(left - dx, top - dy, page.area.width + dx, page.area.height + dy);
					}
				}
			}
		};

		std::unordered_map<void*, SMap> gMaps;

#ifdef _WIN32
		void VerifyGround(void* display, const SMap& map, const SRectangle& view, CBitmap* actual, const char* event, std::uint64_t reused)
		{
			// Give the independent original path sufficient world context to
			// avoid introducing artificial clip edges at the ring-buffer split.
			const int dx = (std::min)(view.x, map.guardX);
			const int dy = (std::min)(view.y, map.guardY);
			CBitmap reference(view.width + dx, view.height + dy, 2);

			if (!reference.GetStorageAddress())
			{
				Logging::Event(Logging::ECategory::Renderer, "terrain_compare_unavailable", "revision=47 frame=%llu comparison=%s reason=reference_storage", Rendering::CurrentProfileFrame(), event);

				return;
			}

			SGroundPass pass;
			Display_RenderGroundLayer(display, view.x - dx, view.y - dy, &reference, pass);
			const auto* pixels = static_cast<const std::uint32_t*>(actual->GetUnclippedPixelPtr(0, 0));
			const auto* expected = static_cast<const std::uint32_t*>(reference.GetUnclippedPixelPtr(dx, dy));
			std::uint64_t mismatches = 0;
			int firstX = -1, firstY = -1;

			for (int y = 0; y < view.height; ++y)
			{
				for (int x = 0; x < view.width; ++x)
				{
					if (pixels[x] == expected[x])
						continue;

					if (++mismatches == 1)
					{
						firstX = view.x + x;
						firstY = view.y + y;
					}
				}

				if (y + 1 < view.height)
				{
					pixels += actual->GetRowPixelCount();
					expected += reference.GetRowPixelCount();
				}
			}

			Logging::Event(Logging::ECategory::Renderer, event, "revision=47 frame=%llu display=%p world_x=%d world_y=%d width=%d height=%d reused_pixels=%llu mismatched_pixels=%llu first_world_x=%d first_world_y=%d", Rendering::CurrentProfileFrame(), display, view.x, view.y, view.width, view.height, reused, mismatches, firstX, firstY);
		}
#endif
	}

	void Display_ResetGroundCache(void* display)
	{
		gMaps.erase(display);
	}

	void Display_InvalidateGroundPoint(const std::int16_t* point, bool overlaysOnly)
	{
		for (auto& item : gMaps)
		{
			item.second.Invalidate({ point[0], point[1], 1, 1 }, overlaysOnly ? EGroundLayer::Overlays : EGroundLayer::Base);
		}
	}

	void Display_InvalidateGroundLight(void* display, const std::int16_t* rectangle)
	{
		const auto entry = gMaps.find(display);

		if (entry == gMaps.end())
			return;

		auto& map = entry->second;

		if (!rectangle)
		{
			for (auto& page : map.pages)
			{
				map.lightInvalidations += !page.lightDirty;
				page.lightDirty = true;
			}

			return;
		}

		if (map.player < 16 && (map.flags & 4u))
			map.Invalidate({ rectangle[0], rectangle[1], rectangle[2], rectangle[3] }, EGroundLayer::Lighting);
	}

	bool Display_PreloadGroundPages(void* display, const char* stage)
	{
#ifndef _WIN32
		return false;
#else
		auto* application = NXSys2DApp::CApplication::sTheObjectPtr;
		auto* output = application ? application->GetDisplay() : nullptr;
		auto* sprites = output ? output->GetSpriteRenderer() : nullptr;
		auto* terrain = sprites ? output->GetTerrainRenderer() : nullptr;
		const int width = Read<int>(display, NC2Layout::DisplayDescriptionOffset::WorldWidthPixels);
		const int height = Read<int>(display, NC2Layout::DisplayDescriptionOffset::WorldHeightPixels);

		if (!terrain || !terrain->IsUsable() || !sprites->Bitmaps().IsUsable() || width <= 0 || height <= 0)
			return false;

		const auto start = Clock::now();
		const auto frame = Rendering::CurrentProfileFrame();
		SCounters stats;
		const auto failed = [&](const char* reason)
		{
			Display_ResetGroundCache(display);
			Logging::Event(Logging::ECategory::Renderer, "terrain_cache_fallback", "revision=47 frame=%llu display=%p stage=%s reason=%s prepared=%u cpu_ms=%.3f", frame, display, stage, reason, stats.base, Elapsed(start));

			return false;
		};

		try
		{
			// Called on the presentation thread after the map and controlling
			// player are installed, before dismissing the loading screen.
			auto& map = gMaps[display];
			map = SMap{ };
			sprites->Bitmaps().BeginPass();
			map.Initialize(display, width, height, sprites->Bitmaps().AvailableCacheBytes() / 3);
			const int viewWidth = Read<int>(display, NC2Layout::EngineDisplayOffset::BufferWidth);
			const int viewHeight = Read<int>(display, NC2Layout::EngineDisplayOffset::BufferHeight);
			const auto active = (std::min<std::uint64_t>)(map.pages.size(), (viewWidth / PageSize + 2) * (viewHeight / PageSize + 2));
			const bool lighting = map.NeedsLighting();
			std::uint64_t required = 0, largest = 0, overlayBytes = 0;

			for (const auto& page : map.pages)
			{
				required += SMap::LayerBytes(page);
				largest = (std::max)(largest, SMap::LayerBytes(page));
			}

			const auto reserve = active * largest * (1 + unsigned(lighting));
			const bool prepareBase = required + reserve <= map.capacity;
			bool prepareLayers = false;

			if (prepareBase)
			{
				for (auto& page : map.pages)
				{
					if (!map.PrepareBase(display, page, stats, true) || !terrain->IsUsable() || !sprites->Bitmaps().IsUsable())
						return failed("load_base");

					if (page.overlays)
						overlayBytes += SMap::LayerBytes(page);
				}

				// Skip empty overlay pages. Never evict just-prepared ground to
				// fit extra layers that can also be resolved on demand.
				prepareLayers = required * (1 + unsigned(lighting)) + overlayBytes <= map.capacity;

				if (prepareLayers)
				{
					for (auto& page : map.pages)
					{
						if (!map.Resolve(display, page, stats, *sprites, true) || !terrain->IsUsable() || !sprites->Bitmaps().IsUsable())
							return failed("load_layers");
					}

					if (map.PrepareScratch())
					{
						Rendering::SBitmapTarget target;
						bool ready;

						{
							Rendering::CSoftwareScope scope;
							ready = sprites->Bitmaps().Prepare(map.scratch.get(), target);
						}

						if (!ready)
							return failed("load_scratch");
					}
				}
			}

			const auto submitMs = Elapsed(start);
			const auto syncStart = Clock::now();

			if (stats.base)
			{
				// Complete the journal while loading, including Verify replay.
				// CpuAccess would also invalidate the textures just prepared.
				bool ready;

				{
					Rendering::CSoftwareScope scope;
					ready = sprites->Bitmaps().Checkpoint("terrain_preload");
				}

				// Bitmap destruction must run outside the replay suppression scope.

				if (!ready)
					return failed("load_checkpoint");
			}

			const auto syncMs = Elapsed(syncStart);
			terrain->PollTimings();
			map.preloaded = prepareLayers;
			Logging::Event(Logging::ECategory::Renderer, "terrain_cache_warmup", "revision=47 frame=%llu display=%p stage=%s mode=%s width=%d height=%d page_size=%d pages=%zu prepared=%u base_bytes=%llu budget_bytes=%llu cache_bytes=%llu light_pages=%u overlay_pages=%u overlay_bytes=%llu overlay_quads=%u scratch_ready=%u gpu_copies=%u source_reloads=%u evictions=%u base_cpu_ms=%.3f light_cpu_ms=%.3f overlay_cpu_ms=%.3f submit_cpu_ms=%.3f checkpoint_ms=%.3f cpu_ms=%.3f", frame, display, stage, prepareLayers ? "complete" : (prepareBase ? "base" : "demand"), width, height, PageSize, map.pages.size(), stats.base, required, map.capacity, map.bytes, stats.lights, stats.overlays, overlayBytes, stats.overlayQuads, unsigned(map.scratch != nullptr), stats.gpuCopies, stats.restored, stats.evictions, stats.baseMs, stats.lightMs, stats.overlayMs, submitMs, syncMs, Elapsed(start));

			return stats.base != 0;
		}
		catch (const std::bad_alloc&)
		{

			return failed("load_memory");
		}
#endif
	}

	bool Display_CopyGroundPages(void* display, int worldX, int worldY, CBitmap* bitmap, bool scroll, SGroundUsage& usage)
	{
#ifndef _WIN32
		return false;
#else
		auto* application = NXSys2DApp::CApplication::sTheObjectPtr;
		auto* output = application ? application->GetDisplay() : nullptr;
		auto* sprites = output ? output->GetSpriteRenderer() : nullptr;
		auto* terrain = sprites ? output->GetTerrainRenderer() : nullptr;

		if (!terrain || !terrain->IsUsable() || !sprites->Bitmaps().IsUsable())
			return false;

		const int width = Read<int>(display, NC2Layout::DisplayDescriptionOffset::WorldWidthPixels);
		const int height = Read<int>(display, NC2Layout::DisplayDescriptionOffset::WorldHeightPixels);
		const auto& rectangle = bitmap->GetRectangle();
		const SRectangle view{ worldX, worldY, rectangle.width, rectangle.height };

		if (worldX < 0 || worldY < 0 || view.width <= 0 || view.height <= 0 || worldX > width - view.width || worldY > height - view.height)
			return false;

		const auto flags = Read<std::uint32_t>(display, NC2Layout::EngineDisplayOffset::DrawFlags);
		const auto player = Read<std::uint32_t>(display, NC2Layout::EngineDisplayOffset::PlayerId);
		const bool highlight = Read<std::uint8_t>(display, NC2Layout::EngineDisplayOffset::HighlightingEnabled) != 0;
		const auto frame = Rendering::CurrentProfileFrame();
		SCounters stats;

		const auto fallback = [&](const char* reason)
		{
			Display_ResetGroundCache(display);
			Logging::Event(Logging::ECategory::Renderer, "terrain_cache_fallback", "revision=47 frame=%llu display=%p reason=%s", frame, display, reason);

			return false;
		};

		try
		{
			auto& map = gMaps[display];
			const auto changed = map.flags ^ flags;

			if (map.width != width || map.height != height || (changed & 0x1800u))
			{
				// Auxiliary windows, changed projections and renderer switches
				// resolve only the pages that are actually requested.
				map = SMap{ };
				map.Initialize(display, width, height, sprites->Bitmaps().AvailableCacheBytes() / 3);
				Logging::Event(Logging::ECategory::Renderer, "terrain_cache_demand", "revision=47 frame=%llu display=%p width=%d height=%d pages=%zu budget_bytes=%llu", frame, display, width, height, map.pages.size(), map.capacity);
			}
			else
			{
				if ((changed & 4u) || player != map.player || highlight != map.highlight)
					Display_InvalidateGroundLight(display, nullptr);

				if (changed & 0x30000u)
				{
					for (auto& page : map.pages)
					{
						map.overlayInvalidations += !page.overlayDirty;
						page.RequireFullOverlay();
					}
				}
			}

			map.flags = flags;
			map.player = player;
			map.highlight = highlight;
			const int right = worldX + view.width, bottom = worldY + view.height;
			// A full redraw clips scanlines before reducing brightness precision.
			// Keep its left edge and the truncation of negative overlay midpoints.
			// Interior ring-buffer strips use the stable world-space shading.
			const int leftEdge = !scroll && worldX ? (std::min)(map.guardX, view.width) : 0;
			int topEdge = 0;

			if (!scroll && worldY)
			{
				for (int y = worldY / PageSize; y * PageSize < (std::min)(bottom, worldY + map.guardY); ++y)
				{
					for (int x = worldX / PageSize; x * PageSize < right; ++x)
					{
						const auto& page = map.Page(x, y);

						// Midpoint truncation can only affect an overlay crossing
						// this viewport edge. Use its measured projected span.
						const int span = page.baseDirty ? map.guardY : page.overlayHeight;
						topEdge = (std::max)(topEdge, (std::min)(span, view.height));
					}
				}
			}

			for (int y = worldY / PageSize; y * PageSize < bottom; ++y)
			{
				for (int x = worldX / PageSize; x * PageSize < right; ++x)
				{
					auto& page = map.Page(x, y);
					auto clip = page.area;
					clip.CutInside({ worldX + leftEdge, worldY + topEdge, view.width - leftEdge, view.height - topEdge });

					if (clip.width <= 0 || clip.height <= 0)
						continue;

					const bool hit = !page.baseDirty && !page.lightDirty && !page.overlayDirty;
					const auto patchesBefore = stats.patches;
					const auto patchBefore = page.overlayPatch;
					auto* image = map.Resolve(display, page, stats, *sprites);

					if (!image)
						return fallback("resolve");

					if (usage.verify && stats.patches != patchesBefore)
					{
						// Check the entire published page, including its unchanged
						// neighbors and pixels currently outside the viewport.
						const auto& area = page.area;
						CBitmap published(image, area.x - page.target.x, area.y - page.target.y, area.width, area.height);
						VerifyGround(display, map, area, &published, "terrain_patch_compare", area.width * area.height - patchBefore.width * patchBefore.height);
					}

					const int dx = clip.x - worldX, dy = clip.y - worldY;
					const auto start = Clock::now();
					CBitmap source(image, clip.x - page.target.x, clip.y - page.target.y, clip.width, clip.height);

					if (!map.Copy(*sprites, &source, bitmap, dx, dy, stats))
						return fallback("gpu_copy");

					stats.copyMs += Elapsed(start);
					++stats.copies;
					stats.pixels += clip.width * clip.height;

					if (hit)
					{
						++stats.hits;
						stats.reused += clip.width * clip.height;

						if (!scroll && usage.verify)
							usage.regions.emplace_back(bitmap->GetSourceX() + dx, bitmap->GetSourceY() + dy, clip.width, clip.height);
					}
				}
			}

			if (leftEdge || topEdge)
			{
				const auto start = Clock::now();

				if (leftEdge)
				{
					CBitmap edge(bitmap, 0, 0, leftEdge, view.height);
					SGroundPass pass{ EGroundLayer::ViewportEdge };
					Display_RenderGroundLayer(display, worldX, worldY, &edge, pass);
					stats.edgeQuads += pass.drawn;
				}

				if (topEdge)
				{
					CBitmap edge(bitmap, 0, 0, view.width, topEdge);
					SGroundPass pass{ EGroundLayer::ViewportEdge };
					Display_RenderGroundLayer(display, worldX, worldY, &edge, pass);
					stats.edgeQuads += pass.drawn;
				}

				stats.edgeMs = Elapsed(start);
			}

			if (!scroll)
			{
				usage.copied |= stats.copies != 0;
				usage.reused += stats.reused;
			}

			if (scroll && usage.verify)
				VerifyGround(display, map, view, bitmap, "terrain_scroll_compare", stats.reused);

			if (frame || usage.verify)
				Logging::Event(Logging::ECategory::Renderer, "terrain_cache_profile", "revision=47 frame=%llu display=%p scroll=%u x=%d y=%d width=%d height=%d copies=%u gpu_copies=%u source_reloads=%u hits=%u copied_pixels=%llu reused_pixels=%llu base_pages=%u light_pages=%u overlay_pages=%u masked_quads=%u overlay_quads=%u edge_quads=%u edge_width=%d edge_height=%d base_invalidations=%u light_invalidations=%u overlay_invalidations=%u resident_pages=%u cache_bytes=%llu evictions=%u base_cpu_ms=%.4f light_cpu_ms=%.4f overlay_cpu_ms=%.4f copy_cpu_ms=%.4f edge_cpu_ms=%.4f first_draw=%u preloaded=%u overlay_patches=%u patch_quads=%u patch_pixels=%llu patch_target_pixels=%llu patch_page_pixels=%llu patch_fallbacks=%u patch_cpu_ms=%.4f", frame, display, unsigned(scroll), worldX, worldY, view.width, view.height, stats.copies, stats.gpuCopies, stats.restored, stats.hits, stats.pixels, stats.reused, stats.base, stats.lights, stats.overlays, stats.maskQuads, stats.overlayQuads, stats.edgeQuads, leftEdge, topEdge, map.baseInvalidations, map.lightInvalidations, map.overlayInvalidations, map.resident, map.bytes, stats.evictions, stats.baseMs, stats.lightMs, stats.overlayMs, stats.copyMs, stats.edgeMs, unsigned(map.firstDraw), unsigned(map.preloaded), stats.patches, stats.patchQuads, stats.patchPixels, stats.patchTargetPixels, stats.patchPagePixels, stats.patchFallbacks, stats.patchMs);

			map.firstDraw = false;
			map.baseInvalidations = map.lightInvalidations = map.overlayInvalidations = 0;

			return true;
		}
		catch (const std::bad_alloc&)
		{

			return fallback("memory");
		}
#endif
	}
}