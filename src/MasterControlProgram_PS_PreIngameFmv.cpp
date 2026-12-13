#include "C2RuntimeConstants.h"
#include "MasterControlProgram.h"
#include "SwitchIdentifiers.h"
#include "X2DApplication.h"
#include "XBitmap.h"
#include "XCrtFileAccess.h"
#include "XMKeyManager.h"
#include "XMMouseManager.h"

#include <new>
#include <utility>

namespace
{
	// Original region 0050F638..0050F63F. The first byte is cleared at startup.
	struct SPreIngameFmvStaticVars
	{
		std::uint8_t state;
		std::byte padding[3];
		NMasterControlProgram::SPreIngameFmvStorage* manager;
	};

	static SPreIngameFmvStaticVars gPreIngameFmv{ };
}

namespace NMasterControlProgram
{
	// Original functions: FUN_004022f0 and FUN_00403029.
	bool CMasterControlProgram::System_ProgramState_PreIngameFmv_StartUp()
	{
		mProgramState = TProgramState::PreIngameFmvStartUp;

		auto* memory = NXBasics::Runtime_AllocateWithNewHandler(sizeof(SPreIngameFmvStorage), 1);

		if (!memory)
		{
			System_ProgramState_PreIngameFmv_ShutDown();
			RequestExit();
			return false;
		}

		auto* manager = ::new (memory) SPreIngameFmvStorage{ };
		gPreIngameFmv.manager = manager;
		gPreIngameFmv.state = 0;
		manager->movie.ConsumeProperty("start_pre_ingame_fmv");
		manager->movie.SetResolution();
		manager->screenBitmap = SMoviePlayback::CreateScreen();

		if (!manager->screenBitmap)
		{
			System_ProgramState_PreIngameFmv_ShutDown();
			RequestExit();
			return false;
		}

		manager->movie.Start(*manager->screenBitmap);
		mProgramState = TProgramState::PreIngameFmv;

		return true;
	}

	// Original functions: FUN_00402319 and FUN_0040313f.
	void CMasterControlProgram::System_ProgramState_PreIngameFmv_ShutDown()
	{
		mProgramState = TProgramState::PreIngameFmvShutDown;

		if (auto* manager = gPreIngameFmv.manager)
		{
			manager->movie.Release();
			delete manager->screenBitmap;
			gPreIngameFmv.manager = nullptr;
			NXBasics::Runtime_Free(manager);
		}

		mProgramState = TProgramState::None;
	}

	// Original functions: FUN_00402344 and FUN_00403182.
	void CMasterControlProgram::System_ProgramState_PreIngameFmv_Update()
	{
		auto* manager = gPreIngameFmv.manager;

		if (manager->movie.IsPlaying())
		{
			auto* keys = NXSysKeyManager::CKeyManager::sTheObjectPtr;
			NXSysKeyManager::SKeyMessage message;
			const bool skip = keys->GetKey(message) && message.state != 0 &&
			                  (message.TextCharacter() == SwitchIds::TitleScreenSkipKey::Space || message.keyCode == SwitchIds::TitleScreenSkipKey::Escape);

			if (!skip && !NXSysMouseManager::CMouseManager::sTheObjectPtr->IsAnyButtonDown())
			{
				manager->movie.Update();
				return;
			}

			keys->Init();
		}

		// FUN_0040339b displays black at the restored resolution before entering the game.
		manager->movie.Stop();

		if (manager->movie.requested)
		{
			DisplayResolution_ResetToUserResolution();
			delete std::exchange(manager->screenBitmap, nullptr);
			manager->screenBitmap = SMoviePlayback::CreateScreen();

			if (!manager->screenBitmap)
			{
				RequestExit();

				return;
			}
		}

		auto* app = NXSys2DApp::CApplication::sTheObjectPtr;

		for (std::uint32_t frame = 0; frame < NC2Runtime::TitleScreenLimits::TransitionDisplayUpdates; ++frame)
		{
			app->BitmapToScreen(manager->screenBitmap, 0, 0);
			app->UpdateDisplay();
		}

		System_ProgramState_ChangeNextTimePossible(TProgramState::Game, false);
	}
}