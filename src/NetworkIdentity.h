#pragma once

#include <array>
#include <cstdint>

using NetworkPlayerId = std::uint32_t;

#ifdef _WIN32
#include <guiddef.h>
using NetworkGuid = GUID;
#else
struct NetworkGuid
{
	std::uint32_t Data1;
	std::uint16_t Data2, Data3;
	std::uint8_t Data4[8];
};
#endif
static_assert(sizeof(NetworkGuid) == 16);

namespace NNetwork
{
	inline constexpr std::uint32_t MaximumNetworkPlayers = 10;
	// Protocol 15 also requires workforce selection before native profession setup.
	inline constexpr std::uint32_t NetworkProtocolVersion = 15;

	// Worker-owned, session-local measurements; never part of game/save layouts.
	struct ModernConnectionQuality
	{
		std::array<std::uint32_t, 60> samples{ }; // Chronological RTTs; UINT32_MAX marks a timed-out probe.
		std::uint32_t count = 0, latency = 0, jitter = 0, age = UINT32_MAX;
		bool measured = false, pending = false;
	};

	struct SSessionSummary
	{
		wchar_t* name;
		NetworkGuid instance;
	};

	static_assert(sizeof(SSessionSummary) == (sizeof(void*) == 8 ? 24 : 20));
}