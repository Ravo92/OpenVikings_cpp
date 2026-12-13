#pragma once

#include <cstdint>
#include <cstring>
#ifdef _WIN32
#include <Windows.h>
#include <objbase.h>
#else
#include <cerrno>
#include <sys/random.h>
#endif

namespace NRemaster::Platform
{
	// Map GUIDs store the first three fields in Windows little-endian memory order.
	inline bool GenerateGuid(std::uint8_t (&bytes)[16])
	{
#ifdef _WIN32
		GUID id{ };

		if (CoCreateGuid(&id) != S_OK)
			return false;

		std::memcpy(bytes, &id, sizeof(bytes));
#else
		std::size_t offset = 0;

		while (offset < sizeof(bytes))
		{
			const auto count = getrandom(bytes + offset, sizeof(bytes) - offset, 0);

			if (count < 0 && errno == EINTR)
				continue;

			if (count <= 0)
				return false;

			offset += count;
		}

		bytes[7] = (bytes[7] & 0x0f) | 0x40;
		bytes[8] = (bytes[8] & 0x3f) | 0x80;
#endif

		return true;
	}
}