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
			int overlayHeight = 0;
			std::uint64_t lastUse = 0;
		};

		struct SCounters
		{
			unsigned gpuCopies = 0, restored = 0;
			unsigned base = 0, lights = 0, overlays = 0, copies = 0, hits = 0, evictions = 0;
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
			bool highlight = false;
			std::vector<SPage> pages;
			std::uint64_t bytes = 0, serial = 0, capacity = 0;
			unsigned resident = 0, baseInvalidations = 0, lightInvalidations = 0, overlayInvalidations = 0;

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

								if (layer == EGroundLayer::Overlays)
								{
									page.overlays = true;
									page.overlayHeight = guardY;
								}

								if (!page.overlayDirty)
								{
									page.overlayDirty = true;
									++overlayInvalidations;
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

				page.composite.reset();
				page.lighting.reset();
				page.lightDirty = page.overlayDirty = true;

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

			bool PrepareBase(void* display, SPage& page, SCounters& stats)
			{
				if (!page.baseDirty)
					return true;

				const auto start = Clock::now();
				const bool present = page.base != nullptr;

				if (!Allocate(page, page.base, stats))
					return false;

				resident += !present;
				SGroundPass pass{ EGroundLayer::Base };
				Display_RenderGroundLayer(display, page.target.x, page.target.y, page.base.get(), pass);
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

			CBitmap* Resolve(void* display, SPage& page, SCounters& stats, Rendering::CSpriteRenderer& sprites)
			{
				page.lastUse = ++serial;

				if (!PrepareBase(display, page, stats))
					return nullptr;

				if (page.lightDirty)
				{
					page.masked = false;

					if (((flags & 4u) && player < 16) || highlight)
					{
						const auto start = Clock::now();

						if (!Allocate(page, page.lighting, stats))
							return nullptr;

						if (!Copy(sprites, page.base.get(), page.lighting.get(), 0, 0, stats))
							return nullptr;

						SGroundPass pass{ EGroundLayer::Lighting };
						Display_RenderGroundLayer(display, page.target.x, page.target.y, page.lighting.get(), pass);
						page.masked = pass.hasMask;
						stats.maskQuads += pass.masked;
						++stats.lights;
						stats.lightMs += Elapsed(start);
					}

					page.lightDirty = false;
					page.overlayDirty = true;
				}

				auto* ground = page.masked ? page.lighting.get() : page.base.get();

				if (page.overlayDirty)
				{
					// New roads can appear on a previously empty page.

					if (page.overlays)
					{
						const auto start = Clock::now();

						if (!Allocate(page, page.composite, stats))
							return nullptr;

						if (!Copy(sprites, ground, page.composite.get(), 0, 0, stats))
							return nullptr;

						SGroundPass pass{ EGroundLayer::Overlays };
						Display_RenderGroundLayer(display, page.target.x, page.target.y, page.composite.get(), pass);
						page.overlays = pass.hasOverlays;
						page.overlayHeight = pass.overlayHeight;
						stats.overlayQuads += pass.overlays;
						++stats.overlays;
						stats.overlayMs += Elapsed(start);
					}

					page.overlayDirty = false;
				}

				return page.overlays ? page.composite.get() : ground;
			}
#endif

			void Initialize(void* display, int worldWidth, int worldHeight, std::uint64_t budget)
			{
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
		void VerifyScroll(void* display, const SMap& map, const SRectangle& view, CBitmap* actual, const SCounters& stats)
		{
			// Give the independent original path sufficient world context to
			// avoid introducing artificial clip edges at the ring-buffer split.
			const int dx = (std::min)(view.x, map.guardX);
			const int dy = (std::min)(view.y, map.guardY);
			CBitmap reference(view.width + dx, view.height + dy, 2);

			if (!reference.GetStorageAddress())
			{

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

			Logging::Event(Logging::ECategory::Renderer, "terrain_scroll_compare", "revision=46 frame=%llu display=%p world_x=%d world_y=%d width=%d height=%d reused_pixels=%llu mismatched_pixels=%llu first_world_x=%d first_world_y=%d", Rendering::CurrentProfileFrame(), display, view.x, view.y, view.width, view.height, stats.reused, mismatches, firstX, firstY);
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
			Logging::Event(Logging::ECategory::Renderer, "terrain_cache_fallback", "revision=46 frame=%llu display=%p reason=%s", frame, display, reason);

			return false;
		};

		try
		{
			auto& map = gMaps[display];
			const auto changed = map.flags ^ flags;

			if (map.width != width || map.height != height || (changed & 0x1800u))
			{
				const auto start = Clock::now();
				map = SMap{ };
				// Account for the CPU bitmap, device texture and checkpoint copy.
				const auto available = sprites->Bitmaps().AvailableCacheBytes();
				map.Initialize(display, width, height, available / 3);
				std::uint64_t required = 0, largest = 0;

				for (const auto& page : map.pages)
				{
					required += SMap::LayerBytes(page);
					largest = (std::max)(largest, SMap::LayerBytes(page));
				}

				// Only the render thread owns the immediate context. Prepare the
				// loaded map on its first static draw, never in a loader callback.
				const auto active = (std::min<std::uint64_t>)(map.pages.size(), (view.width / PageSize + 2) * (view.height / PageSize + 2));

				if (required + 2 * largest * active <= map.capacity)
				{
					for (auto& page : map.pages)
					{
						if (!map.PrepareBase(display, page, stats) || !terrain->IsUsable() || !sprites->Bitmaps().IsUsable())
							return fallback("warmup");
					}
				}

				Logging::Event(Logging::ECategory::Renderer, "terrain_cache_warmup", "revision=46 frame=%llu display=%p width=%d height=%d page_size=%d pages=%zu prepared=%u base_bytes=%llu budget_bytes=%llu cpu_ms=%.3f", frame, display, width, height, PageSize, map.pages.size(), stats.base, required, map.capacity, Elapsed(start));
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
						page.overlayDirty = true;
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
					auto* image = map.Resolve(display, page, stats, *sprites);

					if (!image)
						return fallback("resolve");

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
				VerifyScroll(display, map, view, bitmap, stats);

			if (frame || usage.verify)
				Logging::Event(Logging::ECategory::Renderer, "terrain_cache_profile", "revision=46 frame=%llu display=%p scroll=%u x=%d y=%d width=%d height=%d copies=%u gpu_copies=%u source_reloads=%u hits=%u copied_pixels=%llu reused_pixels=%llu base_pages=%u light_pages=%u overlay_pages=%u masked_quads=%u overlay_quads=%u edge_quads=%u edge_width=%d edge_height=%d base_invalidations=%u light_invalidations=%u overlay_invalidations=%u resident_pages=%u cache_bytes=%llu evictions=%u base_cpu_ms=%.4f light_cpu_ms=%.4f overlay_cpu_ms=%.4f copy_cpu_ms=%.4f edge_cpu_ms=%.4f", frame, display, unsigned(scroll), worldX, worldY, view.width, view.height, stats.copies, stats.gpuCopies, stats.restored, stats.hits, stats.pixels, stats.reused, stats.base, stats.lights, stats.overlays, stats.maskQuads, stats.overlayQuads, stats.edgeQuads, leftEdge, topEdge, map.baseInvalidations, map.lightInvalidations, map.overlayInvalidations, map.resident, map.bytes, stats.evictions, stats.baseMs, stats.lightMs, stats.overlayMs, stats.copyMs, stats.edgeMs);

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