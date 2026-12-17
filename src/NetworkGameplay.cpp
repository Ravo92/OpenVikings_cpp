#include "NetworkGameplay.h"
#include "NetworkShutdown.h"
#include "NetworkSynchronization.h"
#include "C2Debug.h"
#include "C2EngineObjectData.h"
#include "C2GameChecksum.h"
#include "C2GameControlNetwork.h"
#include "C2GameState.h"
#include "C2GameTime.h"
#include "C2LifetimeAccess.h"
#include "C2LifetimeGlobals.h"
#include "C2LogicObjectArrays.h"
#include "C2ObjectLayout.h"
#include "C2RuntimeConstants.h"
#include "C2UserMessageAccess.h"
#include "C2UserNetworkCommandAccess.h"
#include "GuiToolsBase.h"
#include "InGameGuiManager.h"
#include "MasterControlProgram.h"
#include "SwitchIdentifiers.h"
#include "XCrtFileAccess.h"
#include "XNumericConstants.h"

#include <cstring>
#include <iterator>

namespace NC2Logic
{
	// FUN_00411829 drains system, deferred and ordinary commands in priority order.
	void __fastcall UserNetworkCommandManager_SendCommands(void* manager, void* /*unusedEdx*/)
	{
		if (gGameStaticVars.networkGame == 0)
			return;

		auto* system = reinterpret_cast<NXBasics::CListBase*>(static_cast<std::byte*>(manager) + NC2Layout::UserNetworkCommandManagerOffset::SystemQueue);
		auto* deferred = reinterpret_cast<NXBasics::CListBase*>(static_cast<std::byte*>(manager) + NC2Layout::UserNetworkCommandManagerOffset::DeferredQueue);
		auto* ordinary = reinterpret_cast<NXBasics::CListBase*>(static_cast<std::byte*>(manager) + NC2Layout::UserNetworkCommandManagerOffset::OrdinaryQueue);
		auto count = ordinary->GetCount() + deferred->GetCount() + system->GetCount();

		if (count > NC2Runtime::NetworkCommandLimits::PacketCommandsUnsigned)
			count = NC2Runtime::NetworkCommandLimits::PacketCommandsUnsigned;

		const auto size = count * NC2Layout::RecordSize::UserNetworkCommand + NC2Layout::RecordSize::NetworkCommandPacketHeaderUnsigned;
		auto* packet = static_cast<std::byte*>(NXBasics::Runtime_Allocate(size));

		if (packet == nullptr)
		{

			return;
		}

		std::memcpy(packet, &count, NC2Layout::RecordSize::NetworkCommandPacketHeader);
		auto* destination = packet + NC2Layout::NetworkCommandPacketOffset::Commands;

		for (std::uint32_t index = 0; index < count; ++index)
		{
			auto* list = ordinary;

			if (deferred->GetCount() != 0)
				list = deferred;

			if (system->GetCount() != 0)
				list = system;

			void* command = list->l_Base_GetStartElement();
			list->l_Base_RemoveElement(command);
			std::memcpy(destination, command, NC2Layout::RecordSize::UserNetworkCommandSigned);
			destination += NC2Layout::RecordSize::UserNetworkCommandSigned;
			NXBasics::Runtime_Free(command);
		}

		NNetwork::SendDynamicNetworkCommands(&gDynamicNetworkData, packet, size);
		NXBasics::Runtime_Free(packet);
	}

	// Original function: FUN_004118f6; validate the command count against each received payload.
	bool __fastcall UserNetworkCommandManager_ReceiveCommands(void* manager, void* /*unusedEdx*/)
	{
		using namespace NC2Lifetime;

		if (gGameStaticVars.networkGame == 0)
			return true;

		NNetwork::UpdateDynamicNetwork(&gDynamicNetworkData, false);
		NNetwork::SDynamicSlot* slots = nullptr;
		std::uint32_t slotCount = 0;

		if (!NNetwork::TakeDynamicNetworkCommands(&gDynamicNetworkData, &slots, &slotCount))
			return false;

		for (std::uint32_t slot = 0; slot < slotCount; ++slot)
		{
			if (slots[slot].playerId == NXBasics::IntegerRange::UInt32Maximum)
				continue;

			if (slots[slot].payloadByteCount < NC2Layout::RecordSize::NetworkCommandPacketHeaderUnsigned)
			{
				NXBasics::Runtime_Free(slots);
				return false;
			}

			const auto count = Read<std::uint32_t>(slots[slot].data, NC2Layout::NetworkCommandPacketOffset::Count);

			if (count > (slots[slot].payloadByteCount - NC2Layout::RecordSize::NetworkCommandPacketHeaderUnsigned) / NC2Layout::RecordSize::UserNetworkCommand)
			{
				NXBasics::Runtime_Free(slots);
				return false;
			}

			const auto* command = slots[slot].data + NC2Layout::NetworkCommandPacketOffset::Commands;

			for (std::uint32_t index = 0; index < count; ++index, command += NC2Layout::RecordSize::UserNetworkCommandSigned)
			{
				// Frequency is global deterministic state; only the session host may select it.

				if (Read<std::uint8_t>(command, 0) == SwitchIds::UserCommand::SetNetworkFrequency && slots[slot].playerId != NNetwork::Network_GetHostPlayerId())
					continue;

				UserNetworkCommandManager_Execute(manager, nullptr, command);
			}
		}

		if (slots != nullptr)
			NXBasics::Runtime_Free(slots);

		std::uint32_t players[NC2Runtime::NetworkCommandLimits::Players];
		std::uint32_t playerCount = 0;

		for (std::uint32_t player = 0; player < NC2Runtime::NetworkCommandLimits::Players; ++player)
		{
			if (GameControl_Player_IsNetworkPlayer(gGameControl, static_cast<std::int32_t>(player)))
				players[playerCount++] = player;
		}

		if (playerCount == 0)
			return true;

		for (std::uint32_t sample = 0; sample < NC2Runtime::NetworkCommandLimits::SamplesPerPlayer; ++sample)
		{
			const auto baseOffset = players[0] * NC2Layout::RecordSize::NetworkChecksumPlayerUnsigned + sample * NC2Layout::RecordSize::NetworkChecksumSampleUnsigned;
			const auto checksum = Read<std::uint32_t>(manager, baseOffset);
			const auto tick = Read<std::uint32_t>(manager, baseOffset + NC2Layout::NetworkChecksumSampleOffset::Tick);

			if (checksum == 0)
				continue;

			// Each matching checksum sample counts, including duplicates from one player.
			std::uint32_t matched = 1;
			std::uint32_t selectedTick = NXBasics::IntegerRange::UInt32Maximum;

			for (std::uint32_t player = 1; player < playerCount; ++player)
			{
				for (std::uint32_t otherSample = 0; otherSample < NC2Runtime::NetworkCommandLimits::SamplesPerPlayer; ++otherSample)
				{
					const auto offset = players[player] * NC2Layout::RecordSize::NetworkChecksumPlayerUnsigned + otherSample * NC2Layout::RecordSize::NetworkChecksumSampleUnsigned;
					const auto otherChecksum = Read<std::uint32_t>(manager, offset);
					const auto otherTick = Read<std::uint32_t>(manager, offset + NC2Layout::NetworkChecksumSampleOffset::Tick);

					if (otherChecksum == 0 || otherTick != tick)
						continue;

					if (otherChecksum == checksum)
					{
						++matched;
					}
					else
					{
						NNetwork::GetDynamicNetworkLocalPlayerId(&gDynamicNetworkData);
						C2Debug_WarningBoxV("Checksums do not match!\n\nReceived checksums:\n\nSlot %d: %8.8x - Gametick %d\nSlot %d: %8.8x - Gametick %d", players[0], checksum, tick, players[player], otherChecksum, otherTick);
						selectedTick = tick;
					}
				}
			}

			if (matched == playerCount)
			{
				selectedTick = tick;
				Write(manager, NC2Layout::UserNetworkCommandManagerOffset::LastVerifiedTick, tick);
			}

			if (selectedTick != NXBasics::IntegerRange::UInt32Maximum)
			{
				for (std::uint32_t player = 0; player < playerCount; ++player)
				{
					for (std::uint32_t otherSample = 0; otherSample < NC2Runtime::NetworkCommandLimits::SamplesPerPlayer; ++otherSample)
					{
						const auto offset = players[player] * NC2Layout::RecordSize::NetworkChecksumPlayerUnsigned + otherSample * NC2Layout::RecordSize::NetworkChecksumSampleUnsigned;

						if (Read<std::uint32_t>(manager, offset) != 0 && Read<std::uint32_t>(manager, offset + NC2Layout::NetworkChecksumSampleOffset::Tick) == selectedTick)
							std::memset(static_cast<std::byte*>(manager) + offset, 0, NC2Layout::RecordSize::NetworkChecksumSample);
					}
				}
			}
		}

		const auto currentTick = gGameTime.tick;

		if (currentTick > NC2Runtime::NetworkCommandLimits::ChecksumExpiryTicks)
		{
			for (std::uint32_t player = 0; player < playerCount; ++player)
			{
				for (std::uint32_t sample = 0; sample < NC2Runtime::NetworkCommandLimits::SamplesPerPlayer; ++sample)
				{
					const auto offset = players[player] * NC2Layout::RecordSize::NetworkChecksumPlayerUnsigned + sample * NC2Layout::RecordSize::NetworkChecksumSampleUnsigned;
					const auto tick = Read<std::uint32_t>(manager, offset + NC2Layout::NetworkChecksumSampleOffset::Tick);

					if (Read<std::uint32_t>(manager, offset) == 0 || tick >= currentTick - NC2Runtime::NetworkCommandLimits::ChecksumExpiryTicksUnsigned)
						continue;

					char message[300];
					NXBasics::Runtime_PrintString(message, ">> NET: TOO OLD CHECKSUM! (%d-%d)", players[player], tick / NC2Runtime::NetworkCommandLimits::TicksPerSecondUnsigned);
					NC2LogicExternals::External_Misc_SendToUserStringMessage(message, false);
					std::memset(static_cast<std::byte*>(manager) + offset, 0, NC2Layout::RecordSize::NetworkChecksumSample);
				}
			}
		}

		return true;
	}
}

struct SReceivedNetworkRecord
{
	std::uint32_t senderPlayerId;                            // +0x000
	std::uint16_t type;                                      // +0x004
	wchar_t text[NXBasics::IntegerRange::Int8MaximumSigned]; // +0x006
};

static_assert(sizeof(wchar_t) == 2);
static_assert(offsetof(SReceivedNetworkRecord, text) == 0x06);
static_assert(sizeof(SReceivedNetworkRecord) == 260);

using SQueuedNetworkMessage = NNetwork::SEventNode;

static_assert(sizeof(SQueuedNetworkMessage) == (sizeof(void*) == 8 ? 536 : 528));
static_assert(offsetof(SQueuedNetworkMessage, eventType) == 0x208);
static_assert(offsetof(SQueuedNetworkMessage, next) == (sizeof(void*) == 8 ? 528 : 0x20C));

static std::uint32_t GetNetworkMessageStringId(std::uint32_t messageType)
{
	switch (messageType)
	{
		case SwitchIds::NetworkEvent::Error:
			return 0x59;

		case SwitchIds::NetworkEvent::PlayerJoined:
			return 0x58;

		case SwitchIds::NetworkEvent::PlayerLeft:
		case SwitchIds::NetworkEvent::PlayerKicked:
		case SwitchIds::NetworkEvent::ConnectionLost:
		case SwitchIds::NetworkEvent::HostTerminatedSession:
		case SwitchIds::NetworkEvent::PlayerLostConnection:
			return 0x57;

		case SwitchIds::NetworkEvent::HostMigrated:
			return 0x5A;

		case SwitchIds::NetworkEvent::PlayerStoppedResponding:
			return 0x5B;

		case SwitchIds::NetworkEvent::HostUnavailable:
			return 0x5C;

		case SwitchIds::NetworkEvent::RecoverMissingCommands:
			return 0x5D;

		case SwitchIds::NetworkEvent::Timeout:
			return 0x5E;

		case SwitchIds::NetworkEvent::HostHandlingUnresponsivePlayer:
			return 0x5F;

		default:

			return 0;
	}
}

bool NNetwork::Network_SendText(std::uint16_t type, const char* text)
{
	// The first UTF-16 code unit identifies the record on the game chat channel.
	wchar_t record[128]{ };
	record[0] = static_cast<wchar_t>(type);
	CopyNetworkUtf8ToWide(record + 1, text, 127);

	return SendDynamicNetworkChatMessage(&gDynamicNetworkData, 0, record);
}

namespace NNetwork::Gameplay
{
	using namespace NC2Logic;
	using namespace NC2Lifetime;

	std::uint32_t HighestPlayerLatency()
	{
		std::uint32_t maximum = 0;
		const auto* players = static_cast<const std::byte*>(gDynamicNetworkData.playerInfoRecords);
		auto* network = GetNetworkInstance();

		for (std::uint32_t index = 0; index < gDynamicNetworkData.playerCount; ++index)
		{
			const auto player = NC2Lifetime::Read<NetworkPlayerId>(players, index * NC2Layout::RecordSize::NetworkPlayerUnsigned);

			if (player == 0 || player == NNetwork::Network_GetLocalPlayerId())
				continue;

			NetworkConnectionInfo connection;

			if (network->GetConnectionData(player, &connection) && connection.dwRoundTripLatencyMS > maximum)
				maximum = connection.dwRoundTripLatencyMS;
		}

		return maximum;
	}

	void SubmitChecksumIfDue()
	{
		const std::uint32_t speed = static_cast<std::uint32_t>(NXBasics::Runtime_TruncateDoubleToInt64(gGameTime.speed));

		if (speed && gGameTime.tick % (speed * 30u) == 0)
		{
			std::byte command[NC2Layout::RecordSize::UserNetworkCommandSigned]{ };
			command[0] = std::byte{ SwitchIds::UserCommand::SubmitGameChecksum };
			Write<std::uint32_t>(command, NC2Layout::GameChecksumCommandOffset::Checksum, Game_Checksum_Calculate());
			Write<std::uint32_t>(command, NC2Layout::GameChecksumCommandOffset::Tick, gGameTime.tick);
			Write<std::uint32_t>(command, NC2Layout::GameChecksumCommandOffset::NetworkPlayerId, NNetwork::GetDynamicNetworkLocalPlayerId(&gDynamicNetworkData));
			UserNetworkCommandManager_AddCommand(gUserNetworkCommandManager, nullptr, command, true, false);
		}
	}

	void BeginCycle()
	{
		AdvanceDynamicNetworkTick(&gDynamicNetworkData);
		UserNetworkCommandManager_SendCommands(gUserNetworkCommandManager, nullptr);
		GameTime_SetNetworkWaitFlag(false);
	}

	bool ReadyForTick(std::uint32_t now)
	{
		NNetwork::Synchronization::Update(now);
		const double speed = gGameTime.speed;

		if (!(speed >= 0.01) && now - gGameTime.networkBaseRealTime < 1000u)
		{
			gGameTime.lastRealTime = static_cast<double>(now);
			return false;
		}

		const std::uint32_t targetTick = gGameTime.networkBaseTick + GameTime_Network_GetTicksPerCycle();

		if (!(gGameTime.tick < targetTick && speed >= 0.01))
		{
			if (!UserNetworkCommandManager_ReceiveCommands(gUserNetworkCommandManager, nullptr))
			{
				gGameTime.lastRealTime = static_cast<double>(now);
				return false;
			}

			gGameTime.networkBaseTick = gGameTime.tick;
			gGameTime.networkBaseRealTime = now;
			BeginCycle();
		}

		return true;
	}

	void ProcessEvents(NMasterControlProgram::CMasterControlProgram& master)
	{
		if (gDynamicNetworkData.active != 0)
		{
			if (gDynamicNetworkData.receivedChatRecordCount > 0)
			{
				void* receivedBuffer = nullptr;
				std::uint32_t receivedRecordCount = 0;

				NNetwork::TakeDynamicNetworkTextRecords(&gDynamicNetworkData, &receivedBuffer, &receivedRecordCount);

				auto* receivedRecords = static_cast<SReceivedNetworkRecord*>(receivedBuffer);

				for (std::uint32_t index = 0; index < receivedRecordCount; ++index)
				{
					const SReceivedNetworkRecord& record = receivedRecords[index];

					char receivedText[128]{ };
					NNetwork::ConvertNetworkWideToUtf8(receivedText, record.text, static_cast<std::int32_t>(std::size(receivedText)));

					switch (record.type)
					{
						case SwitchIds::NetworkApplicationMessage::ChatText:
							NInGameGuiManager::CInGameGuiManager::sTheObjectPtr->MiscWindows_StringOutputWindow_PrintString(receivedText);
							NC2GuiToolsBase::FXTool_Chat();
							break;

						case SwitchIds::NetworkApplicationMessage::DebugHumanCommand:
						{
							const int controllingPlayerId = NXBasics::Runtime_StringToInteger(receivedText);

							int humanIndex = -1;
							int validationValue = 0;
							char* commandText = nullptr;

							char* firstSeparator = std::strchr(receivedText, ':');

							if (firstSeparator != nullptr)
							{
								++firstSeparator;
								humanIndex = NXBasics::Runtime_StringToInteger(firstSeparator);

								char* secondSeparator = std::strchr(firstSeparator, ':');

								if (secondSeparator != nullptr)
								{
									++secondSeparator;
									validationValue = NXBasics::Runtime_StringToInteger(secondSeparator);

									char* thirdSeparator = std::strchr(secondSeparator, ':');

									if (thirdSeparator != nullptr)
									{
										commandText = thirdSeparator + 1;
									}
								}
							}

							if (!commandText || !NC2Logic::CHumanArray::sTheObjectPtr || humanIndex < 0 ||
							    humanIndex >= NC2Logic::CHumanArray::sTheObjectPtr->mCapacity)
								break;

							const auto humanAddress = reinterpret_cast<std::uintptr_t>(NC2Logic::CHumanArray::mStaticVars) + static_cast<std::uint32_t>(humanIndex) * NC2Logic::CHumanArray::RuntimeElementSize;
							auto* human = reinterpret_cast<const void*>(humanAddress);

							if (NC2Lifetime::Read<std::uint8_t>(human, NC2Layout::HumanOffset::AllocatedFlag) != 0 && NC2Lifetime::Read<std::int32_t>(human, NC2Layout::HumanOffset::UniqueId) == validationValue && controllingPlayerId != NInGameGuiManager::CInGameGuiManager::sTheObjectPtr->GetLocalPlayerId())
							{
								const auto displayAddress = reinterpret_cast<std::uintptr_t>(NC2E2::gDynamicDataHumans.entries) + static_cast<std::uint32_t>(humanIndex) * NC2Layout::RecordSize::DynamicHumanUnsigned;
								NC2E2::DynamicHuman_SetName(reinterpret_cast<void*>(displayAddress), commandText);
							}

							break;
						}
					}
				}

				if (receivedRecords != nullptr)
				{
					NXBasics::Runtime_Free(receivedRecords);
				}
			}

			NNetwork::SEventQueue messageCollection;
			NNetwork::ConstructEventQueueAndTakeSource(&messageCollection, &gDynamicNetworkData.events);

			auto* currentMessage = messageCollection.first;

			while (currentMessage != nullptr)
			{
				switch (currentMessage->eventType)
				{
					case SwitchIds::NetworkEvent::Error:
						master.System_ProgramState_ChangeNextTimePossible(NMasterControlProgram::TProgramState::MainMenu, false);
						break;

					case SwitchIds::NetworkEvent::PlayerLeft:
					case SwitchIds::NetworkEvent::PlayerKicked:
					case SwitchIds::NetworkEvent::ConnectionLost:
					case SwitchIds::NetworkEvent::HostTerminatedSession:
					case SwitchIds::NetworkEvent::PlayerLostConnection:
					{
						const std::uint32_t playerId = currentMessage->playerId;
						const std::uint32_t currentPlayerId = NNetwork::Network_GetLocalPlayerId();

						if (playerId == currentPlayerId || currentPlayerId == 0)
						{
							master.System_ProgramState_ChangeNextTimePossible(NMasterControlProgram::TProgramState::MainMenu, false);
						}
						else
						{
							NC2Logic::GameControl_QueueNetworkPlayerDeparture(NC2Logic::gGameControl, playerId, true);
							NC2Logic::GameTime_SetNetworkWaitFlag(false);
						}

						break;
					}

					case SwitchIds::NetworkEvent::PlayerStoppedResponding:
					case SwitchIds::NetworkEvent::HostHandlingUnresponsivePlayer:
						NC2Logic::GameTime_SetNetworkWaitFlag(true);
						break;
				}

				char playerName[100]{ };

				if (currentMessage->playerName[0] != L'\0')
				{
					NNetwork::CopyNetworkWideToUtf8(playerName, currentMessage->playerName, static_cast<std::int32_t>(std::size(playerName)));
				}
				else
				{
					NXBasics::Runtime_PrintString(playerName, "?");
				}

				char outputText[328]{ };
				const std::uint32_t stringId = GetNetworkMessageStringId(currentMessage->eventType);

				if (stringId != 0)
				{
					const char* messageText = NC2GuiToolsBase::StringTool_GetMiscMenuStringPtr(stringId);
					NXBasics::Runtime_PrintString(outputText, ">> %s %s!", playerName, messageText);
				}
				else
				{
					char networkEventText[200]{ };
					NNetwork::FormatNetworkEvent(&messageCollection, currentMessage, networkEventText, sizeof(networkEventText));
					NXBasics::Runtime_PrintString(outputText, ">> NET: '%s'", networkEventText);
				}

				if (outputText[0] != '\0')
				{
					NInGameGuiManager::CInGameGuiManager::sTheObjectPtr->MiscWindows_StringOutputWindow_PrintString(outputText);
				}

				char diagnosticText[200]{ };
				NNetwork::FormatNetworkEvent(&messageCollection, currentMessage, diagnosticText, sizeof(diagnosticText));

				currentMessage = currentMessage->next;
			}

			NNetwork::ClearEventQueue(&messageCollection);
		}
	}
}