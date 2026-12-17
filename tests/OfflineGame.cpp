#include "C2GameEngineStartup.h"
#include "C2GameState.h"
#include "C2GameTime.h"
#include "C2UserNetworkCommandAccess.h"
#include "MasterPropertyManager.h"
#include "NetworkSessionAccess.h"
#include "SwitchIdentifiers.h"
#include "XTextEncoding.h"

#include <cstdlib>
#include <cstring>

namespace
{
	void Check(bool condition)
	{
		if (!condition)
			std::abort();
	}
}

int main()
{
	using namespace NC2Logic;
	using namespace NNetwork;
	NMasterPropertyManager::CPropertyManager properties;
	properties.Property_Add("multiplayer_callsign", false, 0, "Žaneta");
	Network_InitializeCallsign();
	Check(!Network_IsInSession() && !Network_IsHost());
	Check(std::strcmp(Network_GetCallsign(), "Žaneta") == 0);
	Network_SetCallsign("12345678901234567890123456789012345678ž");
	Check(NXBasics::Utf8_IsValid(Network_GetCallsign()));
	Check(std::strlen(Network_GetCallsign()) == 38);
	Network_ShutDown();
	Network_InitializeCallsign();
	Check(std::strlen(Network_GetCallsign()) == 38);

	GameTime_Reset(true);
	GameTime_ResetNetworkSynchronization();
	Check(Logic_EntryPoint_GameTime_GetSpeed() == 12.0);
	Check(GameTime_Network_GetHighestPlayerLatency() == 0);
	Check(GameTime_Network_GetHighestStoredLatency() == 400);
	Check(GameTime_Network_GetTicksPerCycle() == 4);

	SUserNetworkCommandManagerStorage manager{ };
	SUserNetworkCommandStorage command{ };
	command.opcode = SwitchIds::UserCommand::SetGameSpeed;
	command.payload[0] = 24;
	UserNetworkCommandManager_AddCommand(&manager, nullptr, &command, false, true);
	Check(Logic_EntryPoint_GameTime_GetSpeed() == 24.0);
	command.payload[0] = 0;
	UserNetworkCommandManager_AddCommand(&manager, nullptr, &command, true, false);
	Check(Logic_EntryPoint_GameTime_GetSpeed() == 0.0);
	Check(gGameTime.retainedSpeed == 24.0);
}