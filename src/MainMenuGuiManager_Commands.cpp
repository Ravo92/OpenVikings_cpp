#include "NetworkSessionAccess.h"
#include "SkirmishMenu.h"
#include "GameSetupMenu.h"
#include "GameSetupSettings.h"
#include "C2CampaignStaticDataManager.h"
#include "C2CleanMapsManager.h"
#include "C2ControlStartup.h"
#include "C2LifetimeAccess.h"
#include "C2LifetimeGlobals.h"
#include "C2ObjectLayout.h"
#include "C2RuntimeConstants.h"
#include "C2SavegamesManager.h"
#include "GameMedia.h"
#include "GameProfile.h"
#include "GuiToolsBase.h"
#include "MainMenuGuiManager.h"
#include "MasterControlProgram.h"
#include "MasterPropertyManager.h"

#include "SwitchIdentifiers.h"
#include "X2DApplication.h"
#include "XBTokenList.h"
#include "XCrtFileAccess.h"
#include "XFile.h"
#include "XFileAccess.h"
#include "XIniFileReader.h"
#include "XMKeyManager.h"
#include "XNumericConstants.h"
#include "XTextEncoding.h"

#include <cstring>
#include <iterator>

namespace
{
	using namespace NC2Lifetime;
	// Complete Windows token table 004F7E58..004F7E77 and state 005694E8..005694EF.
	const NXBasics::SToken gMultiplayerMapTokens[] = {
		{ "playeroption", SwitchIds::CampaignMenuToken::Playeroption }, { "playerhideinmenu", SwitchIds::CampaignMenuToken::Playerhideinmenu }, { "playerfixcolors", SwitchIds::CampaignMenuToken::Playerfixcolors }, { nullptr, 0 }
	};

	struct SMultiplayerMapTokenState
	{
		const NXBasics::SToken* table;
		std::uint32_t flags;
	};

	SMultiplayerMapTokenState gMultiplayerMapTokenState{ };
	// Complete Windows static region 005694F0..00569504; Mac names it lastKeysBuffer.
	char lastKeysBuffer[21]{ };
	static_assert(sizeof(gMultiplayerMapTokens) == 4 * sizeof(NXBasics::SToken));
	static_assert(sizeof(SMultiplayerMapTokenState) == (sizeof(void*) == 8 ? 16 : 8));

	// Original function: FUN_004d8454; empty token-list exit callback.
	int __cdecl DestroyMultiplayerMapTokenList()
	{

		return 0;
	}

}

// Original function: FUN_004db0d1.
bool __fastcall MainMenuGuiManagerPrimaryMessageHandlerElement_XGui_BE_Message_Handle(void* element, void* unusedEdx, std::uint32_t message, std::uint32_t key, std::uintptr_t characterPayload, std::uintptr_t param3Payload, std::uintptr_t param4Payload)
{
	const auto character = static_cast<std::uint32_t>(characterPayload);
	const auto param3 = static_cast<std::uint32_t>(param3Payload);
	const auto param4 = static_cast<std::uint32_t>(param4Payload);
	using NC2MainMenuGuiManager::CGuiManager;

	if (message != 0x200)
		return true;

	if (NRemaster::GameSetup::Menu::HandleDropdownKey(*CGuiManager::sTheObjectPtr, key))
		return true;

	if ((NC2Lifetime::Read<std::uint32_t>(NXSysKeyManager::CKeyManager::sTheObjectPtr, NC2Layout::KeyManagerOffset::ModifierFlags) & 2) != 0 && key == 0x56)
	{
		char buffer[100];

		if (NXSys2DApp::CApplication::CopyClipboardText(buffer, sizeof(buffer)))
		{
			const char* cursor = buffer;

			while (*cursor != 0)
				CGuiManager::sTheObjectPtr->StringInput_HandleKeys(0, NXBasics::Utf8_Decode(cursor));
		}

		return true;
	}

	if (CGuiManager::sTheObjectPtr->StringInput_HandleKeys(key, character) || character == 0 || character >= 128)
		return true;

	const char value = static_cast<char>(character);
	std::memmove(lastKeysBuffer + 1, lastKeysBuffer, 19);
	lastKeysBuffer[20] = '\0';
	lastKeysBuffer[0] = value;

	if (NC2Logic::gCampaignStaticDataManager == nullptr || CGuiManager::sTheObjectPtr->currentScreen != SwitchIds::MainMenuScreen::CampaignMap)
		return true;
	// Windows compares case-sensitive prefixes of the newest-first history.
	const char* codes[] = { "esao", "lekaro", "lesniztahcs", "lepmet", "aipmylo", "oarahp", "sitnalta" };
	bool matched = false;

	for (std::uint32_t index = 0; index < 7; ++index)
	{
		if (std::strncmp(lastKeysBuffer, codes[index], std::strlen(codes[index])) == 0)
		{
			NC2Logic::gCampaignStaticDataManager->CampaignSubMission_DoAllow(3, 20 + index * 10, true);
			matched = true;
		}
	}

	if (std::strncmp(lastKeysBuffer, "sursemag", 8) == 0)
	{
		for (std::uint32_t mission = 20; mission <= 80; mission += 10)
		{
			NC2Logic::gCampaignStaticDataManager->CampaignSubMission_DoAllow(3, mission, true);
		}

		matched = true;
	}

	if (matched)
	{
		NC2GuiToolsBase::FXTool_Chat();
		CGuiManager::sTheObjectPtr->Screen_UpdateGui();
		lastKeysBuffer[0] = '\0';
	}

	return true;
}

namespace NC2MainMenuGuiManager
{
	using namespace NC2Lifetime;

	void CGuiManager::Network_SendLobbyData()
	{
		if constexpr (NNetwork::HasTransport)
			Network_BroadcastLobbyData();
	}

	// Original function: FUN_004d7e5d
	void CGuiManager::Network_AssignSelectedPlayer(std::uint32_t slot)
	{
		const auto player = networkPlayers.selectedPlayerId;

		if (slot >= std::size(lobbyData.players) || player == 0 || (lobbyData.players[slot].options & 2) == 0)
		{

			return;
		}

		for (std::uint32_t index = 0; index < std::size(lobbyData.players); ++index)
		{
			auto& entry = lobbyData.players[index];

			if (entry.networkPlayerId != player)
				continue;

			entry.networkPlayerId = 0;
			entry.type = 0;

			if (lobbyData.savegameId == 0)
				entry.color = lobbyData.fixedPlayerColors != 0 ? SMenuLobbyStorage::FixedPlayerColor(index) : 0u;

			if (index != slot && (entry.options & 4) != 0)
			{
				if (lobbyData.savegameId == 0)
					entry.color = lobbyData.fixedPlayerColors != 0 ? SMenuLobbyStorage::FixedPlayerColor(index) : Network_FindNextPlayerColor(NXBasics::IntegerRange::UInt32Maximum);

				entry.type = 2;
			}
		}

		auto& entry = lobbyData.players[slot];
		entry.type = 0;

		if (lobbyData.savegameId == 0)
			entry.color = lobbyData.fixedPlayerColors != 0 ? SMenuLobbyStorage::FixedPlayerColor(slot) : Network_FindNextPlayerColor(NXBasics::IntegerRange::UInt32Maximum);

		entry.networkPlayerId = player;
		entry.type = 1;
		Screen_UpdateGui();
		Network_SendLobbyData();
	}

	// Original function: FUN_004d7f7e.
	void CGuiManager::Network_ChangePlayerType(std::uint32_t slot)
	{
		if (slot >= std::size(lobbyData.players))
			return;

		auto& entry = lobbyData.players[slot];
		const auto type = entry.type;
		const auto flags = entry.options;

		if (type == 1)
		{
			bool changed = false;

			if ((flags & 4) != 0)
			{
				entry.type = 2;
				entry.networkPlayerId = 0;
				changed = true;
			}

			if ((flags & 1) != 0)
			{
				entry.type = 0;
				entry.networkPlayerId = 0;
				changed = true;
			}

			if (!changed)
				return;
		}
		else if (type == 2)
		{
			if ((flags & 1) == 0)
				return;

			entry.type = 0;
			entry.networkPlayerId = 0;
		}
		else
		{
			if ((flags & 4) == 0)
			{

				return;
			}

			if (lobbyData.savegameId == 0)
				entry.color = lobbyData.fixedPlayerColors != 0 ? SMenuLobbyStorage::FixedPlayerColor(slot) : Network_FindNextPlayerColor(NXBasics::IntegerRange::UInt32Maximum);

			entry.type = 2;
			entry.networkPlayerId = 0;
		}

		Screen_UpdateGui();
		Network_SendLobbyData();
	}

	// Original function: FUN_004d804f.
	void CGuiManager::Network_ChangePlayerColor(std::uint32_t slot)
	{
		if (slot >= std::size(lobbyData.players) || lobbyData.savegameId != 0)
		{

			return;
		}

		const auto color = lobbyData.fixedPlayerColors != 0 ? SMenuLobbyStorage::FixedPlayerColor(slot) : Network_FindNextPlayerColor(lobbyData.players[slot].color);
		lobbyData.players[slot].color = color;
		Screen_UpdateGui();
		Network_SendLobbyData();
	}

	// Original function: FUN_004d80a7; a full cycle returns color zero.
	std::uint32_t CGuiManager::Network_FindNextPlayerColor(std::uint32_t color) const
	{
		const auto stop = color == NXBasics::IntegerRange::UInt32Maximum ? 9u : color;

		for (;;)
		{
			++color;

			if (color == 10)
				color = 0;

			if (color == stop)
				return 0;

			bool used = false;

			for (std::uint32_t slot = 0; slot < std::size(lobbyData.players); ++slot)
			{
				const auto& entry = lobbyData.players[slot];

				if ((entry.type == 1 || entry.type == 2) && (entry.options & 0x80000000u) == 0 && entry.color == color)
				{
					used = true;
					break;
				}
			}

			if (!used)
			{

				return color;
			}
		}
	}

	// Original function: FUN_004d80f6.
	void CGuiManager::Network_SetLobbySelection(std::uint32_t selection, bool keepData)
	{
		if (selection == lobbyValue)
		{

			return;
		}

		lobbyValue = selection;

		if (selection == 2)
			NC2Logic::gSavegamesManager->SavegameList_Update(2, true);

		if (!keepData)
			lobbyData = { };

		Screen_UpdateGui();
		Network_SendLobbyData();
	}

	// Original function: FUN_004d814c.
	void CGuiManager::Network_SetLobbyDifficulty(std::uint32_t difficulty)
	{
		lobbyData.difficulty = difficulty;
		Screen_UpdateGui();
		Network_SendLobbyData();
	}

	// Original function: FUN_004d81c7.
	void CGuiManager::Network_SelectMap(const NC2Logic::SCleanMapGuid& guid)
	{
		NRemaster::GameSetup::Reset();

		if (NRemaster::GameSetup::IsLocal(*this))
			lobbyData.fixedPlayerColors = 0;

		const auto difficulty = lobbyData.difficulty;
		lobbyData = { };
		lobbyData.mode = 1;
		lobbyData.mapGuid = guid;

		for (std::uint32_t slot = 0; slot < std::size(lobbyData.players); ++slot)
		{
			lobbyData.players[slot].color = lobbyData.fixedPlayerColors != 0 ? SMenuLobbyStorage::FixedPlayerColor(slot) : 0u;
		}

		auto* map = NC2Logic::gCleanMapsManager->CleanMapList_GetInfoPtrByGuid(guid);

		if (!map)
			return;

		{
			const auto archive = NXBasics::MountArchive(map->userMap ? map->archiveFilename : nullptr);

			if (map->userMap && !archive)
				return;

			const NXBasics::ScopedSystemPath mapPath("$maproot$", map->mapRoot);

			if (!mapPath)
			{

				return;
			}

			NXBasics::CIniFileReader reader("$maproot$\\map.ini", nullptr, false, nullptr, nullptr);

			if (reader.IsLoaded())
				NRemaster::GameSetup::ReadMapMetadata(reader);

			if (reader.IsLoaded() && reader.SearchGroup("multiplayer"))
			{
				while (reader.GetNextCommandLineInGroup() != nullptr)
				{
					if ((gMultiplayerMapTokenState.flags & 1u) == 0)
					{
						gMultiplayerMapTokenState.flags |= 1u;
						gMultiplayerMapTokenState.table = gMultiplayerMapTokens;
						NXBasics::Runtime_AtExit(DestroyMultiplayerMapTokenList);
					}

					NXBasics::CTokenList tokens(gMultiplayerMapTokenState.table);

					switch (tokens.FindToken(reader.GetCurrentName()))
					{
						case SwitchIds::CampaignMenuToken::Playeroption:
						{
							const auto slot = reader.GetInt();

							if (static_cast<std::uint32_t>(slot) >= std::size(lobbyData.players))
								break;

							std::uint32_t flags = 0;

							while (reader.GetTypeOfNextParameter() == 3)
							{
								const auto option = static_cast<std::uint32_t>(reader.GetInt());

								if (option <= 2)
									flags |= 1u << option;
							}

							lobbyData.players[slot].options = flags;
							break;
						}
						case SwitchIds::CampaignMenuToken::Playerhideinmenu:
						{
							const auto slot = reader.GetInt();

							if (static_cast<std::uint32_t>(slot) < std::size(lobbyData.players))
								lobbyData.players[slot].options |= 0x80000000u;

							break;
						}
						case SwitchIds::CampaignMenuToken::Playerfixcolors:
							lobbyData.fixedPlayerColors = reader.GetInt() != 0;
							break;
					}
				}
			}
		}

		for (std::uint32_t slot = 0; slot < std::size(lobbyData.players); ++slot)
		{
			auto& entry = lobbyData.players[slot];

			if ((entry.options & 4) == 0)
				continue;

			entry.color = lobbyData.fixedPlayerColors != 0 ? SMenuLobbyStorage::FixedPlayerColor(slot) : Network_FindNextPlayerColor(NXBasics::IntegerRange::UInt32Maximum);
			entry.type = 2;
			entry.networkPlayerId = 0;
		}

		lobbyData.difficulty = difficulty;
		NRemaster::GameSetup::AutoAssignPlayers(*this);
		Network_SendLobbyData();
	}

	// Original function: FUN_004d8455.
	void CGuiManager::Network_SelectSavegame(std::uint32_t id)
	{
		NRemaster::GameSetup::Reset();
		lobbyData = { };
		lobbyData.mode = 2;
		lobbyData.savegameId = id;
		auto* saved = NC2Logic::gSavegamesManager->GetSavegameInfoPtrByUniqueId(id);
		NC2Logic::gCleanMapsManager->CleanMapList_GetInfoPtrByGuid(saved->header.mapGuid);

		for (std::uint32_t slot = 0; slot < std::size(lobbyData.players); ++slot)
		{
			auto& entry = lobbyData.players[slot];
			entry.color = lobbyData.fixedPlayerColors != 0 ? SMenuLobbyStorage::FixedPlayerColor(slot) : 0u;

			if (saved->header.multiplayer == 0)
				continue;

			const auto type = saved->header.players[slot].playerType;

			if (type == 1 || type == 2)
			{
				entry.type = 2;
				entry.options = type == 1 ? 6 : 4;
			}

			entry.color = lobbyData.fixedPlayerColors != 0 ? SMenuLobbyStorage::FixedPlayerColor(slot) : saved->header.players[slot].colorId;
		}

		if (saved->header.multiplayer != 0)
		{
			for (std::uint32_t slot = 0; slot < std::size(lobbyData.players); ++slot)
			{
				const auto& player = saved->header.players[slot];

				if (player.playerType != 1 || std::strlen(player.name) == 0)
					continue;

				for (std::uint32_t index = 0; index < networkPlayers.count; ++index)
				{
					if (NXBasics::Runtime_CompareStringsIgnoreCase(networkPlayers.rows[index].name, player.name) != 0)
						continue;

					lobbyData.players[slot].networkPlayerId = networkPlayers.rows[index].networkPlayerId;
					lobbyData.players[slot].type = 1;
					break;
				}
			}
		}

		Screen_UpdateGui();
		Network_SendLobbyData();
	}
}

// Original function: FUN_004d6bbb; CGuiManagerDefaultMessageHandlerElement::XGui_BE_Message_Handle.
bool __fastcall MainMenuGuiManagerDefaultMessageHandlerElement_XGui_BE_Message_Handle(void* /*element*/, void* /*unusedEdx*/, std::uint32_t message, std::uint32_t command, std::uintptr_t /*sender*/, std::uintptr_t data, std::uintptr_t /*extra*/)
{
	if (message == 0x800)
		NC2MainMenuGuiManager::CGuiManager::sTheObjectPtr->HandleCommand(command, data);

	return true;
}

void NC2MainMenuGuiManager::CGuiManager::HandleCommand(std::uint32_t command, std::uintptr_t data)
{
	using NMasterControlProgram::CMasterControlProgram;
	using NMasterControlProgram::TProgramState;

	auto* master = CMasterControlProgram::sTheObjectPtr;
	const auto numericData = static_cast<std::uint32_t>(data);

	if (NRemaster::GameSetup::Skirmish::HandleCommand(*this, command, numericData))
		return;

	if (NRemaster::GameSetup::Menu::HandleCommand(*this, command, numericData))
		return;

	switch (command)
	{
		case SwitchIds::MainMenuCommand::ShowExitConfirmation:
			Screen_ChangeTo(SwitchIds::MainMenuScreen::ExitConfirmation, false);
			break;
		case SwitchIds::MainMenuCommand::ExitGame:
			NMasterPropertyManager::CPropertyManager::sTheObjectPtr->Property_Add("game_start_post_picture_sequence", false, 0, nullptr);
			master->System_ProgramState_ChangeNextTimePossible(TProgramState::TitleScreen, false);
			break;
		case SwitchIds::MainMenuCommand::ShowMainMenu:
			Screen_ChangeTo(SwitchIds::MainMenuScreen::MainMenu, false);
			break;
		case SwitchIds::MainMenuCommand::ShowSinglePlayerMenu:
			Screen_ChangeTo(SwitchIds::MainMenuScreen::SinglePlayerMenu, false);
			break;

		case SwitchIds::MainMenuCommand::PlayIntro:
			master->Remaster_PlayMainMenuIntro();
			break;
		case SwitchIds::MainMenuCommand::InternetLobby:
			break;
		case SwitchIds::MainMenuCommand::ShowCredits:
			Screen_ChangeTo(SwitchIds::MainMenuScreen::Credits, false);
			break;
		case SwitchIds::MainMenuCommand::MainMenuAfterCdCheck:
			if (NRemaster::GameMedia::IsPresent())
				Screen_ChangeTo(SwitchIds::MainMenuScreen::MainMenu, false);

			break;
		case SwitchIds::MainMenuCommand::DisableSinglePlayer:
			CGuiManager::mStaticVars.singlePlayerDisabled = 1;
			Screen_ChangeTo(SwitchIds::MainMenuScreen::MainMenu, false);
			break;
		case SwitchIds::MainMenuCommand::ShowMapList:
			Screen_ChangeTo(SwitchIds::MainMenuScreen::MapList, false);
			break;
		case SwitchIds::MainMenuCommand::ShowCampaignMap:
			Screen_ChangeTo(SwitchIds::MainMenuScreen::CampaignMap, false);
			break;
		case SwitchIds::MainMenuCommand::ShowCampaignMap2:
			Screen_ChangeTo(SwitchIds::MainMenuScreen::CampaignMapSecond, false);
			break;
		case SwitchIds::MainMenuCommand::ShowCampaignMap3:
			Screen_ChangeTo(SwitchIds::MainMenuScreen::CampaignMapThird, false);
			break;
		case SwitchIds::MainMenuCommand::ShowUserCampaignMenu:
			Screen_ChangeTo(SwitchIds::MainMenuScreen::UserCampaignMenu, false);
			break;
		case SwitchIds::MainMenuCommand::ShowUserCampaign00:
			Screen_ChangeTo(SwitchIds::MainMenuScreen::UserCampaignList00, false);
			break;
		case SwitchIds::MainMenuCommand::ShowUserCampaign01:
			Screen_ChangeTo(SwitchIds::MainMenuScreen::UserCampaignList01, false);
			break;
		case SwitchIds::MainMenuCommand::ShowTutorialMapList:
			Screen_ChangeTo(SwitchIds::MainMenuScreen::TutorialMapList, false);
			break;
		case SwitchIds::MainMenuCommand::ShowLoadGame:
			Screen_ChangeTo(SwitchIds::MainMenuScreen::LoadGame, false);
			break;
		case SwitchIds::MainMenuCommand::StartSelectedMap:
		case SwitchIds::MainMenuCommand::StartSelectedCampaignMap:
		{
			if (!data)
			{

				return;
			}

			auto& startup = master->PendingGame();
			startup.Reset();
			startup.mMode = SwitchIds::GameStartupMode::SingleMap;
			std::memcpy(&startup.mSingleMapGuid, reinterpret_cast<const void*>(data), sizeof(startup.mSingleMapGuid));

			if (command == SwitchIds::MainMenuCommand::StartSelectedCampaignMap && NRemaster::HasDifficultySelection())
			{
				Screen_ChangeTo(SwitchIds::MainMenuScreen::DifficultyOptions, false);
			}
			else
			{
				master->System_ProgramState_ChangeNextTimePossible(TProgramState::Game, false);
			}

			break;
		}
		case SwitchIds::MainMenuCommand::LoadSelectedSavegame:
		{
			auto& startup = master->PendingGame();
			startup.Reset();
			startup.mMode = SwitchIds::GameStartupMode::Savegame;
			startup.mSavegameId = numericData;
			master->System_ProgramState_ChangeNextTimePossible(TProgramState::Game, false);
			break;
		}
		case SwitchIds::MainMenuCommand::SortSavegamesByDate:
			NC2Logic::gSavegamesManager->SortType_Set(2);
			Screen_UpdateGui();
			break;
		case SwitchIds::MainMenuCommand::SortSavegamesByMapName:
			NC2Logic::gSavegamesManager->SortType_Set(1);
			Screen_UpdateGui();
			break;
		case SwitchIds::MainMenuCommand::SortSavegamesBySlot:
			NC2Logic::gSavegamesManager->SortType_Set(3);
			Screen_UpdateGui();
			break;
		case SwitchIds::MainMenuCommand::DifficultyNormal:
			master->PendingGame().mDifficultyLevel = 0;
			Screen_UpdateGui();
			break;
		case SwitchIds::MainMenuCommand::DifficultyEasy:
			master->PendingGame().mDifficultyLevel = 1;
			Screen_UpdateGui();
			break;
		case SwitchIds::MainMenuCommand::DifficultyEasiest:
			master->PendingGame().mDifficultyLevel = 2;
			Screen_UpdateGui();
			break;
		case SwitchIds::MainMenuCommand::StartPreGameVideo:
			master->System_ProgramState_ChangeNextTimePossible(TProgramState::PreIngameFmv, false);
			break;
		case SwitchIds::MainMenuCommand::ReturnMainMenuAndShutDownNetwork:
			Screen_ChangeTo(SwitchIds::MainMenuScreen::MainMenu, true);
			break;
		default:
			if constexpr (NNetwork::HasTransport)
				Network_HandleCommand(command, data);

			break;
	}
}