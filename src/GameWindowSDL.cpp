#include "GameProfile.h"
#include "MasterControlProgram.h"
#include "X2DApplication.h"
#include "XTextEncoding.h"

#include <SDL3/SDL.h>
#include <cwchar>

namespace NMasterControlProgram
{
	void CMasterControlProgram::ConfigureGameWindow(const NXSys2DApp::CApplication& application)
	{
		const auto* title = NRemaster::GetGameWindowTitle();
		const auto utf8 = NXBasics::Text_FromWide(title, std::wcslen(title));
		SDL_SetWindowTitle(application.GetWindowHandle(), utf8.c_str());
	}
}