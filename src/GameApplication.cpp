#include "ApplicationStartup.h"
#include "GameApplication.h"
#include "MasterControlProgram.h"
#include "RemasterLog.h"
#include "X2DApplication.h"
#include "XCrtFileAccess.h"

#include <memory>
#include <new>

namespace
{
	using Game = NMasterControlProgram::CMasterControlProgram;

	struct LoggingLifetime
	{
		explicit LoggingLifetime(const char* commandLine)
		{
			NRemaster::Logging::Initialize(commandLine);
		}

		~LoggingLifetime()
		{
			NRemaster::Logging::Shutdown();
		}
	};

	struct GameDeleter
	{
		void operator()(Game* game) const
		{
			game->~Game();
			NXBasics::Runtime_Free(game);
		}
	};
}

void NRemaster::InitializeGame(EGameVariant variant)
{
	gGameVariant = variant;

	for (const auto initialize : NApplicationStartup::gApplicationInitializers)
	{
		if (initialize)
			initialize();
	}
}

// Original function: FUN_00403487. The last log producers stop during game destruction.
bool NRemaster::RunGame(const NXSys2DApp::SApplicationControl& control, IGameServices* services)
{
	const LoggingLifetime logging(control.commandLine);

	if (services)
		services->Initialize();

	auto* storage = NXBasics::Runtime_AllocateWithNewHandler(sizeof(Game));

	if (!storage)
		return false;

	std::unique_ptr<Game, GameDeleter> game(::new (storage) Game(control));

	if (!game->IsReady() || !game->System_ProgramState_StartUpSystem())
		return false;

	while (NXSys2DApp::CApplication::sTheObjectPtr->DoMessages())
	{
		if (services)
			services->RunCallbacks();

		if (game->System_Update())
			break;
	}

	game->System_ProgramState_EndCurrent();

	return true;
}