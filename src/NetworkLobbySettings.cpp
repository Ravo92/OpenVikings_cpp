#include "NetworkLobbySettings.h"
#include "GameSetupSettings.h"
#include "GameSetupStartup.h"
#include "MainMenuGuiManager.h"
#include "NetworkShutdown.h"
#include <algorithm>
#include <cstring>

namespace NNetwork::Lobby
{
	using NC2MainMenuGuiManager::CGuiManager;
	using namespace NRemaster::GameSetup;

	namespace
	{
		constexpr std::uint32_t ExtensionMagic = 0x59424F4C;
	}

	void SetControl(CGuiManager& gui, std::uint32_t slot, std::uint32_t kind)
	{
		if (slot >= 20 || kind > 2 || (Allowed(gui, slot) & (1u << kind)) == 0)
			return;

		if (kind == 1)
		{
			if (gui.networkPlayers.selectedPlayerId == 0)
				gui.networkPlayers.selectedPlayerId = Network_GetLocalPlayerId();

			SetSelectedTribe(slot, 0);
			gui.Network_AssignSelectedPlayer(slot);

			return;
		}

		if (kind == 2 && gui.lobbyData.players[slot].type == 0 && gui.lobbyData.savegameId == 0)
			gui.lobbyData.players[slot].color = gui.lobbyData.fixedPlayerColors != 0 ? (std::min)(slot, 9u) : gui.Network_FindNextPlayerColor(UINT32_MAX);

		gui.lobbyData.players[slot].networkPlayerId = std::uint32_t{ 0 };
		gui.lobbyData.players[slot].type = kind;

		if (kind == 0)
			SetSelectedTribe(slot, 0);

		gui.Screen_UpdateGui();
		gui.Network_SendLobbyData();
	}

	void AutoAssignPlayers(CGuiManager& gui)
	{
		if (!Network_IsHost() || gui.lobbyData.mode == 0)
		{

			return;
		}

		const auto oldSelection = gui.networkPlayers.selectedPlayerId;
		const auto count = (std::min)(10u, gui.networkPlayers.count);

		for (std::uint32_t index = 0; index < count; ++index)
		{
			const auto id = gui.networkPlayers.rows[index].networkPlayerId;

			if (id == 0)
				continue;

			bool assigned = false;

			for (std::uint32_t slot = 0; slot < 20; ++slot)
			{
				if (gui.lobbyData.players[slot].networkPlayerId == id)
					assigned = true;
			}

			if (assigned)
				continue;

			for (unsigned pass = 0; pass < 2 && !assigned; ++pass)
			{
				for (std::uint32_t slot = 0; slot < 20; ++slot)
				{
					if ((Allowed(gui, slot) & 2) == 0 || gui.lobbyData.players[slot].networkPlayerId != 0 || (pass == 0 && gui.lobbyData.players[slot].type == 2))
						continue;

					gui.networkPlayers.selectedPlayerId = id;
					SetSelectedTribe(slot, 0);
					gui.Network_AssignSelectedPlayer(slot);
					assigned = true;
					break;
				}
			}
		}

		gui.networkPlayers.selectedPlayerId = oldSelection != 0 && gui.Network_GetPlayerListIndex(oldSelection) != UINT32_MAX ? oldSelection : Network_GetLocalPlayerId();
		gui.Screen_UpdateGui();
	}

	Message MakeMessage(const CGuiManager& gui, bool start)
	{
		Message message{ };
		message[0] = 1;
		message[1] = start ? 1u : 0u;
		std::memcpy(message.data() + 2, &gui.lobbyData, sizeof(gui.lobbyData));
		message[90] = ExtensionMagic;

		for (std::uint32_t slot = 0; slot < 20; ++slot)
		{
			message[91 + slot] = GetChoices().mapTribes[slot];
			message[111 + slot] = Customizable(gui, slot) && gui.lobbyData.players[slot].type == 2 ? GetChoices().tribes[slot] : 0;
		}

		return message;
	}

	bool ReadMessage(CGuiManager& gui, const void* data, std::uint32_t bytes, bool& start)
	{
		if (data == nullptr || bytes != MessageSize)
			return false;

		Message message;
		std::memcpy(message.data(), data, sizeof(message));

		if (message[0] != 1 || message[1] > 1 || message[2] > 2 || message[90] != ExtensionMagic)
			return false;

		for (std::uint32_t slot = 0; slot < 20; ++slot)
		{
			const auto tribe = message[111 + slot], base = message[91 + slot];
			const auto flags = message[8 + slot * 4 + 2], kind = message[8 + slot * 4 + 1];

			if (base > 7 || kind > 2 || message[8 + slot * 4 + 3] >= 10 || (tribe != 0 && (!Playable(tribe) || !Playable(base) || message[2] != 1 || kind != 2 || (flags & 2) == 0 || (flags & 0x80000000u) != 0)))
				return false;
		}

		if (!Network_IsHost())
		{
			std::memcpy(&gui.lobbyData, message.data() + 2, sizeof(gui.lobbyData));

			for (std::uint32_t slot = 0; slot < 20; ++slot)
			{
				SetMapTribe(slot, message[91 + slot]);
				SetSelectedTribe(slot, message[111 + slot]);
			}
		}

		start = message[1] != 0;

		if (start)
		{
			SPlayerChoices startupChoices;

			for (std::uint32_t slot = 0; slot < 20; ++slot)
			{
				startupChoices.mapTribes[slot] = message[91 + slot];
				startupChoices.tribes[slot] = message[111 + slot];
			}

			Startup::Prepare(message.data() + 3, startupChoices, message[2] == 1);
		}

		return true;
	}
}