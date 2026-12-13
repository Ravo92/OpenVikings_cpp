#pragma once

#include <cstdint>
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

			return width > 0 && width <= 8192 && height > 0 && height <= 4096 &&
			       static_cast<std::uint64_t>(width) * height <= 4u * 1024u * 1024u;
		}
	};

	// The backend fills metrics, low-byte coverage and one caret per wide code unit plus the end.
	bool RasterizeText(STextRaster& raster);
}