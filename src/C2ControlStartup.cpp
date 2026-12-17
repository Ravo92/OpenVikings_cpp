#include "C2ControlStartup.h"

#include <iterator>

namespace NC2Logic
{
	// Original function: FUN_00406b4a
	void SGameControlStartupData::Reset()
	{
		*this = { };
	}

	std::int32_t SGameControlStartupData::LocalPlayerIndex() const
	{
		for (std::size_t index = 0; index < std::size(mPlayers); ++index)
		{
			if (mPlayers[index].networkPlayerId == mLocalNetworkPlayerId)
				return static_cast<std::int32_t>(index);
		}

		return 0;
	}
}