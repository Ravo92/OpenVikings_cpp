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
	void InitializeGame(EGameVariant variant);
	bool RunGame(const NXSys2DApp::SApplicationControl& control);

#ifdef _WIN32
	int RunGame(EGameVariant variant, HINSTANCE instance, HINSTANCE previousInstance, LPSTR commandLine, int showCommand);
#endif
}