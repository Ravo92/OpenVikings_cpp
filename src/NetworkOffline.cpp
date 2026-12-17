#include "NetworkSessionAccess.h"
#include "MasterPropertyManager.h"
#include "NetworkSynchronization.h"
#include "XTextEncoding.h"
#include "platform/Clock.h"

#include <pwd.h>
#include <unistd.h>

namespace NNetwork
{
	// The profile name survives leaving a game, independently of any session.
	static char callsign[40]{ };

	char* Network_GetCallsign()
	{

		return callsign;
	}

	std::int32_t Network_GetCallsignBufferSize()
	{

		return sizeof(callsign);
	}

	void Network_SetCallsign(const char* value)
	{
		NXBasics::Text_Copy(callsign, sizeof(callsign), value);
	}

	void Network_InitializeCallsign()
	{
		if (*callsign)
			return;

		auto* properties = NMasterPropertyManager::CPropertyManager::sTheObjectPtr;

		if (properties && properties->Property_DoesExists("multiplayer_callsign"))
		{
			Network_SetCallsign(properties->Property_GetStringValuePtr("multiplayer_callsign"));

			return;
		}

		const auto* account = getpwuid(getuid());
		Network_SetCallsign(account && account->pw_name && *account->pw_name ? account->pw_name : "Player");
	}

	bool Network_SendText(std::uint16_t, const char*)
	{

		return false;
	}

	void Network_ShutDown()
	{
		Synchronization::Reset(NRemaster::Platform::Milliseconds());
	}
}