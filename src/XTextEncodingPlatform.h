#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

namespace NXBasics::TextEncodingPlatform
{
	// Valid UTF-8 is decoded directly. Other inputs use the game's legacy code page.
	std::wstring DecodeUtf8(const char* text);
	std::wstring DecodeLegacy(const char* text, std::uint32_t codePage);
	std::string EncodeUtf8(const wchar_t* text, std::size_t length);
	// An empty result for nonempty input means at least one glyph is unavailable.
	std::string Encode1252(const std::wstring& text);
}

namespace NXBasics
{
	// Encode one Unicode scalar, including embedded NULs in length-delimited strings.
	bool AppendUtf8(std::string& result, std::uint32_t value);
}