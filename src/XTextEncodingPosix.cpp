#include "XTextEncodingPlatform.h"
#include "XTextEncoding.h"

#include <cerrno>
#include <cstring>
#include <iconv.h>
#include <memory>

namespace NXBasics::TextEncodingPlatform
{
	namespace
	{
		static_assert(sizeof(wchar_t) == 4, "Linux wide strings hold Unicode scalars");

		using Converter = std::unique_ptr<void, decltype(&iconv_close)>;

		Converter OpenConverter(const char* to, const char* from)
		{
			const auto handle = iconv_open(to, from);

			return Converter(handle == reinterpret_cast<iconv_t>(-1) ? nullptr : handle, iconv_close);
		}
	}

	std::wstring DecodeUtf8(const char* text)
	{
		std::wstring result;

		while (*text)
			result += static_cast<wchar_t>(Utf8_Decode(text));

		return result;
	}

	std::wstring DecodeLegacy(const char* text, std::uint32_t codePage)
	{
		// The engine uses Windows single-byte code pages 1250, 1251 and 1252.
		const auto page = "CP" + std::to_string(codePage);
		auto remaining = std::strlen(text);
		std::wstring result(remaining, L'\0');
		auto converter = OpenConverter("WCHAR_T", page.c_str());

		if (!converter)
			return { };

		auto* input = const_cast<char*>(text);
		auto* output = reinterpret_cast<char*>(result.data());
		auto available = result.size() * sizeof(wchar_t);

		while (iconv(converter.get(), &input, &remaining, &output, &available) == static_cast<std::size_t>(-1))
		{
			if (errno != EILSEQ || remaining == 0 || available < sizeof(wchar_t))
				return { };
			// Windows preserves undefined CP125x bytes as their corresponding control codes.
			const wchar_t value = static_cast<unsigned char>(*input++);
			--remaining;
			std::memcpy(output, &value, sizeof(value));
			output += sizeof(value);
			available -= sizeof(value);
		}

		result.resize(result.size() - available / sizeof(wchar_t));

		return result;
	}

	std::string EncodeUtf8(const wchar_t* text, std::size_t length)
	{
		std::string result;
		result.reserve(length);

		for (std::size_t i = 0; i < length; ++i)
		{
			if (!AppendUtf8(result, static_cast<std::uint32_t>(text[i])))
				return { };
		}

		return result;
	}

	std::string Encode1252(const std::wstring& text)
	{
		std::string result(text.size(), '\0');
		auto converter = OpenConverter("CP1252", "WCHAR_T");

		if (!converter)
			return { };

		auto* input = reinterpret_cast<char*>(const_cast<wchar_t*>(text.data()));
		auto* output = result.data();
		auto remaining = text.size() * sizeof(wchar_t);
		auto available = result.size();

		if (iconv(converter.get(), &input, &remaining, &output, &available) != 0 || remaining)
			return { };

		result.resize(result.size() - available);

		return result;
	}
}