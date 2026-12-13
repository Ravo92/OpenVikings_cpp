#include "NetworkSessionAccess.h"
#include "XPalette.h"
#include "NetworkLobbySettings.h"
#include "SkirmishMenu.h"
#include "GameSetupSettings.h"
#include "GameMusic.h"
#include <algorithm>
#include "XTextEncoding.h"
#include "C2CallbackManager.h"
#include "C2CleanMapsManager.h"
#include "C2EngineDisplayAccess.h"
#include "C2GameEngineStartup.h"
#include "C2HumanIterator.h"
#include "C2LanguageTools.h"
#include "C2LifetimeGlobals.h"
#include "C2LogicIOAccess.h"
#include "C2LogicLifetimeAccess.h"
#include "C2LogicObjectArrays.h"
#include "C2ObjectLayout.h"
#include "C2RuntimeConstants.h"
#include "C2SavegamesManager.h"
#include "C2LifetimeAccess.h"
#include "FileCompressor.h"
#include "FileTransferManager.h"
#include "GuiToolsBase.h"
#include "MainMenuGuiManager.h"
#include "MainMenuGuiManager_Access.h"
#include "MasterControlProgram.h"
#include "MasterPropertyManager.h"
#include "NetworkShutdown.h"
#include "OriginalStrings.h"
#include "StringInputHandler.h"
#include "SwitchIdentifiers.h"
#include "X2DApplication.h"
#include "X2DDisplay.h"
#include "XBasicTypes.h"
#include "XBitmap.h"
#include "XCrtFileAccess.h"
#include "XFile.h"
#include "XFileAccess.h"
#include "XFontMetrics.h"
#include "XGuiDesktop.h"
#include "XGuiElementAccess.h"
#include "XIniFileReader.h"
#include "XMemory.h"
#include "XMKeyManager.h"
#include "XMMouseManager.h"
#include "XNumericConstants.h"
#include "XPictureAccess.h"
#include "XStorableIO.h"

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <new>
#include <string>
#include "platform/Clock.h"

// Original constant: 004f7e48; matches CLSID_DP8SP_TCPIP.
static constexpr GUID cTcpIpServiceProviderGuid = { 0xEBFE7BA0u, 0x628Du, 0x11D2u, { 0xAE, 0x0F, 0, 0x60, 0x97, 0xB0, 0x14, 0x11 } };

// Original data: DAT_005694e0.
std::uint32_t gLastPlayerListUpdateTick = 0;

// Original data: DAT_005694e4.
std::uint32_t gLastHostMessage6Tick = 0;

namespace NC2MainMenuGuiManager
{
	using namespace NC2Lifetime;

	static void SendKickToPlayer(std::uint32_t player)
	{
		std::byte message[NC2Layout::RecordSize::MenuNetworkMessage]{ };
		Write<std::uint32_t>(message, NC2Layout::MenuNetworkMessageOffset::Type, 3);
		NNetwork::SendDynamicNetworkMessage(&gDynamicNetworkData, player, message, sizeof(message));
		GetNetworkInstance()->KickPlayer(player);
	}

	// Original function: FUN_004d71ba.
	bool CGuiManager::Network_SelectServiceProvider(std::uint32_t index)
	{
		if (index >= Read<std::uint32_t>(this, NC2Layout::MainMenuManagerOffset::ProviderCount))
		{
			Debug_ErrorString_Add("Select service provider - id out of range");
			return false;
		}

		Write(this, NC2Layout::MainMenuManagerOffset::SelectedProviderIndex, index);

		return true;
	}

	// Original function: FUN_004d71dc; only the -1 sentinel is checked.
	const GUID* CGuiManager::Network_GetSelectedServiceProvider() const
	{
		const auto index = Read<std::uint32_t>(this, NC2Layout::MainMenuManagerOffset::SelectedProviderIndex);

		return index == NXBasics::IntegerRange::UInt32Maximum ? nullptr : reinterpret_cast<const GUID*>(reinterpret_cast<const std::byte*>(this) + NC2Layout::MainMenuManagerOffset::FirstProviderGuid + index * NC2Layout::RecordSize::MenuNamedGuidRowUnsigned);
	}

	// Original function: FUN_004d787b.
	void CGuiManager::Network_SetAllowConnections(bool allow)
	{
		GetNetworkInstance()->SetAllowConnections(allow);
		Screen_UpdateGui();
	}

	// Original function: FUN_004d78a2; send the original kick message to a selected remote player.
	void CGuiManager::Network_KickSelectedPlayer()
	{
		const auto player = networkPlayers.selectedPlayerId;

		if (player == 0)
			return;

		const auto index = Network_GetPlayerListIndex(player);

		if (index == NXBasics::IntegerRange::UInt32Maximum)
			return;

		if (Read<std::uint8_t>(this, NC2Layout::MainMenuManagerOffset::FirstPlayerHostFlag + index * sizeof(NC2MainMenuGuiManager::SMenuNetworkPlayerStorage)) != 0)
		{

			return;
		}

		SendKickToPlayer(player);
	}

	// Original function: FUN_004d7922.
	void CGuiManager::Network_KickUnassignedPlayers()
	{
		for (std::uint32_t index = 0; index < networkPlayers.count; ++index)
		{
			const auto player = networkPlayers.rows[index].networkPlayerId;
			std::uint32_t slot = 0;

			while (slot < 20 && lobbyData.players[slot].networkPlayerId != player)
				++slot;

			if (slot == 20)
				SendKickToPlayer(player);
		}
	}

	// Original function: FUN_004d7d19.
	void CGuiManager::Network_SelectPlayer(std::uint32_t playerId)
	{
		const auto index = Network_GetPlayerListIndex(playerId);

		if (index == NXBasics::IntegerRange::UInt32Maximum)
		{
			networkPlayers.selectedPlayerId = 0;
		}
		else
		{
			networkPlayers.selectedPlayerId = playerId;
			Screen_UpdateGui();
		}
	}

	void CGuiManager::Network_HandleCommand(std::uint32_t command, std::uintptr_t data)
	{
		auto* gui = this;
		const auto numericData = static_cast<std::uint32_t>(data);
		auto changeScreen = [this](std::int32_t screen, bool shutdown = false)
		{
			Screen_ChangeTo(screen, shutdown);
		};
		auto failNetwork = [gui, &changeScreen](const char* error)
		{
			changeScreen(SwitchIds::MainMenuScreen::NetworkError, true);
			gui->Debug_ErrorString_Add(error);
		};

		switch (command)
		{
			case SwitchIds::MainMenuCommand::ShowMultiplayerCallsign:
				changeScreen(SwitchIds::MainMenuScreen::EnterCallsign);
				break;
			case SwitchIds::MainMenuCommand::ConfirmCallsign:
				if (std::strlen(NNetwork::Network_GetCallsign()) == 0)
				{
					gui->textInput.StartEditing();
				}
				else
				{
					changeScreen(SwitchIds::MainMenuScreen::SelectServiceProvider);
				}

				break;
			case SwitchIds::MainMenuCommand::SelectServiceProvider:
				if (gui->Network_SelectServiceProvider(numericData))
				{
					changeScreen(SwitchIds::MainMenuScreen::HostOrJoin);
				}
				else
				{
					failNetwork("Could not switch into select host or client mode");
				}

				break;
			case SwitchIds::MainMenuCommand::HostSession:
				if (gui->Network_HostDefaultSession())
				{
					changeScreen(SwitchIds::MainMenuScreen::Lobby);
				}
				else
				{
					failNetwork("Could not switch into select host or client mode");
				}

				break;
			case SwitchIds::MainMenuCommand::PrepareJoinSession:
				if (gui->Network_GetSelectedServiceProvider() == nullptr)
				{
					failNetwork("No service provider selected");
				}
				else if (gui->Network_SelectedProviderIsTcpIp())
				{
					changeScreen(SwitchIds::MainMenuScreen::EnterSessionName);
				}
				else if (gui->Network_StartSessionSearch(gui->Network_GetSessionName()))
				{
					changeScreen(SwitchIds::MainMenuScreen::SessionList);
				}
				else
				{
					failNetwork("Could not switch to enum sessions mode");
				}

				break;
			case SwitchIds::MainMenuCommand::SearchSessions:
				if (gui->Network_StartSessionSearch(gui->Network_GetSessionName()))
				{
					changeScreen(SwitchIds::MainMenuScreen::SessionList);
				}
				else
				{
					failNetwork("Could not switch to enum sessions mode");
				}

				break;
			case SwitchIds::MainMenuCommand::JoinSelectedSession:
				if (gui->Network_JoinSession(numericData))
				{
					changeScreen(SwitchIds::MainMenuScreen::Lobby);
				}
				else
				{
					failNetwork("Could not switch into wait for game start mode");
				}

				break;
			case SwitchIds::MainMenuCommand::LobbySelectMap:
				gui->Network_SetLobbySelection(1, true);
				break;
			case SwitchIds::MainMenuCommand::LobbySelectSavegame:
				gui->Network_SetLobbySelection(2, true);
				break;
			case SwitchIds::MainMenuCommand::LobbyShowPlayers:
				gui->Network_SetLobbySelection(0, true);
				break;
			case SwitchIds::MainMenuCommand::LobbyChooseMap:
				gui->Network_SelectMap(*reinterpret_cast<const NC2Logic::SCleanMapGuid*>(static_cast<std::uintptr_t>(data)));
				gui->Network_SetLobbySelection(0, true);
				break;
			case SwitchIds::MainMenuCommand::LobbyDifficultyNormal:
				gui->Network_SetLobbyDifficulty(0);
				break;
			case SwitchIds::MainMenuCommand::LobbyDifficultyEasy:
				gui->Network_SetLobbyDifficulty(1);
				break;
			case SwitchIds::MainMenuCommand::LobbyDifficultyEasiest:
				gui->Network_SetLobbyDifficulty(2);
				break;
			case SwitchIds::MainMenuCommand::LobbyChooseSavegame:
				gui->Network_SelectSavegame(numericData);
				gui->Network_SetLobbySelection(0, true);
				break;
			case SwitchIds::MainMenuCommand::ToggleConnections:
				gui->Network_SetAllowConnections(!gui->Network_AllowsConnections());
				break;
			case SwitchIds::MainMenuCommand::StartNetworkGame:
			{
				char error[200];

				if (!gui->Network_CanStartGame(error))
				{
					gui->Chat_AddText(2, error);
				}
				else
				{
					GetNetworkInstance()->SetAllowConnections(false);
					gui->Network_KickUnassignedPlayers();
					changeScreen(SwitchIds::MainMenuScreen::PlayerConfiguration);
				}

				break;
			}
			case SwitchIds::MainMenuCommand::SelectNetworkPlayer:
				gui->Network_SelectPlayer(numericData);
				break;
			case SwitchIds::MainMenuCommand::KickPlayer:
				if (NNetwork::Network_IsHost())
					gui->Network_KickSelectedPlayer();

				break;
			case SwitchIds::MainMenuCommand::AssignPlayerSlot:
				if (NNetwork::Network_IsHost())
					gui->Network_AssignSelectedPlayer(numericData);

				break;
			case SwitchIds::MainMenuCommand::ChangePlayerType:
				if (NNetwork::Network_IsHost())
					gui->Network_ChangePlayerType(numericData);

				break;
			case SwitchIds::MainMenuCommand::ChangePlayerColor:
				if (NNetwork::Network_IsHost())
					gui->Network_ChangePlayerColor(numericData);

				break;
		}
	}

	void CGuiManager::l_Network_UpdateMenu()
	{
		l_Network_Update();

		if (playerButtons[0] != nullptr && !Network_PlayerListHasChanged())
		{
			const std::uint32_t currentTime = NRemaster::Platform::Milliseconds();

			// Preserve the original unsigned comparison and addition.

			if (currentTime >= gLastPlayerListUpdateTick + 500u)
			{
				gLastPlayerListUpdateTick = currentTime;

				for (std::uint32_t index = 0; index < 10; ++index)
				{
					if (playerButtons[index] != nullptr)
					{
						char text[168];

						Network_FormatPlayerDescription(index, text);
						NC2InGameGuiBase::BaseToolTextButton_SetCaptionString(playerButtons[index], text);
					}
				}
			}
		}

		if (NNetwork::Network_IsHost() && currentScreen == 14)
		{
			const std::uint32_t currentTime = NRemaster::Platform::Milliseconds();

			if (currentTime >= gLastHostMessage6Tick + 1000u)
			{
				gLastHostMessage6Tick = currentTime;

				std::uint32_t message[360 / sizeof(std::uint32_t)] = { };
				message[0] = 6;

				NNetwork::SendDynamicNetworkMessage(&gDynamicNetworkData, 0, message, sizeof(message));
			}
		}
	}

	void CGuiManager::l_Network_CommitInput()
	{
		if (currentScreen == SwitchIds::MainMenuScreen::EnterCallsign || currentScreen == SwitchIds::MainMenuScreen::EnterSessionName)
		{
			HandleCommand(currentScreen == SwitchIds::MainMenuScreen::EnterCallsign ? SwitchIds::MainMenuCommand::ConfirmCallsign : SwitchIds::MainMenuCommand::SearchSessions);
		}
		else if (currentScreen == SwitchIds::MainMenuScreen::Lobby || currentScreen == SwitchIds::MainMenuScreen::FileUpload || currentScreen == SwitchIds::MainMenuScreen::FileDownload)
		{
			if (std::strlen(textInput.GetString()) != 0)
			{
				char formattedText[128];

				NXBasics::Runtime_PrintStringN(formattedText, 127, "%s> %s", NNetwork::Network_GetCallsign(), textInput.GetString());

				formattedText[127] = '\0';
				NNetwork::Network_SendText(SwitchIds::NetworkApplicationMessage::ChatText, formattedText);
			}

			textInput.SetString("");
		}
	}

	void CGuiManager::l_Network_ExitScreen(bool shutDownNetwork)
	{
		switch (currentScreen)
		{
			case SwitchIds::MainMenuScreen::EnterCallsign:
				if (shutDownNetwork)
				{
					NNetwork::Network_ShutDown();
				}
				else
				{
					auto* configuration = NMasterPropertyManager::CPropertyManager::sTheObjectPtr;
					const auto callsign = Network_GetCallsign();

					configuration->Property_Add("multiplayer_callsign", false, 0, callsign);
					NMasterPropertyManager::CPropertyManager::sTheObjectPtr->Options_Save_Global();
				}

				textInput.Exit();
				break;

			case SwitchIds::MainMenuScreen::SelectServiceProvider:
			case SwitchIds::MainMenuScreen::HostOrJoin:
			case SwitchIds::MainMenuScreen::EnterSessionName:
			case SwitchIds::MainMenuScreen::SessionList:
			case SwitchIds::MainMenuScreen::Lobby:
			case SwitchIds::MainMenuScreen::PlayerConfiguration:
			case SwitchIds::MainMenuScreen::AutoHost:
			case SwitchIds::MainMenuScreen::AutoJoin:
				if (shutDownNetwork)
					NNetwork::Network_ShutDown();

				textInput.Exit();
				break;

			case SwitchIds::MainMenuScreen::FileUpload:
			case SwitchIds::MainMenuScreen::FileDownload:
				if (fileTransferManager != nullptr)
				{
					fileTransferManager->~CFileTransferManager();
					NXBasics::Runtime_Free(fileTransferManager);
					fileTransferManager = nullptr;
				}

				if (shutDownNetwork)
					NNetwork::Network_ShutDown();

				break;

			case SwitchIds::MainMenuScreen::NetworkError:
				if (shutDownNetwork)
					NNetwork::Network_ShutDown();

				errorCount = 0;
				break;

			default:
				break;
		}
	}

	void CGuiManager::l_Network_EnterScreen(std::int32_t screen)
	{
		switch (screen)
		{
			case SwitchIds::MainMenuScreen::EnterCallsign:
				if (!StartNetworkForMenu(this))
				{
					currentScreen = 18;
					Debug_ErrorString_Add("Could not init multi player module");
					break;
				}

				Network_InitializeCallsign();
				Chat_ClearAll();
				textInput.Init(NNetwork::Network_GetCallsignBufferSize() - 2, false, true, 0u, 0u);
				textInput.SetString(NNetwork::Network_GetCallsign());
				break;

			case SwitchIds::MainMenuScreen::SelectServiceProvider:
				if (!Network_EnumerateServiceProviders())
				{
					currentScreen = 18;
					Debug_ErrorString_Add("Could not enumerate service provider");
				}

				break;

			case SwitchIds::MainMenuScreen::EnterSessionName:
				std::memset(sessionSearchData, 0, sizeof(sessionSearchData));
				textInput.Init(100u, false, true, 0u, 0u);
				break;

			case SwitchIds::MainMenuScreen::Lobby:
			{
				textInput.Init(60u, true, true, 0u, 0u);

				NRemaster::GameSetup::Reset();
				lobbyData = { };
				lobbyValue = 0;

				if (!NNetwork::Network_IsHost())
				{
					std::uint32_t message[360 / sizeof(std::uint32_t)] = { };
					message[0] = 2;

					const NetworkPlayerId hostPlayerId = NNetwork::GetDynamicNetworkHostPlayerId(&gDynamicNetworkData);
					NNetwork::SendDynamicNetworkMessage(&gDynamicNetworkData, hostPlayerId, message, sizeof(message));
				}

				if (!Network_UpdatePlayerList())
				{
					currentScreen = 18;
					Debug_ErrorString_Add("Update player list failed");
					break;
				}

				if (NNetwork::Network_IsHost() && NC2Logic::gCleanMapsManager != nullptr)
					NC2Logic::gCleanMapsManager->CleanMapList_Update();

				break;
			}

			case SwitchIds::MainMenuScreen::PlayerConfiguration:
				std::memset(reinterpret_cast<std::byte*>(this) + offsetof(CGuiManager, transferFlags), 0, offsetof(CGuiManager, lobbyData) - offsetof(CGuiManager, transferFlags));
				break;

			case SwitchIds::MainMenuScreen::FileUpload:
			case SwitchIds::MainMenuScreen::FileDownload:
			{
				std::memset(reinterpret_cast<std::byte*>(this) + offsetof(CGuiManager, transferFlags), 0, offsetof(CGuiManager, lobbyData) - offsetof(CGuiManager, transferFlags));

				char sourceFileName[260];
				char transferFileName[260];
				char requestedFileName[260];

				if (NNetwork::Network_IsHost())
				{
					if (screen == 17)
					{
						const auto* mapInformation = NC2Logic::gCleanMapsManager->CleanMapList_GetInfoPtrByGuid(lobbyData.mapGuid);

						std::strcpy(sourceFileName, mapInformation->archiveFilename);
						NXBasics::Runtime_PrintString(transferFileName, OriginalStrings::DirectoryAndFileNameFormat, NC2Logic::IO_Tool_GetUserMapDirectoryNamePtr(), "transdat");

						{
							NXBasics::CMemory temporaryFileData(sourceFileName);
							NXBasics::CFile outputFile(transferFileName, false);

							outputFile.OpenForWriting(true);
							outputFile.Write(temporaryFileData.mData, temporaryFileData.mSize);
						}

						transferFlags[4] = 1;

						NXBasics::Runtime_PrintString(transferFileName, OriginalStrings::DirectoryAndFileNameFormat, NC2Logic::IO_Tool_GetUserMapDirectoryNamePtr(), "transdat");
					}
					else
					{
						const auto saveGameName = NC2Logic::gSavegamesManager->GetSavegameInfoPtrByUniqueId(lobbyData.savegameId);

						NC2Logic::gSavegamesManager->Tool_CreateFullSavegameFilename(reinterpret_cast<const char*>(saveGameName), sourceFileName);
						NC2Logic::gSavegamesManager->Tool_CreateFullSavegameFilename("sys_continue", transferFileName);

						{
							NXBasics::CMemory temporaryFileData(sourceFileName);
							NXBasics::CFile outputFile(transferFileName, false);

							outputFile.OpenForWriting(true);
							outputFile.Write(temporaryFileData.mData, temporaryFileData.mSize);
						}

						transferFlags[1] = 1;

						NC2Logic::gSavegamesManager->Tool_CreateFullSavegameFilename("sys_continue", transferFileName);
					}

					NNetwork::CFileCompressor compressor;
					const std::int32_t compressionResult = compressor.CompressFile(transferFileName);

					if (compressionResult > 0 && compressionResult <= 2)
					{
						currentScreen = 18;

						if (screen == 17)
						{
							Debug_ErrorString_Add("Map compression failed (I/O error)");
						}
						else
						{
							Debug_ErrorString_Add("Save game compression failed (I/O error)");
						}
					}

					if (compressionResult != 0)
					{
						currentScreen = 18;
						Debug_ErrorString_Add("Cannot prepare game transfer archive");
						break;
					}

					void* memory = NXBasics::Runtime_AllocateWithNewHandler(sizeof(NNetwork::CFileTransferManager), 1);

					fileTransferManager = memory != nullptr ? new (memory) NNetwork::CFileTransferManager : nullptr;

					if (fileTransferManager == nullptr)
					{
						currentScreen = 18;
						Debug_ErrorString_Add("Cannot allocate file transfer service");
						break;
					}

					fileTransferManager->StartService();
					std::strcat(transferFileName, ".c2p");
					fileTransferManager->SetSharedFile(transferFileName);
				}
				else
				{
					if (screen == 17)
					{
						transferFlags[6] = 0;
						transferFlags[5] = 1;
					}
					else
					{
						transferFlags[3] = 0;
						transferFlags[2] = 1;
					}

					void* memory = NXBasics::Runtime_AllocateWithNewHandler(sizeof(NNetwork::CFileTransferManager), 1);

					fileTransferManager = memory != nullptr ? new (memory) NNetwork::CFileTransferManager : nullptr;

					if (fileTransferManager == nullptr)
					{
						currentScreen = 18;
						Debug_ErrorString_Add("Cannot allocate file transfer service");
						break;
					}

					fileTransferManager->StartService();

					if (screen == 17)
					{
						NXBasics::CFile::FileSystem_Tool_CreateDirectory(NC2Logic::IO_Tool_GetUserMapDirectoryNamePtr());

						NXBasics::Runtime_PrintString(requestedFileName, OriginalStrings::DirectoryAndFileNameFormat, NC2Logic::IO_Tool_GetUserMapDirectoryNamePtr(), "transdat");
						std::strcat(requestedFileName, ".c2p");
					}
					else
					{
						NC2Logic::gSavegamesManager->SavegameList_Update(2, false);
						NC2Logic::gSavegamesManager->Tool_CreateFullSavegameFilename("sys_continue", requestedFileName);
						NXBasics::CFile::FileSystem_Tool_CreateDirectory(NC2Logic::gSavegamesManager->Tool_GetCurrentPlayerSavegameDirectoryNamePtr());

						std::strcat(requestedFileName, ".c2p");
					}

					fileTransferManager->StartTransfer(requestedFileName, &transferId);
				}

				transferStartTick = NRemaster::Platform::Milliseconds();
				transferIsHost = static_cast<std::uint8_t>(NNetwork::Network_IsHost());

				NC2Logic::GameTime_SetSpeed(0.0f);

				return;
			}

			case SwitchIds::MainMenuScreen::AutoHost:
				if (!Network_AutoHost())
				{
					currentScreen = 18;
					Debug_ErrorString_Add("Could not auto host session");
				}
				else
				{
					currentScreen = 0;
					l_ScreenData_Init(14);
				}

				break;

			case SwitchIds::MainMenuScreen::AutoJoin:
			{
				const auto session = NMasterPropertyManager::CPropertyManager::sTheObjectPtr->Property_GetStringValuePtr("multiplayer_auto_join");

				if (!Network_AutoJoin(session))
				{
					currentScreen = 18;
					Debug_ErrorString_Add("Could not auto join session");
				}
				else
				{
					currentScreen = 0;
					l_ScreenData_Init(14);
				}

				break;
			}
		}
	}

	// Original function: FUN_004d7092
	bool StartNetworkForMenu(void* guiManager)
	{
		auto* objectBytes = static_cast<std::byte*>(guiManager);

		// Original helper FUN_00410b46 forwards to memset with a zero value.
		std::memset(objectBytes + NC2Layout::MainMenuManagerOffset::ProviderCount, 0, NC2Layout::RecordSize::MenuProviderListWithSelection);

		if (!NNetwork::Network_StartUp())
		{
			NNetwork::Network_ShutDown();
			return false;
		}

		return true;
	}

	// Original function: FUN_004d7389
	char* CGuiManager::Network_GetCallsign()
	{
		if (currentScreen == 9)
		{
			NNetwork::Network_SetCallsign(textInput.GetString());
		}

		return NNetwork::Network_GetCallsign();
	}

	// Original function: FUN_004d73b0
	char* CGuiManager::Network_GetSessionName()
	{
		char* sessionName = reinterpret_cast<char*>(sessionSearchData);

		if (currentScreen == 12)
			std::strcpy(sessionName, textInput.GetString());

		return sessionName;
	}

	// Original function: FUN_004d7ca9
	void CGuiManager::Chat_AddText(std::uint32_t type, const char* text)
	{
		std::uint32_t count;
		std::memcpy(&count, chatHistoryStorage, sizeof(count));

		if (count != 0)
		{
			const std::uint32_t movedCount = count == 20u ? 19u : count;

			std::memmove(chatHistoryStorage + 4 + 0x74, chatHistoryStorage + 4, movedCount * 116u);
		}

		// Each record contains a four-byte type followed by its text storage.
		std::memset(chatHistoryStorage + 4, 0, 116);
		NXBasics::Text_Copy(reinterpret_cast<char*>(chatHistoryStorage + 8), 0x6E, text);

		std::memcpy(chatHistoryStorage + 4, &type, sizeof(type));

		// Reload the count after inserting the record, as the original does.
		std::memcpy(&count, chatHistoryStorage, sizeof(count));

		if (count != 20u)
		{
			++count;
			std::memcpy(chatHistoryStorage, &count, sizeof(count));
		}
	}

	// Original function: FUN_004d85cf
	void CGuiManager::l_Network_Update()
	{
		// Access unresolved fields without changing the established object layout.
		const auto readWord = [this](std::size_t offset) -> std::uint32_t
		{
			std::uint32_t value;
			std::memcpy(&value, reinterpret_cast<const std::byte*>(this) + offset, sizeof(value));

			return value;
		};

		const auto writeWord = [this](std::size_t offset, std::uint32_t value)
		{
			std::memcpy(reinterpret_cast<std::byte*>(this) + offset, &value, sizeof(value));
		};

		const auto fail = [this](const char* text)
		{
			Screen_ChangeTo(18, true);
			Debug_ErrorString_Add(text);
		};

		if (Screen_IsMultiPlayerScreen() && gDynamicNetworkData.active != 0)
		{
			NNetwork::UpdateDynamicNetwork(&gDynamicNetworkData, false);

			if (gDynamicNetworkData.receivedChatRecordCount != 0)
			{
				void* chatBuffer = nullptr;
				std::uint32_t chatCount = 0;

				NNetwork::TakeDynamicNetworkTextRecords(&gDynamicNetworkData, &chatBuffer, &chatCount);

				const auto* records = static_cast<const std::byte*>(chatBuffer);

				for (std::uint32_t index = 0; index < chatCount; ++index)
				{
					const std::byte* record = records + index * 0x104u;

					std::uint16_t textType;
					std::memcpy(&textType, record + 4, sizeof(textType));

					if (textType == 1)
					{
						char text[128] = { };

						NNetwork::ConvertNetworkWideToUtf8(text, reinterpret_cast<const wchar_t*>(record + 6), static_cast<std::int32_t>(std::size(text)));
						Chat_AddText(0, text);
						NC2GuiToolsBase::FXTool_Chat();
					}
				}

				if (chatBuffer != nullptr)
					NXBasics::Runtime_Free(chatBuffer);
			}

			l_Network_ProcessDataMessages();

			// Processing a data message can shut down the network.

			if (gDynamicNetworkData.active != 0)
			{
				for (NNetwork::SEventNode* event = gDynamicNetworkData.events.first; event != nullptr; event = event->next)
				{
					char playerName[100] = { };
					char text[300];
					text[0] = '\0';

					const auto* name = reinterpret_cast<const wchar_t*>(reinterpret_cast<const std::byte*>(event) + 4);

					if (*name != L'\0')
					{
						NNetwork::CopyNetworkWideToUtf8(playerName, name, static_cast<std::int32_t>(std::size(playerName)));
					}
					else
					{
						NXBasics::Runtime_PrintString(playerName, OriginalStrings::UnknownPlayerName);
					}

					std::uint32_t eventType;
					std::memcpy(&eventType, reinterpret_cast<const std::byte*>(event) + 0x208, sizeof(eventType));

					if (eventType >= 1u && eventType <= 13u)
					{
						static constexpr std::uint32_t textIds[13] = {
							0x59, 0x58, 0x57, 0x57, 0x57, 0x57, 0x57,
							0x5A, 0x5B, 0x5C, 0x5D, 0x5E, 0x5F
						};

						const char* description = NC2GuiToolsBase::StringTool_GetMiscMenuStringPtr(textIds[eventType - 1u]);
						const char* format = eventType >= 2u && eventType <= 7u ? "%s %s!" : ">> %s %s!";

						NXBasics::Runtime_PrintString(text, format, playerName, description);
					}
					else
					{
						char description[200] = { };

						NNetwork::FormatNetworkEvent(&gDynamicNetworkData.events, event, description, sizeof(description));
						NXBasics::Runtime_PrintString(text, ">> NET: '%s'", description);
					}

					if (text[0] != '\0')
						Chat_AddText(1, text);
				}

				NNetwork::ClearDynamicNetworkEvents(&gDynamicNetworkData);
			}
		}

		const std::uint32_t networkFlags = NNetwork::Network_GetFlags();

		switch (currentScreen)
		{
			case SwitchIds::MainMenuScreen::SelectServiceProvider:
			{
				if ((networkFlags & 1u) == 0)
				{
					fail("Wrong network state while selecting service provider");
					return;
				}

				std::uint32_t providerIndex = 0;

				for (; providerIndex < readWord(NC2Layout::MainMenuManagerOffset::ProviderCount); ++providerIndex)
				{
					const std::byte* providerGuid = reinterpret_cast<const std::byte*>(this) + NC2Layout::MainMenuManagerOffset::FirstProviderGuid + providerIndex * NC2Layout::RecordSize::MenuNamedGuidRowUnsigned;

					if (std::memcmp(providerGuid, &cTcpIpServiceProviderGuid, sizeof(GUID)) == 0)
						break;
				}

				if (providerIndex == readWord(NC2Layout::MainMenuManagerOffset::ProviderCount))
				{
					Debug_ErrorString_Add("No TCPIP service provider found");
					return;
				}

				writeWord(NC2Layout::MainMenuManagerOffset::SelectedProviderIndex, providerIndex);

				sTheObjectPtr->Screen_ChangeTo(11, false);
				return;
			}

			case SwitchIds::MainMenuScreen::HostOrJoin:
				if ((networkFlags & 1u) == 0)
					fail("Wrong network state while selecting host or client");

				return;

			case SwitchIds::MainMenuScreen::SessionList:
				if ((networkFlags & 4u) == 0)
				{
					fail("Wrong network state while searching sessions");
					return;
				}

				if (Network_UpdateSessionList())
					Screen_UpdateGui();

				return;

			default:
				if (currentScreen < 14 || currentScreen > 17)
					return;

				break;
		}

		if (NNetwork::Network_IsHost())
		{
			if ((networkFlags & 2u) == 0)
			{
				fail("Wrong network state while waiting for game start while hosting");
				return;
			}
		}
		else
		{
			if ((networkFlags & 8u) == 0)
			{
				fail("Wrong network state while waiting for game start while connected");
				return;
			}
		}

		bool rosterChanged = false;

		if (readWord(NC2Layout::MainMenuManagerOffset::PlayerChangeCount) != GetNetworkInstance()->playerChangeCount)
		{
			if (currentScreen == 16 || currentScreen == 17)
			{
				fail("Player left session while transfering savegame");
				return;
			}

			if (!Network_UpdatePlayerList())
			{
				fail("Update player list failed");

				return;
			}

			rosterChanged = true;
			Screen_UpdateGui();
		}

		const auto hasPlayer = [&readWord](std::uint32_t playerId) -> bool
		{
			const std::uint32_t playerCount = readWord(NC2Layout::MainMenuManagerOffset::PlayerCount);

			for (std::uint32_t index = 0; index < playerCount; ++index)
			{
				if (readWord(NC2Layout::MainMenuManagerOffset::FirstPlayerId + index * sizeof(NC2MainMenuGuiManager::SMenuNetworkPlayerStorage)) == playerId)
					return true;
			}

			return false;
		};

		const std::uint32_t selectedPlayerId = readWord(NC2Layout::MainMenuManagerOffset::SelectedPlayerId);

		if (selectedPlayerId != 0 && !hasPlayer(selectedPlayerId))
			writeWord(NC2Layout::MainMenuManagerOffset::SelectedPlayerId, 0);

		bool assignmentsChanged = false;

		for (std::uint32_t index = 0; index < 20; ++index)
		{
			auto& playerId = lobbyData.players[index].networkPlayerId;

			if (playerId != 0 && !hasPlayer(playerId))
			{
				playerId = 0;
				assignmentsChanged = true;
			}
		}

		if (assignmentsChanged)
		{
			Screen_UpdateGui();
			Network_SendLobbyData();
		}

		if (rosterChanged && currentScreen == SwitchIds::MainMenuScreen::Lobby)
			NRemaster::GameSetup::AutoAssignPlayers(*this);

		if (currentScreen == 14)
		{
			if (transferIsHost != static_cast<std::uint8_t>(NNetwork::Network_IsHost()))
			{
				if (NNetwork::Network_IsHost())
					Network_ClearLobbyData();

				transferIsHost = static_cast<std::uint8_t>(NNetwork::Network_IsHost());
			}
		}

		if (currentScreen == 15 && NNetwork::Network_IsHost())
		{
			bool allPlayersAssigned = true;
			const std::uint32_t playerCount = readWord(NC2Layout::MainMenuManagerOffset::PlayerCount);

			for (std::uint32_t playerIndex = 0; playerIndex < playerCount; ++playerIndex)
			{
				const std::uint32_t playerId = readWord(NC2Layout::MainMenuManagerOffset::FirstPlayerId + playerIndex * sizeof(NC2MainMenuGuiManager::SMenuNetworkPlayerStorage));
				bool assigned = false;

				for (std::uint32_t slot = 0; slot < 20; ++slot)
				{
					if (lobbyData.players[slot].networkPlayerId == playerId)
					{
						assigned = true;
						break;
					}
				}

				if (!assigned)
				{
					allPlayersAssigned = false;
					break;
				}
			}

			if (allPlayersAssigned)
			{
				if (lobbyData.mode == 2u)
				{
					sTheObjectPtr->Screen_ChangeTo(16, false);

					std::uint32_t message[360 / sizeof(std::uint32_t)] = { };
					message[0] = 4;

					NNetwork::SendDynamicNetworkMessage(&gDynamicNetworkData, 0, message, sizeof(message));
				}
				else
				{
					const NC2Logic::SCleanMapInfoData* mapInformation = nullptr;

					if (lobbyData.mapGuid.IsValid())
						mapInformation = NC2Logic::gCleanMapsManager->CleanMapList_GetInfoPtrByGuid(lobbyData.mapGuid);

					if (mapInformation != nullptr && (mapInformation->mapTypes & NXBasics::BitMask::Bit6) != 0 && mapInformation->userMap != 0)
					{
						sTheObjectPtr->Screen_ChangeTo(17, false);

						std::uint32_t message[360 / sizeof(std::uint32_t)] = { };
						message[0] = 5;

						NNetwork::SendDynamicNetworkMessage(&gDynamicNetworkData, 0, message, sizeof(message));
					}
					else if (transferFlags[0] == 0)
					{
						transferFlags[0] = 1;

						NNetwork::BroadcastControlMessage8(&gDynamicNetworkData);

						const auto message = NNetwork::Lobby::MakeMessage(*this, true);
						NNetwork::SendDynamicNetworkMessage(&gDynamicNetworkData, 0, message.data(), sizeof(message));
					}
				}
			}
		}

		// Process transfers after the lobby has selected the next screen.
		l_Transfer_Update();
	}

	// Original function: FUN_004d85cf
	// Extracted block: 004d86a7 through 004d8917.
	void CGuiManager::l_Network_ProcessDataMessages()
	{
		NNetwork::SDynamicDataMessage* messages = nullptr;
		std::uint32_t messageCount = 0;

		NNetwork::GetDynamicNetworkMessages(&gDynamicNetworkData, &messages, &messageCount);

		for (std::uint32_t index = 0; index < messageCount; ++index)
		{
			const NNetwork::SDynamicDataMessage& message = messages[index];

			if (message.checksumMismatch != 0)
				Debug_ErrorString_Add("CRC-32 check failed - message data is damaged");

			std::uint32_t messageType;
			std::memcpy(&messageType, message.payload, sizeof(messageType));

			switch (messageType)
			{
				case SwitchIds::MenuNetworkMessage::LobbyData:
				{
					bool start = false;

					if (message.checksumMismatch != 0 || message.sender != NNetwork::Network_GetHostPlayerId() || !NNetwork::Lobby::ReadMessage(*this, message.payload, message.payloadSize, start))
						break;

					// Rebuild elements for the newly initialized screen.
					Screen_UpdateGui();

					if (!start)
						break;

					if (lobbyData.mode == 1u || lobbyData.mode == 2u)
					{
						auto* master = NMasterControlProgram::CMasterControlProgram::sTheObjectPtr;
						const auto type = lobbyData.mode == 1u ? SwitchIds::GameStartupMode::MultiplayerMap : SwitchIds::GameStartupMode::MultiplayerContinue;
						master->PendingGame() = lobbyData.BuildStartup(type, NNetwork::Network_GetLocalPlayerId());
						master->System_ProgramState_ChangeNextTimePossible(NMasterControlProgram::TProgramState::Game, false);
					}

					if (NMasterPropertyManager::CPropertyManager::sTheObjectPtr->Property_GetIntegerValue("music_mode") == 2)
						NMasterPropertyManager::CPropertyManager::sTheObjectPtr->Property_Add("music_mode", true, NGameMusic::Disc() ? 3 : 1, nullptr);

					break;
				}

				case SwitchIds::MenuNetworkMessage::RequestLobbyData:
				{
					if (!NNetwork::Network_IsHost())
						break;

					const auto response = NNetwork::Lobby::MakeMessage(*this, false);
					NNetwork::SendDynamicNetworkMessage(&gDynamicNetworkData, message.sender, response.data(), sizeof(response));
					break;
				}

				case SwitchIds::MenuNetworkMessage::Disconnected:
					Screen_ChangeTo(0x15, true);
					break;

				case SwitchIds::MenuNetworkMessage::StartUpload:
					if (!NNetwork::Network_IsHost())
						Screen_ChangeTo(0x10, false);

					break;

				case SwitchIds::MenuNetworkMessage::StartDownload:
					if (!NNetwork::Network_IsHost())
						Screen_ChangeTo(0x11, false);

					break;

				default:
					break;
			}
		}

		if (messages != nullptr)
			NXBasics::Runtime_Free(messages);
	}

	// Original function: FUN_004d85cf
	// Extracted transfer section beginning at 004d8d5e.
	void CGuiManager::l_Transfer_Update()
	{
		if (currentScreen == 16)
		{
			const std::uint8_t isHost = static_cast<std::uint8_t>(NNetwork::Network_IsHost());

			if (transferIsHost != isHost)
			{
				Screen_ChangeTo(18, true);
				Debug_ErrorString_Add("Host changed while transfering savegame");
				return;
			}

			// Preserve the second host query performed by the original.

			if (NNetwork::Network_IsHost())
			{
				l_Transfer_UpdateUpload(false);
			}
			else
			{
				l_Transfer_UpdateDownload(false);
			}
		}

		// Re-read the screen after the savegame branch.

		if (currentScreen == 17)
		{
			const std::uint8_t isHost = static_cast<std::uint8_t>(NNetwork::Network_IsHost());

			if (transferIsHost != isHost)
			{
				Screen_ChangeTo(18, true);
				Debug_ErrorString_Add("Host changed while transfering user map");

				return;
			}

			if (NNetwork::Network_IsHost())
			{
				l_Transfer_UpdateUpload(true);
			}
			else
			{
				l_Transfer_UpdateDownload(true);
			}
		}
	}

	// Original function: FUN_004d85cf
	// Extracted blocks: 004d8f13 through 004d9053 and 004d924e through 004d950f.
	void CGuiManager::l_Transfer_UpdateDownload(bool userMap)
	{
		const std::uint32_t requestedFlag = userMap ? 5u : 2u;
		const std::uint32_t completedFlag = userMap ? 6u : 3u;

		if (transferFlags[requestedFlag] == 0 || transferFlags[completedFlag] != 0)
			return;

		const auto reportFailure = [this](const char* text)
		{
			// The original changes the singleton's screen and logs on this object.
			sTheObjectPtr->Screen_ChangeTo(18, true);
			Debug_ErrorString_Add(text);
		};

		if (fileTransferManager == nullptr || fileTransferManager->serviceState != 1)
		{
			reportFailure(userMap ? "Clean map transfer failed! Transfer not started!" : "Savegame transfer failed! Transfer not started!");
			return;
		}

		const NNetwork::SFileTransferInfo* info = fileTransferManager->GetTransferInfo(&transferId);

		if (info == nullptr)
		{
			reportFailure(userMap ? "Clean map transfer failed! Could not get description!" : "Savegame transfer failed! Could not get description!");
			return;
		}

		if (info->fileSize == 0 || info->transferredBytes != info->fileSize)
			return;

		if (info->expectedChecksum != info->checksum)
		{
			reportFailure(userMap ? "Clean map transfer failed! Checksum do not match!" : "Savegame transfer failed! Checksum do not match!");
			return;
		}

		transferFlags[completedFlag] = 1;

		if (fileTransferManager != nullptr)
		{
			fileTransferManager->~CFileTransferManager();
			NXBasics::Runtime_Free(fileTransferManager);
		}

		fileTransferManager = nullptr;

		char compressedFileName[260];

		NNetwork::CFileCompressor compressor;

		if (!userMap)
		{
			NC2Logic::gSavegamesManager->Tool_CreateFullSavegameFilename("sys_continue", compressedFileName);
			std::strcat(compressedFileName, ".c2p");

			const std::int32_t result = compressor.DecompressFile(compressedFileName);

			if (result != 0)
			{
				reportFailure("Savegame decompression failed! File I/O error!");
				return;
			}

			// Refresh saved-game metadata only after a successful decode.
			NC2Logic::gSavegamesManager->SavegameList_Update(2, true);

			return;
		}

		std::strcpy(compressedFileName, NC2Logic::IO_Tool_GetUserMapDirectoryNamePtr());
		std::strcat(compressedFileName, OriginalStrings::WindowsRootPath);
		std::strcat(compressedFileName, "transdat");
		std::strcat(compressedFileName, ".c2p");

		const std::int32_t result = compressor.DecompressFile(compressedFileName);

		if (result != 0)
		{
			reportFailure("Map decompression failed! File I/O error!");
		}
		else
		{
			char archiveFileName[260];
			char destinationFileName[260];

			NXBasics::Runtime_PrintString(archiveFileName, OriginalStrings::DirectoryAndFileNameFormat, NC2Logic::IO_Tool_GetUserMapDirectoryNamePtr(), "transdat");

			{
				auto archive = NXBasics::MountArchive(archiveFileName);
				NXBasics::CIniFileReader reader("currentusermap\\map.ini", nullptr, false, nullptr, nullptr);

				if (archive && reader.IsLoaded() && reader.SearchGroup("logiccontrol") && reader.SearchCommand("mapguid"))
				{
					std::uint8_t mapGuid[16];

					for (std::uint32_t index = 0; index < 16; ++index)
					{
						mapGuid[index] = static_cast<std::uint8_t>(reader.GetInt());
					}

					NXBasics::Runtime_PrintString(destinationFileName, "%s\\usermap_%d_%d_%d_%d_%d_%d_%d_%d_%d_%d_%d_%d_%d_%d_%d_%d.c2m", NC2Logic::IO_Tool_GetUserMapDirectoryNamePtr(), static_cast<int>(mapGuid[0]), static_cast<int>(mapGuid[1]), static_cast<int>(mapGuid[2]), static_cast<int>(mapGuid[3]), static_cast<int>(mapGuid[4]), static_cast<int>(mapGuid[5]), static_cast<int>(mapGuid[6]), static_cast<int>(mapGuid[7]), static_cast<int>(mapGuid[8]), static_cast<int>(mapGuid[9]), static_cast<int>(mapGuid[10]), static_cast<int>(mapGuid[11]), static_cast<int>(mapGuid[12]), static_cast<int>(mapGuid[13]), static_cast<int>(mapGuid[14]), static_cast<int>(mapGuid[15]));
				}
				else
				{
					NXBasics::Runtime_PrintString(destinationFileName, "%s\\transfered.c2m", NC2Logic::IO_Tool_GetUserMapDirectoryNamePtr());
				}
			}

			// Close the archive before renaming the downloaded file.
			NXBasics::Runtime_RenameFile(archiveFileName, destinationFileName);
		}

		// The original refreshes the map list after either decompression outcome.
		NC2Logic::gCleanMapsManager->CleanMapList_Update();
	}

	// Original function: FUN_004d85cf
	// Extracted host blocks: 004d8d98 through 004d8f13 and 004d908b through 004d924e.
	void CGuiManager::l_Transfer_UpdateUpload(bool userMap)
	{
		const std::uint32_t uploadFlag = userMap ? 4u : 1u;

		if (transferFlags[uploadFlag] == 0 || transferFlags[0] != 0 || fileTransferManager == nullptr)
			return;

		const auto* objectBytes = reinterpret_cast<const std::byte*>(this);

		std::uint32_t playerCount;
		std::memcpy(&playerCount, objectBytes + NC2Layout::MainMenuManagerOffset::PlayerCount, sizeof(playerCount));

		std::uint32_t expectedTransfers = 0;

		// Preserve the original player-record accesses without guessing their types.
		const std::byte* playerFields = objectBytes + NC2Layout::MainMenuManagerOffset::FirstPlayerHostFlag;

		for (std::uint32_t index = 0; index < playerCount; ++index)
		{
			std::uint32_t playerId;
			std::memcpy(&playerId, playerFields + 2, sizeof(playerId));

			if (playerId != 0 && playerFields[0] == std::byte{ 0 })
				++expectedTransfers;

			playerFields += NC2Layout::MainMenuManagerOffset::ProviderRows;
		}

		NNetwork::SFileTransferNode jobs[20];
		std::uint32_t jobCount = 20;

		fileTransferManager->GetTransferList(jobs, &jobCount);

		std::uint32_t completedTransfers = 0;

		for (std::uint32_t index = 0; index < jobCount; ++index)
		{
			if (jobs[index].state == 1)
			{
				++completedTransfers;
			}
			else if (jobs[index].state == 14)
			{
				sTheObjectPtr->Screen_ChangeTo(18, true);
				Debug_ErrorString_Add(userMap ? "Clean map transfer failed!" : "Savegame transfer failed!");

				// The original continues evaluating the copied job list.
			}
		}

		// The original destroys all twenty copied payloads in reverse order.

		for (std::uint32_t index = 20; index != 0;)
		{
			NNetwork::SFileTransferNode& job = jobs[--index];

			if (job.fileName != nullptr)
			{
				NXBasics::Runtime_Free(job.fileName);
				job.fileName = nullptr;
			}

			if (job.path24 != nullptr)
			{
				NXBasics::Runtime_Free(job.path24);
				job.path24 = nullptr;
			}
		}

		if (completedTransfers != expectedTransfers)
			return;

		if (fileTransferManager != nullptr)
		{
			fileTransferManager->~CFileTransferManager();
			NXBasics::Runtime_Free(fileTransferManager);
			fileTransferManager = nullptr;
		}

		if (transferFlags[0] != 0)
		{

			return;
		}

		transferFlags[0] = 1;

		NNetwork::BroadcastControlMessage8(&gDynamicNetworkData);

		const auto message = NNetwork::Lobby::MakeMessage(*this, true);
		NNetwork::SendDynamicNetworkMessage(&gDynamicNetworkData, 0, message.data(), sizeof(message));

		if (userMap)
		{
			char fileName[260];

			NXBasics::Runtime_PrintString(fileName, OriginalStrings::DirectoryAndFileNameFormat, NC2Logic::IO_Tool_GetUserMapDirectoryNamePtr(), "transdat");
			NXBasics::Runtime_RemoveFile(fileName);

			std::strcat(fileName, ".c2p");
			NXBasics::Runtime_RemoveFile(fileName);
		}
	}

	// Original function: FUN_004d9605
	void CGuiManager::l_Network_Draw()
	{
		if (!Screen_IsMultiPlayerScreen())
		{

			return;
		}

		const auto& guiResources = NC2GuiToolsBase::CGuiBaseDataManager::mStaticVars.resources;

		const auto readWord = [](const void* object, std::size_t offset) -> std::uint32_t
		{
			std::uint32_t value;
			std::memcpy(&value, static_cast<const std::byte*>(object) + offset, sizeof(value));

			return value;
		};

		const auto signedWord = [](std::uint32_t value) -> std::int32_t
		{

			return NXBasics::Runtime_TimeSigned32(value);
		};

		const auto desktop = [this]() -> NXBasics::CBitmap*
		{

			return reinterpret_cast<NXBasics::CBitmap*>(Debug_GetDesktopBitmapPtr());
		};

		const auto defaultColour = [&guiResources]() -> const NXBasics::SColorRGB*
		{

			return reinterpret_cast<const NXBasics::SColorRGB*>(reinterpret_cast<const std::byte*>(guiResources.fontWhitePalette) + NXBasics::PaletteOffset::Colors + 255u * 4u);
		};

		const auto drawText = [&](NXBasics::CBitmap* bitmap, auto* font, std::int32_t x, std::int32_t y, const char* text)
		{
			bitmap->Text_Print(font, defaultColour(), x, y, text);
		};

		const auto drawFormatted = [&](NXBasics::CBitmap* bitmap, auto* font, std::int32_t x, std::int32_t y, const char* format, auto... arguments)
		{
			bitmap->Text_PrintV(font, defaultColour(), x, y, format, arguments...);
		};

		const auto drawCursor = [&](auto* font, std::uint32_t x, std::uint32_t y, std::int32_t length, NXBasics::CBitmap* bitmap)
		{
			const std::uint8_t intensity = ((::NRemaster::Platform::Milliseconds() / 200u) & 1u) != 0 ? 255 : 100;
			const NXBasics::SColorRGB colour(intensity, intensity, intensity);
			const std::uint32_t cursorX = x + textInput.GetCursorPixelPosition(font);

			if (bitmap == nullptr)
				bitmap = desktop();

			bitmap->Draw_VerticalLine(signedWord(cursorX), y, length, colour);
		};

		auto* inputFont = guiResources.font10;

		if (currentScreen == 9)
		{
			std::int32_t y = signedWord(static_cast<std::uint32_t>(mStaticVars.displayHeight)) / 2 - 50;
			const auto* colour = defaultColour();
			const char* text = NC2GuiToolsBase::StringTool_GetMainMenuStringPtr(0xD1);

			desktop()->Text_Print(inputFont, colour, 56, y, text);

			y += 30;
			colour = defaultColour();
			text = Network_GetCallsign();

			desktop()->Text_Print(inputFont, colour, 66, y, text);
			drawCursor(inputFont, 66, static_cast<std::uint32_t>(y), 16, nullptr);
		}

		if (currentScreen == 12)
		{
			std::int32_t y = signedWord(static_cast<std::uint32_t>(mStaticVars.displayHeight)) / 2 - 50;
			const auto* colour = defaultColour();
			const char* text = NC2GuiToolsBase::StringTool_GetMainMenuStringPtr(0xD2);

			desktop()->Text_Print(inputFont, colour, 56, y, text);

			y += 16;
			colour = defaultColour();
			text = NC2GuiToolsBase::StringTool_GetMainMenuStringPtr(0xD3);

			desktop()->Text_Print(inputFont, colour, 56, y, text);

			y += 30;
			colour = defaultColour();
			text = Network_GetSessionName();

			desktop()->Text_Print(inputFont, colour, 66, y, text);
			drawCursor(inputFont, 66, static_cast<std::uint32_t>(y), 16, nullptr);
		}

		const std::int32_t chatY = signedWord(readWord(desktop(), 0x14)) / 2 + 80;
		const std::int32_t informationY = signedWord(readWord(desktop(), 0x14)) / 2 + 210;
		auto* informationFont = guiResources.font08;

		const auto drawTransferProgress = [&](bool userMap)
		{
			std::int32_t y = signedWord(static_cast<std::uint32_t>(mStaticVars.displayHeight)) / 2 - 70;
			NXBasics::CBitmap* bitmap = desktop();
			auto* font = guiResources.font08;

			if (NNetwork::Network_IsHost())
			{
				const std::size_t startedFlag = userMap ? 4 : 1;

				if (transferFlags[startedFlag] != 0 && fileTransferManager != nullptr)
				{
					NNetwork::SFileTransferNode transfers[20];

					for (auto& transfer : transfers)
					{
						std::memset(&transfer.fileName, 0, sizeof(NNetwork::SFileTransferInfo));
					}

					std::uint32_t count = 20;
					fileTransferManager->GetTransferList(transfers, &count);

					const std::uint32_t now = ::NRemaster::Platform::Milliseconds();

					for (std::uint32_t index = 0; index < count; ++index)
					{
						char text[100];
						std::strcpy(text, NC2GuiToolsBase::StringTool_GetMainMenuStringPtr(0xC9));

						const auto& transfer = transfers[index];
						const char* playerName = Network_GetPlayerName(transfer.peerId);
						const std::uint32_t transferred = transfer.transferredBytes;
						const std::uint32_t size = transfer.fileSize;

						const std::uint32_t percent = size != 0 ? static_cast<std::uint32_t>((std::min)(std::uint64_t(100), std::uint64_t(transferred) * 100 / size)) : 0;
						const std::uint32_t elapsed = (now - transferStartTick) / 1000u;
						std::uint32_t estimatedTotal = percent != 0 ? (elapsed * 100u) / percent : 3600u;

						if (estimatedTotal >= 3600u)
							estimatedTotal = 3600u;

						if (transfer.state == 1)
						{
							NXBasics::Runtime_PrintString(text, NC2GuiToolsBase::StringTool_GetMainMenuStringPtr(0xCC), playerName);
						}
						else if (transfer.state == 13)
						{
							const std::uint32_t remaining = estimatedTotal > elapsed ? estimatedTotal - elapsed : 0;

							NXBasics::Runtime_PrintString(text, NC2GuiToolsBase::StringTool_GetMainMenuStringPtr(0xCA), playerName, percent, transferred >> 10, size >> 10, elapsed / 60u, elapsed % 60u, remaining / 60u, remaining % 60u);
						}
						else if (transfer.state == 14)
						{
							NXBasics::Runtime_PrintString(text, NC2GuiToolsBase::StringTool_GetMainMenuStringPtr(0xCB), playerName);
						}

						drawText(bitmap, font, 56, y, text);
						y = signedWord(static_cast<std::uint32_t>(y) + 20u);
					}

					// Release all twenty copied subobjects in reverse construction order.

					for (std::uint32_t index = 20; index != 0; --index)
					{
						auto& transfer = transfers[index - 1];

						if (transfer.fileName != nullptr)
						{
							NXBasics::Runtime_Free(transfer.fileName);
							transfer.fileName = nullptr;
						}

						if (transfer.path24 != nullptr)
						{
							NXBasics::Runtime_Free(transfer.path24);
							transfer.path24 = nullptr;
						}
					}
				}
			}
			else
			{
				char text[100];
				std::strcpy(text, NC2GuiToolsBase::StringTool_GetMainMenuStringPtr(0xCD));

				const std::size_t receivingFlag = userMap ? 5 : 2;
				const std::size_t finishedFlag = userMap ? 6 : 3;

				if (transferFlags[receivingFlag] != 0 && transferFlags[finishedFlag] == 0 && fileTransferManager != nullptr && fileTransferManager->serviceState == 1)
				{
					NNetwork::SFileTransferInfo* info = fileTransferManager->GetTransferInfo(&transferId);

					if (info != nullptr)
					{
						if (info->fileSize == 0)
						{
							std::strcpy(text, NC2GuiToolsBase::StringTool_GetMainMenuStringPtr(0xCE));
						}
						else
						{
							const std::uint32_t percent = static_cast<std::uint32_t>((std::min)(std::uint64_t(100), std::uint64_t(info->transferredBytes) * 100 / info->fileSize));
							const std::uint32_t elapsed = (::NRemaster::Platform::Milliseconds() - transferStartTick) / 1000u;
							std::uint32_t estimatedTotal = percent != 0 ? (elapsed * 100u) / percent : 3600u;

							if (estimatedTotal >= 3600u)
								estimatedTotal = 3600u;

							const std::uint32_t remaining = estimatedTotal > elapsed ? estimatedTotal - elapsed : 0;

							NXBasics::Runtime_PrintString(text, NC2GuiToolsBase::StringTool_GetMainMenuStringPtr(0xCF), percent, info->transferredBytes >> 10, info->fileSize >> 10, elapsed / 60u, elapsed % 60u, remaining / 60u, remaining % 60u);
						}
					}
				}

				if (transferFlags[finishedFlag] != 0)
					std::strcpy(text, NC2GuiToolsBase::StringTool_GetMainMenuStringPtr(0xD0));

				drawText(bitmap, font, 56, y, text);
			}

			::Sleep(50);
		};

		{
			const std::int32_t width = signedWord(readWord(desktop(), 0x10) - 370u);
			const NXBasics::SRectangle rectangle(360, informationY, width, 80);
			NXBasics::CBitmap informationBitmap(desktop(), rectangle);

			informationBitmap.Tool_Darken();
			NC2GuiToolsBase::DrawTool_DrawFrame(&informationBitmap, informationBitmap.GetRectangle(), 2);

			::GetNetworkInstance();

			// Remaster: adapter lists and localized status text can exceed the original 100-byte buffer.
			std::string statusText;

			const std::uint32_t flags = NNetwork::Network_GetFlags();

			const auto appendStatus = [&](std::uint32_t flag, std::uint32_t textId)
			{
				if ((flags & flag) == 0)
				{

					return;
				}

				if (!statusText.empty())
					statusText += ", ";

				statusText += NC2GuiToolsBase::StringTool_GetMainMenuStringPtr(textId);
			};

			appendStatus(1, 0xD6);
			appendStatus(4, 0xD7);
			appendStatus(8, 0xD8);
			appendStatus(2, 0xD9);

			if (statusText.empty())
				statusText += NC2GuiToolsBase::StringTool_GetMainMenuStringPtr(0xDA);

			drawFormatted(&informationBitmap, informationFont, 4, 2, "%s: <%s>", NC2GuiToolsBase::StringTool_GetMainMenuStringPtr(0xBB), statusText.c_str());

			std::uint32_t y = 14;

			for (std::uint32_t index = 0; index < errorCount; ++index)
			{
				drawFormatted(&informationBitmap, informationFont, 4, signedWord(y), "%s %d: <%s>", NC2GuiToolsBase::StringTool_GetMainMenuStringPtr(0xBC), index, errorTexts[index]);
				y += 12;
			}

			if (currentScreen == 13 && Network_SelectedProviderIsTcpIp())
			{
				const char* sessionName = Network_GetSessionName();

				drawFormatted(&informationBitmap, informationFont, 4, signedWord(y), "%s: <%s>", NC2GuiToolsBase::StringTool_GetMainMenuStringPtr(0xBD), sessionName);
				y += 12;
			}

			statusText = NC2GuiToolsBase::StringTool_GetMainMenuStringPtr(0xBE);
			statusText += ": ";

			char address[128];
			std::uint32_t addressCount = 0;

			while (NNetwork::GetNetworkIPAddress(addressCount, address, sizeof(address)))
			{
				if (addressCount != 0)
					statusText += ", ";

				statusText += address;
				++addressCount;
			}

			if (addressCount != 0)
			{
				drawText(&informationBitmap, informationFont, 4, signedWord(y), statusText.c_str());
				y += 12;
			}

			if (currentScreen == 14)
			{
				if (lobbyData.mapGuid.IsValid())
				{
					auto* map = NC2Logic::gCleanMapsManager->CleanMapList_GetInfoPtrByGuid(lobbyData.mapGuid);

					if (map != nullptr)
					{
						char mapName[100];
						map->Tool_GetMapName(mapName);

						drawFormatted(&informationBitmap, informationFont, 4, signedWord(y), "%s: %s", NC2GuiToolsBase::StringTool_GetMainMenuStringPtr(0xC2), mapName);
					}
					else
					{
						drawText(&informationBitmap, informationFont, 4, signedWord(y), NC2GuiToolsBase::StringTool_GetMainMenuStringPtr(0xC3));
					}
				}
				else
				{
					const std::uint32_t mapIdValue = lobbyData.savegameId;

					if (mapIdValue != 0)
					{
						auto* map = NC2Logic::gSavegamesManager->GetSavegameInfoPtrByUniqueId(mapIdValue);

						if (map != nullptr)
						{
							const char* mapName = map->header.mapName;

							drawFormatted(&informationBitmap, informationFont, 4, signedWord(y), "%s: %s", NC2GuiToolsBase::StringTool_GetMainMenuStringPtr(0xC4), mapName);
						}
						else
						{
							drawText(&informationBitmap, informationFont, 4, signedWord(y), NC2GuiToolsBase::StringTool_GetMainMenuStringPtr(0xC5));
						}
					}
					else
					{
						// The original passes this localized text as a format string.
						drawFormatted(&informationBitmap, informationFont, 4, signedWord(y), NC2GuiToolsBase::StringTool_GetMainMenuStringPtr(0xC6));
					}
				}

				y += 12;

				if (lobbyData.mapGuid.IsValid())
				{
					const std::uint32_t mode = lobbyData.difficulty;

					if (mode <= 2)
					{
						const char* modeText = NC2GuiToolsBase::StringTool_GetOdin001StringPtr(0x1B + mode * 2u);

						if (modeText != nullptr)
							drawFormatted(&informationBitmap, informationFont, 4, signedWord(y), "%s: %s", NC2GuiToolsBase::StringTool_GetOdin001StringPtr(0x1A), modeText);
					}
				}
			}

			if (currentScreen == 16)
				drawTransferProgress(false);

			if (currentScreen == 17)
				drawTransferProgress(true);
		}

		if (currentScreen == 14 || currentScreen == 16 || currentScreen == 17)
		{
			const std::int32_t width = signedWord(readWord(desktop(), 0x10) - 370u);
			const NXBasics::SRectangle rectangle(360, chatY, width, 120);
			NXBasics::CBitmap chatBitmap(desktop(), rectangle);

			chatBitmap.Tool_Darken();
			NC2GuiToolsBase::DrawTool_DrawFrame(&chatBitmap, chatBitmap.GetRectangle(), 2);

			auto* font = guiResources.font08;

			drawText(&chatBitmap, font, 4, 2, OriginalStrings::RightArrow);
			drawText(&chatBitmap, font, 14, 2, textInput.GetString());
			drawCursor(font, 14, 4, 12, &chatBitmap);

			font = guiResources.font08;
			std::uint32_t y = 14;
			const std::byte* recordText = chatHistoryStorage + 8;

			for (std::uint32_t index = 0; index < readWord(chatHistoryStorage, 0); ++index)
			{
				NXBasics::SColorRGB colour(0, 0, 0);
				std::memcpy(&colour, defaultColour(), sizeof(colour));

				const std::uint32_t count = readWord(chatHistoryStorage, 0);
				const std::uint32_t type = index < count ? readWord(recordText - 4, 0) : 0;

				if (type == 1)
				{
					std::memcpy(&colour, reinterpret_cast<const std::byte*>(guiResources.fontDimmedPalette) + NXBasics::PaletteOffset::Colors + 255u * 4u, sizeof(colour));
				}
				else if (type == 2)
				{
					std::memcpy(&colour, reinterpret_cast<const std::byte*>(guiResources.fontRedPalette) + NXBasics::PaletteOffset::Colors + 255u * 4u, sizeof(colour));
				}

				const char* text = index < count ? reinterpret_cast<const char*>(recordText) : nullptr;

				chatBitmap.Text_Print(font, &colour, 4, signedWord(y), text);

				y += 10;
				recordText += 0x74;
			}
		}
	}
}