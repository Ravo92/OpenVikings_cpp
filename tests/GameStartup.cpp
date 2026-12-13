#include "C2ControlStartup.h"
#include "MainMenuGuiManager.h"
#include "SwitchIdentifiers.h"

#include <cstring>

int main()
{
	using namespace SwitchIds::GameStartupMode;
	NC2MainMenuGuiManager::SMenuLobbyStorage lobby{ };
	lobby.mode = 1;
	lobby.difficulty = 2;
	lobby.mapGuid.bytes[0] = 0xab;
	lobby.mapGuid.bytes[15] = 0x73;
	lobby.fixedPlayerColors = 1;
	lobby.players[3] = { 7, 1, 0, 5 };
	lobby.players[15] = { 11, 2, 0, 8 };

	const auto local = lobby.BuildStartup(SkirmishMap, 7);

	if (local.mMode != SkirmishMap || local.mPlayers[3].colorId != 5 || local.mDifficultyLevel != 2 || local.LocalPlayerIndex() != 3)
		return 1;

	const auto network = lobby.BuildStartup(MultiplayerMap, 11);

	if (network.LocalPlayerIndex() != 15 || network.mPlayers[3].networkPlayerId != 7 || network.mPlayers[15].type != 2 ||
	    network.mPlayers[3].colorId != 3 || network.mPlayers[15].colorId != 9 || network.mDifficultyLevel != 2 ||
	    !network.mMultiplayerMapGuid.IsEqualTo(lobby.mapGuid))
		return 2;

	lobby.mode = 2;
	lobby.fixedPlayerColors = 0;
	auto resume = lobby.BuildStartup(MultiplayerContinue, 7);

	if (resume.mMode != MultiplayerContinue || resume.LocalPlayerIndex() != 3 || resume.mPlayers[15].colorId != 8 ||
	    resume.mMultiplayerMapGuid.IsValid() || resume.mDifficultyLevel != 0)
		return 3;

	resume.mLocalNetworkPlayerId = 42;

	if (resume.LocalPlayerIndex() != 0)
		return 4;

	resume.Reset();
	const NC2Logic::SGameControlStartupData empty{ };

	if (std::memcmp(&resume, &empty, sizeof(empty)) != 0 || !network.mMultiplayerMapGuid.IsEqualTo(lobby.mapGuid))
		return 5;

	return 0;
}