#pragma once

#include <cstdint>
#ifdef _WIN32
#include <Windows.h>
#include <timeapi.h>
#else
#include <chrono>
#endif

namespace NRemaster::Platform
{
	// Game timers use unsigned subtraction across the 32-bit tick rollover.
	inline std::uint32_t Milliseconds()
	{
#ifdef _WIN32
		return ::timeGetTime();
#else
		using namespace std::chrono;

		return static_cast<std::uint32_t>(duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count());
#endif
	}
}