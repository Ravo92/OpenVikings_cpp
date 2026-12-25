#pragma once

#include <cstdint>
#include <string>

namespace NXBasics
{
	class CBitmap;
	struct SColorRGB;
	// Remaster-only rendering; no members are added to serialized CFont/CBitmap.
	void UnicodeFont_FinishFrame();
	bool Font_TryLegacyText(const void* font, const char* text, std::string& legacy);
	std::int32_t UnicodeFont_Measure(const void* font, const char* text, bool height, std::int32_t wrapWidth = 0);
	std::int32_t UnicodeFont_CursorPosition(const void* font, const char* text, std::uint32_t bytePosition);
	std::uint32_t UnicodeFont_BlendPixel32(std::uint32_t background, std::uint32_t ink, std::uint32_t alpha);
	bool UnicodeFont_Print(const void* font, CBitmap* bitmap, const SColorRGB* color, std::int32_t x, std::int32_t y, const char* text, std::int32_t wrapWidth = 0);
}