#include "XTextEncodingPlatform.h"

#include <Windows.h>

namespace NXBasics::TextEncodingPlatform
{
	namespace
	{
		std::wstring Decode(const char* text, UINT page)
		{
			const int count = MultiByteToWideChar(page, 0, text, -1, nullptr, 0);

			if (count == 0)
				return { };

			std::wstring result(count, L'\0');

			if (!MultiByteToWideChar(page, 0, text, -1, result.data(), count))
				return { };

			result.pop_back();

			return result;
		}
	}

	std::wstring DecodeUtf8(const char* text)
	{

		return Decode(text, CP_UTF8);
	}

	std::wstring DecodeLegacy(const char* text, std::uint32_t codePage)
	{

		return Decode(text, codePage);
	}

	std::string EncodeUtf8(const wchar_t* text, std::size_t length)
	{
		const int count = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, text, static_cast<int>(length), nullptr, 0, nullptr, nullptr);

		if (count == 0)
			return { };

		std::string result(count, '\0');

		if (!WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, text, static_cast<int>(length), result.data(), count, nullptr, nullptr))
			return { };

		return result;
	}

	std::string Encode1252(const std::wstring& text)
	{
		std::string result(text.size(), '\0');
		BOOL substituted = FALSE;
		const int count = WideCharToMultiByte(1252, WC_NO_BEST_FIT_CHARS, text.data(), static_cast<int>(text.size()), result.data(), static_cast<int>(result.size()), nullptr, &substituted);

		if (!count || substituted)
			return { };

		result.resize(count);

		return result;
	}
}