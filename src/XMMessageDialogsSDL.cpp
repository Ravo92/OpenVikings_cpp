#include "X2DApplication.h"
#include "XDiagnostics.h"
#include "XMMessageDialogs.h"

#include <SDL3/SDL.h>

namespace NXSysMisc
{
	void __cdecl XWS_WarningBox(const char* message)
	{
		auto* app = NXSys2DApp::CApplication::sTheObjectPtr;
		auto* window = app ? app->GetWindowHandle() : nullptr;

		if (!window || !SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_WARNING, "OpenVikings", message, window))
			NXBasics::ReportWarning("%s", message);
	}
}