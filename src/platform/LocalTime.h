#pragma once

#include <chrono>
#include <ctime>

namespace NRemaster::Platform
{
	struct STimestamp
	{
		unsigned year, month, day, hour, minute, second, milliseconds;
	};

	inline STimestamp LocalTimestamp()
	{
		using namespace std::chrono;
		const auto now = system_clock::now();
		const auto whole = floor<seconds>(now);
		const std::time_t value = system_clock::to_time_t(whole);
		std::tm local{ };
#ifdef _WIN32

		if (localtime_s(&local, &value) != 0)
#else

		if (!localtime_r(&value, &local))
#endif
			return { };

		return { static_cast<unsigned>(local.tm_year + 1900), static_cast<unsigned>(local.tm_mon + 1),
		         static_cast<unsigned>(local.tm_mday), static_cast<unsigned>(local.tm_hour),
		         static_cast<unsigned>(local.tm_min), static_cast<unsigned>(local.tm_sec),
		         static_cast<unsigned>(duration_cast<milliseconds>(now - whole).count()) };
	}
}