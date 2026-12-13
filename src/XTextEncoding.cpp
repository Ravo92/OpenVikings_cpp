#include "XTextEncoding.h"

#include "XTextEncodingPlatform.h"

#include <climits>
#include <cstring>

namespace NXBasics
{
	namespace
	{
		std::uint32_t legacyCodePage = 1252;
	}

	void Text_SetLegacyCodePage(std::uint32_t codePage)
	{
		legacyCodePage = codePage;
	}

	std::uint32_t Text_GetLegacyCodePage()
	{

		return legacyCodePage;
	}

	std::uint32_t Utf8_Decode(const char*& text)
	{
		const auto first = static_cast<unsigned char>(*text);

		if (first == 0)
			return 0;

		++text;

		if (first < 0x80)
			return first;

		const unsigned count = first >= 0xC2 && first <= 0xDF ? 1 : first >= 0xE0 && first <= 0xEF ? 2
		                                                        : first >= 0xF0 && first <= 0xF4   ? 3
		                                                                                           : 0;

		if (count == 0)
			return 0xFFFD;

		std::uint32_t value = first & (0x7Fu >> count);

		for (unsigned index = 0; index < count; ++index)
		{
			const auto byte = static_cast<unsigned char>(text[index]);

			if (byte < 0x80 || byte > 0xBF)
				return 0xFFFD;

			value = (value << 6) | (byte & 0x3F);
		}

		if ((count == 1 && value < 0x80) || (count == 2 && value < 0x800) || (count == 3 && value < 0x10000) || value > 0x10FFFF || (value >= 0xD800 && value <= 0xDFFF))
			return 0xFFFD;

		text += count;

		return value;
	}

	bool Utf8_IsValid(const char* text)
	{
		if (text == nullptr || *text == 0)
			return true;

		while (*text)
		{
			const auto* start = text;

			if (Utf8_Decode(text) == 0xFFFD && text - start == 1)
				return false;
		}

		return true;
	}

	std::string Text_FromWide(const wchar_t* text, std::size_t length)
	{
		if (text == nullptr || length == 0 || length > INT_MAX)
			return { };

		return TextEncodingPlatform::EncodeUtf8(text, length);
	}

	std::wstring Text_ToWide(const char* text)
	{
		if (text == nullptr || *text == 0)
			return { };

		auto result = Utf8_IsValid(text) ? TextEncodingPlatform::DecodeUtf8(text) : TextEncodingPlatform::DecodeLegacy(text, legacyCodePage);

		if (!result.empty() && result.front() == 0xFEFF)
			result.erase(0, 1);

		return result;
	}

	bool Text_TryEncode1252(const std::wstring& text, std::string& bytes)
	{
		bytes.clear();

		if (text.empty())
			return true;

		if (text.size() > INT_MAX)
			return false;

		// One byte per character. Reject substitutions so unsupported text goes
		// through Unicode shaping instead of selecting unrelated atlas glyphs.
		bytes = TextEncodingPlatform::Encode1252(text);

		return !bytes.empty();
	}

	std::string Text_ToUtf8(const char* text)
	{
		if (text == nullptr)
			return { };

		if (Utf8_IsValid(text))
		{
			if (std::strncmp(text, "\xEF\xBB\xBF", 3) == 0)
				text += 3;

			return text;
		}

		const auto wide = Text_ToWide(text);

		return Text_FromWide(wide.data(), wide.size());
	}

	bool AppendUtf8(std::string& result, std::uint32_t value)
	{
		if (value > 0x10FFFF || (value >= 0xD800 && value <= 0xDFFF))
			return false;

		if (value < 0x80)
		{
			result += static_cast<char>(value);
			return true;
		}

		const int trailing = value < 0x800 ? 1 : value < 0x10000 ? 2
		                                                         : 3;
		const auto prefix = trailing == 1 ? 0xC0 : trailing == 2 ? 0xE0
		                                                         : 0xF0;
		result += static_cast<char>(prefix | (value >> (6 * trailing)));

		for (int shift = (trailing - 1) * 6; shift >= 0; shift -= 6)
		{
			result += static_cast<char>(0x80 | ((value >> shift) & 0x3F));
		}

		return true;
	}

	std::string Utf8_Encode(std::uint32_t character)
	{
		std::string result;

		if (character != 0)
			AppendUtf8(result, character);

		return result;
	}

	std::size_t Utf8_PrefixBytes(const char* text, std::size_t capacity)
	{
		const char* cursor = text;
		std::size_t result = 0;

		while (*cursor != 0)
		{
			Utf8_Decode(cursor);
			const auto length = static_cast<std::size_t>(cursor - text);

			if (length > capacity)
				break;

			result = length;
		}

		return result;
	}

	std::size_t Utf8_Previous(const char* text, std::size_t position)
	{
		if (position == 0)
			return 0;

		--position;

		while (position != 0 && (static_cast<unsigned char>(text[position]) & 0xC0) == 0x80)
			--position;

		return position;
	}

	std::size_t Utf8_Next(const char* text, std::size_t position)
	{
		const char* cursor = text + position;
		Utf8_Decode(cursor);

		return static_cast<std::size_t>(cursor - text);
	}

	void Text_Copy(char* destination, std::size_t capacity, const char* text)
	{
		if (destination == nullptr || capacity == 0)
		{

			return;
		}

		const auto normalized = Text_ToUtf8(text);
		const auto count = Utf8_PrefixBytes(normalized.c_str(), capacity - 1);
		std::memmove(destination, normalized.data(), count);
		std::memset(destination + count, 0, capacity - count);
	}
}