#pragma once

#include <cstdint>
#include <limits>
#include <string>
#include <vector>

namespace NRemaster::Rendering
{
	struct STextRaster
	{
		std::wstring text;
		int size = 0;
		int wrap = 0;

		int width = 0, height = 0;
		int advance = 0, lineHeight = 0;
		int left = 0, top = 0;
		std::vector<std::uint32_t> pixels;
		std::vector<float> carets;

		bool ValidDimensions() const
		{

			// Cairo takes a signed byte stride and Windows bitmaps use a DWORD size.

			if (width <= 0 || height <= 0 || width > (std::numeric_limits<int>::max)() / 4)
				return false;

			const auto count = static_cast<std::uint64_t>(width) * height;

			return count <= pixels.max_size() && count <= (std::numeric_limits<std::uint32_t>::max)() / sizeof(std::uint32_t);
		}
	};

	// The backend fills metrics, low-byte coverage and one caret per wide code unit plus the end.
	bool RasterizeText(STextRaster& raster);
}