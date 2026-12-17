#pragma once

#include <string>
#include <string_view>

namespace NRemaster::Platform
{
	// The shell removes quotes, but the game uses them to distinguish strings from integers.
	inline std::string GameCommandLine(int argc, const char* const* argv)
	{
		std::string result;

		for (int index = 1; index < argc; ++index)
		{
			if (index > 1)
				result += ' ';

			const std::string_view argument(argv[index]);
			const auto colon = argument.find(':');

			if (colon == argument.npos)
			{
				result += argument;
				continue;
			}

			const auto value = argument.substr(colon + 1);
			auto digits = value;

			if (!digits.empty() && (digits.front() == '-' || digits.front() == '+'))
				digits.remove_prefix(1);

			if (value.empty() || value.front() == '"' || (!digits.empty() && digits.find_first_not_of("0123456789") == digits.npos))
			{
				result += argument;
				continue;
			}

			result += argument.substr(0, colon + 1);
			result += '"';
			result += value;
			result += '"';
		}

		return result;
	}
}