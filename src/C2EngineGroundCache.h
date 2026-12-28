#pragma once

#include "XBasicTypes.h"
#include <cstdint>
#include <vector>

namespace NXBasics
{
	class CBitmap;
}

namespace NC2E2
{
	enum class EGroundLayer
	{
		Original,
		Base,
		Lighting,
		Overlays,
		ViewportEdge,
		OverlayPatch
	};

	struct SGroundPass
	{
		EGroundLayer layer = EGroundLayer::Original;
		bool hasOverlays = false, hasMask = false;
		int overlayHeight = 0, quadHeight = 0;
		const char* profileLayer = nullptr;
		NXBasics::SRectangle patch{ 0, 0, 0, 0 };
		std::uint32_t drawn = 0, masked = 0, overlays = 0;
		NXBasics::SRectangle changed{ 0, 0, 0, 0 };
	};

	void Display_RenderGroundLayer(void* display, int worldX, int worldY, NXBasics::CBitmap* bitmap, SGroundPass& pass);
	bool Display_PreloadGroundPages(void* display, const char* stage);
	void Display_ResetGroundCache(void* display);
	void Display_InvalidateGroundPoint(const std::int16_t* point, bool overlaysOnly);
	void Display_InvalidateGroundLight(void* display, const std::int16_t* rectangle);

	struct SGroundUsage
	{
		std::uint64_t reused = 0;
		std::vector<NXBasics::SRectangle> regions;
		bool verify = false, copied = false;
	};

	bool Display_CopyGroundPages(void* display, int worldX, int worldY, NXBasics::CBitmap* bitmap, bool scroll, SGroundUsage& usage);
}