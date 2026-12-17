#pragma once

#include "NetworkSessionAccess.h"

namespace NMasterControlProgram
{
	class CMasterControlProgram;
}

namespace NC2Logic
{
	void __fastcall UserNetworkCommandManager_SendCommands(void* manager, void* unusedEdx);
	bool __fastcall UserNetworkCommandManager_ReceiveCommands(void* manager, void* unusedEdx);
}

namespace NNetwork::Gameplay
{
	std::uint32_t HighestPlayerLatency();
	void SubmitChecksumIfDue();
	void BeginCycle();
	bool ReadyForTick(std::uint32_t now);
	void ProcessEvents(NMasterControlProgram::CMasterControlProgram& master);
}