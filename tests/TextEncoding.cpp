#include "XTextEncoding.h"

#include <cstdlib>
#include <cstring>

namespace
{
	void Check(bool condition)
	{
		if (!condition)
			std::abort();
	}
}

int main()
{
	using namespace NXBasics;

	Text_SetLegacyCodePage(1250);
	const char* czech = "P\xf8\xedli\x9a \x9elu\x9dou\xe8k\xfd k\xf9\xf2";
	Check(!Utf8_IsValid(czech));
	Check(Text_ToUtf8(czech) == u8"Příliš žluťoučký kůň");
	Check(Text_ToWide(czech) == L"Příliš žluťoučký kůň");

	Text_SetLegacyCodePage(1251);
	Check(Text_ToUtf8("\xcc\xe8\xf0") == u8"Мир");
	// The atlas stays Western even when the input file uses a Cyrillic code page.
	std::string atlas;
	Check(Text_TryEncode1252(L"café €", atlas) && atlas == "caf\xe9 \x80");
	Check(!Text_TryEncode1252(Text_ToWide("\xcc\xe8\xf0"), atlas) && atlas.empty());
	Check(!Text_TryEncode1252(L"\U0001F30A", atlas) && atlas.empty());
	Text_SetLegacyCodePage(1252);
	Check(Text_ToUtf8("caf\xe9 \x80") == u8"café €");

	const char* utf8 = u8"Řeka \U0001F30A \uFFFD";
	Check(Utf8_IsValid(utf8));
	const auto wide = Text_ToWide(utf8);
	Check(Text_FromWide(wide.data(), wide.size()) == utf8);
	Check(Text_ToWide(u8"\uFEFFŘeka") == L"Řeka");
	Check(Utf8_Encode(0x1F30A) == u8"\U0001F30A");
	Check(Utf8_Encode(0xD800).empty());
	Check(Utf8_Encode(0x110000).empty());
	Check(Utf8_Encode(0).empty());
	Check(Utf8_Encode(0x10FFFF) == "\xF4\x8F\xBF\xBF");
	Check(Text_FromWide(L"A\0č", 3) == std::string("A\0\xc4\x8d", 4));
	const wchar_t unpaired[] = { static_cast<wchar_t>(0xD800) };
	Check(Text_FromWide(unpaired, 1).empty());
	Check(Text_ToUtf8("\x81") == "\xc2\x81");
	Check(!Utf8_IsValid("\xC0\xAF"));
	Check(!Utf8_IsValid("\xED\xA0\x80"));
	Check(!Utf8_IsValid("\xF4\x90\x80\x80"));
	Check(!Utf8_IsValid("\xE2\x82"));

	char output[5];
	Text_Copy(output, sizeof(output), u8"čžř");
	Check(std::strcmp(output, u8"čž") == 0);
	Text_Copy(output, sizeof(output), u8"ačž");
	Check(std::strcmp(output, u8"ač") == 0);

	return 0;
}