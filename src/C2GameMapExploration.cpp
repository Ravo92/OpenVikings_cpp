#include "C2CallbackManager.h"
#include "C2EngineLandscapeAccess.h"
#include "C2GameMapAccess.h"
#include "C2LifetimeAccess.h"
#include "C2LogicObjectArrays.h"
#include "C2MapArea.h"
#include "C2MapGeometry.h"
#include "C2ObjectLayout.h"
#include "XNumericConstants.h"

#include <algorithm>
#include <limits>

namespace NC2Logic
{
	namespace
	{
		// Exploration only adds bits between map loads. This is a conservative
		// proof of full coverage, never a replacement for the serialized masks.
		std::uint16_t gFullyExploredPlayers = 0;

		// Check contiguous rows using the live masks. A house or landscape
		// may extend beyond this box, so let the ordered walk handle it.
		bool IsExploredGround(const std::byte* cells, int width, int height, int x, int y, int radius, std::uint16_t mask)
		{
			const int left = (std::max)(0, x - radius);
			const int right = (std::min)(width, x + radius + 1);
			const int top = (std::max)(0, y - radius);
			const int bottom = (std::min)(height, y + radius + 1);

			if (left >= right || top >= bottom)
				return true;

			for (int row = top; row < bottom; ++row)
			{
				const auto* micro = cells + (static_cast<std::size_t>(row) * width + left) * sizeof(SLogicMapMicroPointStorage);

				for (int column = left; column < right; ++column)
				{
					const auto type = NC2Lifetime::Read<std::uint8_t>(micro, NC2Layout::MapMicroPointOffset::ObjectType);

					if (type == 2 || type == 4 || !(NC2Lifetime::Read<std::uint16_t>(micro, NC2Layout::MapMicroPointOffset::ExplorationMask) & mask))
						return false;

					micro += sizeof(SLogicMapMicroPointStorage);
				}
			}

			return true;
		}

		// Clip a half-open interval of steps along one monotonically moving axis.
		void ClipRingAxis(int position, int delta, int limit, int& first, int& end)
		{
			if (delta < 0)
			{
				position = limit - 1 - position;
				delta = -delta;
			}

			if (position >= limit || (delta == 0 && position < 0))
			{
				end = 0;
			}
			else if (delta != 0)
			{
				if (position < 0)
					first = (std::max)(first, (delta - 1 - position) / delta);

				end = (std::min)(end, (limit - 1 - position) / delta + 1);
			}
		}
	}

	void GameMap_Exploration_SetFullyExploredPlayers(std::uint16_t players)
	{
		gFullyExploredPlayers = players;
	}

	// Original function: FUN_0042469e. This helper does not issue a redraw callback.
	static bool ls_Exploration_ExploreArea(std::uint32_t player, const void* point, const CMapArea* area)
	{
		if (area == nullptr)
			return false;

		bool changed = false;

		for (std::uint32_t rowIndex = 0; rowIndex < area->rowCount; ++rowIndex)
		{
			const auto& row = area->rows[rowIndex];
			std::uint32_t cursor;
			MapMigPoint_ConstructOffset(&cursor, point, row.x, row.y, false);

			for (std::uint32_t column = 0; column < row.width; ++column)
			{
				if (auto* micro = GameMap_GetMapMicroPointPtr(&cursor))
				{
					if (player < 16)
					{
						const auto mask = static_cast<std::uint16_t>(1u << player);
						const auto seen = NC2Lifetime::Read<std::uint16_t>(micro, NC2Layout::MapMicroPointOffset::ExplorationMask);

						if ((seen & mask) == 0)
						{
							NC2Lifetime::Write<std::uint16_t>(micro, NC2Layout::MapMicroPointOffset::ExplorationMask, seen | mask);
							changed = true;
						}
					}
				}

				cursor = (cursor & NXBasics::BitMask::DwordExceptBits0Through15) | static_cast<std::uint16_t>(cursor + 1u);
			}
		}

		return changed;
	}

	// Original function: FUN_0042475a; Windows outline of the Mac's house-area branch.
	static bool Exploration_ExploreHouseFootprint(std::uint32_t player, const void* point)
	{
		using namespace NC2Lifetime;
		const auto* micro = GameMap_GetMapMicroPointPtr(point);
		const auto houseId = Read<std::uint8_t>(micro, NC2Layout::MapMicroPointOffset::ObjectType) == 2 ? Read<std::uint16_t>(micro, NC2Layout::MapMicroPointOffset::HouseId) : NXBasics::IntegerRange::UInt32Maximum;
		const auto* house = CHouseArray::mStaticVars + houseId * CHouseArray::RuntimeElementSize;
		const auto* definition = NC2E2::Engine2d_EntryPoint_GetHouseDataPtr(Read<std::uint32_t>(house, NC2Layout::HouseOffset::EngineType));

		return ls_Exploration_ExploreArea(player, point, Read<const CMapArea*>(definition, NC2Layout::EngineHouseLogicViewOffset::BuildArea));
	}

	// Original function: FUN_004243c6.
	bool GameMap_Exploration_DoExplore(std::uint32_t player, const void* point, std::uint32_t radius)
	{
		using namespace NC2Lifetime;

		if (player >= 16)
			return false;

		const auto mask = static_cast<std::uint16_t>(1u << player);

		if ((gFullyExploredPlayers & mask) != 0)
			return false;

		const int width = GameMap_GetWidth();
		const int height = GameMap_GetHeight();

		if (width <= 0 || height <= 0)
			return false;

		auto* cells = static_cast<std::byte*>(GameMap_GetMapMicroPointPtr(std::uint32_t{ 0 }));
		bool changed = false;
		std::uint32_t extraExtent = 2;
		std::uint32_t lastLandscape = 0;
		bool haveLandscape = false;
		const auto explorePoint = [&](int x, int y)
		{
			auto* micro = cells + (static_cast<std::size_t>(y) * width + x) * sizeof(SLogicMapMicroPointStorage);
			const auto seen = Read<std::uint16_t>(micro, NC2Layout::MapMicroPointOffset::ExplorationMask);

			if ((seen & mask) == 0)
			{
				Write<std::uint16_t>(micro, NC2Layout::MapMicroPointOffset::ExplorationMask, seen | mask);
				changed = true;
			}

			// A covered anchor can still expose new cells outside the ring.
			const auto type = Read<std::uint8_t>(micro, NC2Layout::MapMicroPointOffset::ObjectType);

			if (type == 2 && (Read<std::uint8_t>(micro, NC2Layout::MapMicroPointOffset::ObjectData) & 1u) != 0)
			{
				const auto current = static_cast<std::uint32_t>(x) | (static_cast<std::uint32_t>(y) << 16);
				changed |= Exploration_ExploreHouseFootprint(player, &current);
				extraExtent = 5;
			}
			else if (type == 4)
			{
				const auto originX = static_cast<std::uint16_t>(x + Read<std::int8_t>(micro, NC2Layout::MapMicroPointOffset::ObjectData));
				const auto originY = static_cast<std::uint16_t>(y + Read<std::int8_t>(micro, NC2Layout::MapMicroPointOffset::LandscapeValency));
				const std::uint32_t origin = originX | (static_cast<std::uint32_t>(originY) << 16);
				// Keep the last encountered extent even when this footprint is already covered.
				extraExtent = 10;

				if (haveLandscape && lastLandscape == origin)
				{

					return;
				}

				haveLandscape = true;
				lastLandscape = origin;
				const auto* landscape = GameMap_GetConstMapMicroPointPtr(&origin);
				const auto valency = Read<std::uint8_t>(landscape, NC2Layout::MapMicroPointOffset::ObjectType) == 1 ? Read<std::uint8_t>(landscape, NC2Layout::MapMicroPointOffset::LandscapeValency) : 0;
				const auto engineId = NC2LogicExternals::External_Landscape_GetEngineIdOfMapLandscape(&origin);
				const auto* area = NC2LogicExternals::External_Landscape_GetAreaPtr(engineId, valency, 1);
				changed |= ls_Exploration_ExploreArea(player, &origin, area);
			}
		};
		const int centerX = Read<std::int16_t>(point, NC2Layout::MapCoordinatePairOffset::X);
		const int centerY = Read<std::int16_t>(point, NC2Layout::MapCoordinatePairOffset::Y);
		const auto maxCoordinate = (std::numeric_limits<std::int16_t>::max)();
		const auto minCoordinate = (std::numeric_limits<std::int16_t>::min)();
		const int safeRadius = (std::min)({ centerX - minCoordinate, centerY - minCoordinate, maxCoordinate - centerX, maxCoordinate - centerY });

		const bool unwrapped = radius <= static_cast<std::uint32_t>(safeRadius);

		if (unwrapped && IsExploredGround(cells, width, height, centerX, centerY, static_cast<int>(radius), mask))
			return false;

		if (centerX >= 0 && centerX < width && centerY >= 0 && centerY < height)
			explorePoint(centerX, centerY);

		if (unwrapped)
		{
			// Doubled X absorbs odd-row parity. These are directions 0..5 of
			// MapMigPoint_MoveCursorUnwrapped. Keep the Windows ring and edge order
			// because the last house/landscape determines the redraw extent.
			static constexpr int dx[] = { 2, 1, -1, -2, -1, 1 };
			static constexpr int dy[] = { 0, 1, 1, 0, -1, -1 };
			const int center = centerX * 2 + (centerY & 1);
			const int interior = (std::min)({ centerX, centerY, width - 1 - centerX, height - 1 - centerY });

			for (int ring = 1; ring <= static_cast<int>(radius); ++ring)
			{
				int u = center - ring;
				int y = centerY - ring;

				for (int direction = 0; direction < 6; ++direction)
				{
					int first = 0;
					int end = ring;

					if (ring > interior)
					{
						ClipRingAxis(u, dx[direction], width * 2, first, end);
						ClipRingAxis(y, dy[direction], height, first, end);
					}

					for (int step = first; step < end; ++step)
					{
						explorePoint((u + step * dx[direction]) / 2, y + step * dy[direction]);
					}

					u += ring * dx[direction];
					y += ring * dy[direction];
				}
			}
		}
		else
		{
			// Scripted coordinates can cross a signed 16-bit boundary.
			auto cursor = Read<std::uint32_t>(point, NC2Layout::MapCoordinatePairOffset::Coordinates);

			for (std::uint32_t ring = 1; ring != 0 && ring <= radius; ++ring)
			{
				MapMigPoint_MoveCursorUnwrapped(cursor, 4);

				for (std::uint32_t direction = 0; direction < 6; ++direction)
				{
					for (std::uint32_t step = 0; step < ring; ++step)
					{
						if (MapMigPoint_IsInsideMap(&cursor))
							explorePoint(static_cast<int>(cursor & 0xffffu), static_cast<int>(cursor >> 16));

						MapMigPoint_MoveCursorUnwrapped(cursor, direction);
					}
				}
			}
		}

		if (changed)
		{
			const auto extent = radius + extraExtent;
			// Retain Windows DWORD packing, including overflow outside the low WORD.
			const auto size = (extent * 2u) | (extent << 17);
			const auto x = (static_cast<std::uint32_t>(Read<std::uint16_t>(point, NC2Layout::MapCoordinatePairOffset::X)) - extent) & NXBasics::IntegerRange::UInt16Maximum;
			const auto y = static_cast<std::uint32_t>(Read<std::int16_t>(point, NC2Layout::MapCoordinatePairOffset::Y)) - extent;
			CCallbackManager::sTheObjectPtr->ExecuteCallback(0x0D, true, player, x | (y << 16), size);
		}

		return changed;
	}

	// Original function: FUN_0042479b.
	bool GameMap_Exploration_DoExploreAll(std::uint32_t player)
	{
		using namespace NC2Lifetime;

		if (player >= 16)
			return false;

		bool changed = false;
		const auto mask = static_cast<std::uint16_t>(1u << player);

		if ((gFullyExploredPlayers & mask) != 0)
			return false;

		for (std::int16_t y = 0; y < GameMap_GetHeight(); ++y)
		{
			for (std::int16_t x = 0; x < GameMap_GetWidth(); ++x)
			{
				const auto point = static_cast<std::uint16_t>(x) | (static_cast<std::uint32_t>(static_cast<std::uint16_t>(y)) << 16);
				auto* micro = GameMap_GetMapMicroPointPtr(&point);
				const auto seen = Read<std::uint16_t>(micro, NC2Layout::MapMicroPointOffset::ExplorationMask);

				if ((seen & mask) == 0)
				{
					Write<std::uint16_t>(micro, NC2Layout::MapMicroPointOffset::ExplorationMask, seen | mask);
					changed = true;
				}
			}
		}

		gFullyExploredPlayers |= mask;

		if (changed)
		{
			const auto size = static_cast<std::uint32_t>(GameMap_GetWidth()) | (static_cast<std::uint32_t>(GameMap_GetHeight()) << 16);
			CCallbackManager::sTheObjectPtr->ExecuteCallback(0x0D, true, player, 0, size);
		}

		return changed;
	}
}