#include "XBitmap.h"
#include "XBobManager.h"
#include "XFont.h"
#include "XFontMetrics.h"
#include "XTextEncoding.h"
#include "XUnicodeFont.h"

#include <cstring>

int main()
{
	using namespace NXBasics;
	// A single accented Western glyph should still use the original atlas.
	alignas(CFont) std::byte font[sizeof(CFont)]{ };
	const int size = 18;
	std::memcpy(font + FontStorageOffset::Height, &size, sizeof(size));
	const std::uint32_t glyph[]{ 1, 0, 0, 9, 15, 0 };
	CBobManager atlas(0xe9 - 32, 1, glyph, sizeof(glyph), nullptr, 0, nullptr, 0);
	auto* manager = &atlas;
	std::memcpy(font + FontStorageOffset::BobManager, &manager, sizeof(manager));
	const char* text = u8"Příliš žluťoučký kůň";
	std::string legacy;

	if (!Font_TryLegacyText(font, u8"é _", legacy) || legacy != "\xe9 _" || Font_TryLegacyText(font, text, legacy))
		return 1;

	const int width = Font_GetPixelWidth(font, text);
	const int height = Font_GetPixelHeight(font, text);

	if (width <= 0 || height <= 0 || UnicodeFont_Measure(font, text, true, width / 2) <= height)
		return 2;

	if (UnicodeFont_CursorPosition(font, text, 1) != UnicodeFont_CursorPosition(font, text, 2) ||
	    UnicodeFont_CursorPosition(font, text, 3) <= UnicodeFont_CursorPosition(font, text, 2))
		return 3;

	Text_SetLegacyCodePage(1250);

	if (Font_GetPixelWidth(font, "P\xf8\xedli\x9a \x9elu\x9dou\xe8k\xfd k\xf9\xf2") != width)
		return 4;

	CBitmap bitmap(width, height, 2);
	bitmap.Fill(0xff000000u);

	if (!UnicodeFont_Print(font, &bitmap, nullptr, 0, 0, text))
		return 5;

	for (int y = 0; y < height; ++y)
	{
		for (int x = 0; x < width; ++x)
		{
			if ((bitmap.Draw_GetPixel_Long(x, y) & 0x00ffffff) != 0)
				return 0;
		}
	}

	return 6;
}