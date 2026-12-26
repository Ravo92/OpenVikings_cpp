#include "XUnicodeFont.h"
#include "render/SpriteSubmission.h"
#include "render/TextRaster.h"
#include "XBitmap.h"
#include "XFontMetrics.h"
#include "XFont.h"
#include "XPalette.h"
#include "XTextEncoding.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <list>
#include <new>
#include <utility>

namespace NXBasics
{
	bool Font_TryLegacyText(const void* font, const char* text, std::string& legacy)
	{
		legacy.clear();

		if (font == nullptr || text == nullptr)
			return true;

		// ASCII is identical in UTF-8 and Windows-1252. Keep the existing
		// decoder for all other text, including BOMs and legacy code pages.
		const char* end = text;

		while (*end && static_cast<unsigned char>(*end) < 128)
		{
			++end;
		}

		if (!*end)
		{
			legacy.assign(text, end);
		}
		else if (!Text_TryEncode1252(Text_ToWide(text), legacy))
		{
			return false;
		}

		if (legacy.empty())
			return true;

		const void* manager;
		std::memcpy(&manager, static_cast<const std::byte*>(font) + FontStorageOffset::BobManager, sizeof(manager));

		for (const auto value : legacy)
		{
			const auto byte = static_cast<unsigned char>(value);

			if (byte > 32 && byte != '_' && (manager == nullptr || BobManager_GetBobAreaRectanglePtr(manager, byte - 32u) == nullptr))
				return false;
		}

		return true;
	}

	namespace
	{
		using NRemaster::Rendering::STextRaster;

		// Keep only the working set. Sprite submissions take their own copy
		// of glyph coverage, so old layouts can expire at frame boundaries.
		std::list<STextRaster> currentRasters, previousRasters;

		int FontSize(const void* font)
		{
			int height = 10;

			if (font != nullptr)
				std::memcpy(&height, static_cast<const std::byte*>(font) + FontStorageOffset::Height, sizeof(height));

			return (std::clamp)(height, 6, 72);
		}

		const STextRaster* GetRaster(const void* font, const char* text, int wrap)
		{
			auto wide = Text_ToWide(text);

			if (wide.empty() || wide.size() > 32768)
				return nullptr;

			const int size = FontSize(font);
			wrap = (std::clamp)(wrap, 0, 8192);

			for (auto* cache : { &currentRasters, &previousRasters })
			{
				for (auto entry = cache->begin(); entry != cache->end(); ++entry)
				{
					if (entry->size == size && entry->wrap == wrap && entry->text == wide)
					{
						currentRasters.splice(currentRasters.begin(), *cache, entry);

						return &currentRasters.front();
					}
				}
			}

			STextRaster raster;
			raster.text = std::move(wide);
			raster.size = size;
			raster.wrap = wrap;

			try
			{
				if (!NRemaster::Rendering::RasterizeText(raster))
					return nullptr;

				currentRasters.push_front(std::move(raster));
			}
			catch (const std::bad_alloc&)
			{
				return nullptr;
			}

			return &currentRasters.front();
		}
	}

	void UnicodeFont_FinishFrame()
	{
		previousRasters.clear();
		previousRasters.swap(currentRasters);
	}

	std::int32_t UnicodeFont_Measure(const void* font, const char* text, bool height, std::int32_t wrapWidth)
	{
		const auto* raster = GetRaster(font, text, wrapWidth);

		return raster == nullptr ? 0 : height ? raster->lineHeight
		                                      : raster->advance;
	}

	std::int32_t UnicodeFont_CursorPosition(const void* font, const char* text, std::uint32_t bytePosition)
	{
		const auto* raster = GetRaster(font, text, 0);

		if (raster == nullptr)
			return 0;

		const std::string prefix(text, Utf8_PrefixBytes(text, bytePosition));
		const auto position = Text_ToWide(prefix.c_str()).size();

		return position < raster->carets.size() ? static_cast<std::int32_t>(std::lround(raster->carets[position])) : raster->advance;
	}

	std::uint32_t UnicodeFont_BlendPixel32(std::uint32_t background, std::uint32_t ink, std::uint32_t alpha)
	{
		const auto channel = [background, ink, alpha](unsigned shift)
		{

			return ((((ink >> shift) & 255u) * alpha + ((background >> shift) & 255u) * (255u - alpha) + 127u) / 255u) << shift;
		};

		return (background & 0xFF000000u) | channel(16) | channel(8) | channel(0);
	}

	bool UnicodeFont_Print(const void* font, CBitmap* bitmap, const SColorRGB* color, std::int32_t x, std::int32_t y, const char* text, std::int32_t wrapWidth)
	{
		if (bitmap == nullptr || font == nullptr || text == nullptr)
			return false;

		const auto* raster = GetRaster(font, text, wrapWidth);

		if (raster == nullptr)
			return false;

		SColorRGB ink(255, 255, 255);

		if (color != nullptr)
		{
			ink = *color;
		}
		else
		{
			const CPalette* palette;
			std::memcpy(&palette, static_cast<const std::byte*>(font) + FontStorageOffset::Palette, sizeof(palette));

			if (palette != nullptr)
			{
				ink = palette->GetColor(255);
			}
		}

		const auto& rectangle = bitmap->GetRectangle();
		const auto left = static_cast<std::int64_t>(x) - raster->left, top = static_cast<std::int64_t>(y) - raster->top;

		if (raster->width <= 0 || raster->height <= 0 || left >= rectangle.width || top >= rectangle.height || left + raster->width <= 0 || top + raster->height <= 0)
			return true;

		const SRectangle placed(static_cast<int>(left), static_cast<int>(top), raster->width, raster->height);

		if constexpr (NRemaster::Rendering::HasHardwareSprites)
		{
			if (NRemaster::Rendering::SubmitHardwareUnicodeText(bitmap, placed, raster->pixels.data(), ink))
				return true;
		}

		NRemaster::Rendering::PrepareCpuAccess(bitmap, __FUNCTION__);
		const auto packedInk = ink.GetGolorsAsLong();
		const int depth = bitmap->GetDepth();

		for (int row = 0; row < raster->height; ++row)
		{
			const auto destinationY = static_cast<std::int64_t>(y) + row - raster->top;

			if (destinationY < 0 || destinationY >= rectangle.height)
				continue;

			for (int column = 0; column < raster->width; ++column)
			{
				const auto destinationX = static_cast<std::int64_t>(x) + column - raster->left;

				if (destinationX < 0 || destinationX >= rectangle.width)
					continue;

				const unsigned alpha = raster->pixels[static_cast<std::size_t>(row) * raster->width + column] & 255u;

				if (alpha == 0)
					continue;

				const int px = static_cast<int>(destinationX), py = static_cast<int>(destinationY);
				// Blend BGRX directly and let Draw_SetPixel handle lower depths.

				if (depth == 2)
				{
					auto* pixel = static_cast<std::uint32_t*>(bitmap->GetUnclippedPixelPtr(px, py));

					if (pixel == nullptr)
						continue;

					*pixel = UnicodeFont_BlendPixel32(*pixel, packedInk, alpha);
				}
				else if (alpha >= 128)
				{
					bitmap->Draw_SetPixel(px, py, ink);
				}
			}
		}

		return true;
	}
}