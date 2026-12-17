#pragma once

#include "NetworkIdentity.h"

namespace NNetwork
{
	struct SRemotePlayer
	{
		NetworkPlayerId playerId;
		const wchar_t* playerName;
		bool isHost;
	};

	using RemotePlayers = std::array<SRemotePlayer, MaximumNetworkPlayers>;
	// Names are borrowed until the next session update.
	std::uint32_t Network_GetRemotePlayers(RemotePlayers& players);
	bool Network_GetConnectionQuality(NetworkPlayerId playerId, ModernConnectionQuality& quality);
#ifdef _WIN32
	inline constexpr bool HasTransport = true;
	bool Network_GetPlayerName(NetworkPlayerId playerId, char* destination);
	bool Network_IsHost();
	bool Network_IsInSession();
#else
	inline constexpr bool HasTransport = false;

	// Offline games have no host role, remote identities or active transport.
	inline constexpr bool Network_GetPlayerName(NetworkPlayerId, char*)
	{

		return false;
	}

	inline constexpr bool Network_IsHost()
	{

		return false;
	}

	inline constexpr bool Network_IsInSession()
	{

		return false;
	}
#endif
	void ConvertNetworkWideToUtf8(char* destination, const wchar_t* source, std::int32_t capacity);
	void Network_LogMenuError(const char* text);
	bool Network_SendText(std::uint16_t type, const char* text);
	char* Network_GetCallsign();
	void Network_SetCallsign(const char* callsign);
	std::int32_t Network_GetCallsignBufferSize();
	void Network_ShutDown();
	void Network_InitializeCallsign();
}