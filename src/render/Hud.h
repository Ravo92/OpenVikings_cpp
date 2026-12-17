#pragma once

#include <algorithm>
#include <cstdint>

namespace NXBasics
{
	class CBitmap;
}

namespace NXSys2DApp
{
	bool IsRemasterHudBitmap(const NXBasics::CBitmap* bitmap);

	inline void CompositeHudPixel(std::uint32_t& background, std::uint32_t foreground)
	{
		const auto inverse = foreground >> 24;

		if (inverse == 255u)
		{

			return;
		}

		std::uint32_t result = (((background >> 24) * inverse) / 255u) << 24;

		for (int shift = 0; shift < 24; shift += 8)
		{
			result |= (std::min)(255u, ((foreground >> shift) & 255u) + (((background >> shift) & 255u) * inverse) / 255u) << shift;
		}

		background = result;
	}
}