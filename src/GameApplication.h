#pragma once

#include "GameProfile.h"
#ifdef _WIN32
#include <Windows.h>
#endif

namespace NXSys2DApp
{
	struct SApplicationControl;
}

namespace NRemaster
{
	// Services belong to the launcher. Their lifetime covers game shutdown and early exits.
	class IGameServices
	{
	  public:
		virtual bool RequestRelaunch() = 0;
		virtual void Initialize() = 0;
		virtual void RunCallbacks() = 0;

	  protected:
		~IGameServices() = default;
	};

	void InitializeGame(EGameVariant variant);
	bool RunGame(const NXSys2DApp::SApplicationControl& control, IGameServices* services = nullptr);

#ifdef _WIN32
	int RunGame(EGameVariant variant, HINSTANCE instance, HINSTANCE previousInstance, LPSTR commandLine, int showCommand, IGameServices* services = nullptr);
#endif
}