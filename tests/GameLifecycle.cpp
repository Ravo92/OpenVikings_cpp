#include "DSManager.h"
#include "GameApplication.h"
#include "GameMusic.h"
#include "MasterControlProgram.h"
#include "MasterPropertyManager.h"
#include "X2DApplication.h"
#include "XMKeyManager.h"
#include "XMMouseManager.h"
#include "XSystemManager.h"

#include <SDL3/SDL.h>

namespace
{
	bool Released()
	{

		return !NMasterControlProgram::CMasterControlProgram::sTheObjectPtr &&
		       !NXSys2DApp::CApplication::sTheObjectPtr &&
		       !NXSysKeyManager::CKeyManager::sTheObjectPtr &&
		       !NXSysMouseManager::CMouseManager::sTheObjectPtr &&
		       !NMasterPropertyManager::CPropertyManager::sTheObjectPtr &&
		       !NXBasics::CXBSystemManager::sTheObjectPtr &&
		       !NDSManager::CManager::sTheObjectPtr &&
		       !NGameMusic::Score() && !NGameMusic::Disc() &&
		       !SDL_WasInit(SDL_INIT_VIDEO | SDL_INIT_AUDIO);
	}
}

int main()
{
	NRemaster::InitializeGame(NRemaster::EGameVariant::Cultures2);
	NXSys2DApp::SApplicationControl control;
	char options[] = "intro_skip game_pre_stuff_skip";
	control.commandLine = options;

	// An empty installation reaches the title screen without any assets to load.

	for (int attempt = 0; attempt < 2; ++attempt)
	{
		{
			NMasterControlProgram::CMasterControlProgram game(control);

			if (!game.IsReady())
				return 1;

			game.ProgressBar_Init(false);
			game.ProgressBar_Update();

			if (game.System_ProgramState_StartUpSystem())
				return 1;
		}

		if (!Released())
			return 2;
	}

	if (NRemaster::RunGame(control) || !Released())
		return 3;

	return 0;
}