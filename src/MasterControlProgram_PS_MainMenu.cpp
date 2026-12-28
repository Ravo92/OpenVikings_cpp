#include "C2E2AmbientSoundManagerAccess.h"
#include "C2GameMapIO.h"
#include "C2GameState.h"
#include "C2GameTime.h"
#include "C2LifetimeGlobals.h"
#include "GameMusic.h"
#include "GameProfile.h"
#include "MainMenuGuiManager.h"
#include "MasterControlProgram.h"
#include "MasterPropertyManager.h"
#include "RendererFrameProfile.h"
#include "X2DApplication.h"
#include "XCrtFileAccess.h"
#include "XGuiDesktop.h"
#include "XMMouseManager.h"
#include "platform/Clock.h"

#include <cstddef>
#include <cstdint>
#include <new>

namespace NMasterControlProgram
{
	// Original function: FUN_0040212b
	bool CMasterControlProgram::System_ProgramState_MainMenu_StartUp()
	{
		mProgramState = TProgramState::MainMenuStartUp;

		if (mMainMenuIntroActive)
		{
			// Consume movie input before the retained desktop can dispatch it.
			NXSysMouseManager::SMouseMessage movieMouseMessage;
			NXSysMouseManager::CMouseManager::sTheObjectPtr->GetNewMouseMessage(movieMouseMessage);

			mMainMenuIntroActive = false;
			mMainMenuLastMapChangeTick = NRemaster::Platform::Milliseconds();
			NC2Logic::gGameTime.lastRealTime = static_cast<double>(mMainMenuLastMapChangeTick);

			NGameMusic::StartCdTrack(2);

			mProgramState = TProgramState::MainMenu;

			return true;
		}

		ProgressBar_Init(mEngineInitialized == 0);

		static_assert(sizeof(NC2MainMenuGuiManager::CGuiManager) == (sizeof(void*) == 8 ? 8752 : 8628));

		auto* storage = NXBasics::Runtime_AllocateWithNewHandler(sizeof(NC2MainMenuGuiManager::CGuiManager), 1);

		if (!storage)
		{
			ProgressBar_Exit();
			mProgramState = TProgramState::None;
			return false;
		}

		auto* menu = ::new (storage) NC2MainMenuGuiManager::CGuiManager();
		GameEngine_StartUpEngine();
		const auto* app = NXSys2DApp::CApplication::sTheObjectPtr;
		menu->Desktop_Open(app->GetDisplayWidth(), app->GetDisplayHeight(), app->GetDisplayDepth());

		l_MainMenu_Misc_GameMap_LoadRandomMap();
		ProgressBar_Exit();

		NGameMusic::StartCdTrack(2);

		mProgramState = TProgramState::MainMenu;

		constexpr const char* propertyName = "start_campaign_3_screen";

		if (NMasterPropertyManager::CPropertyManager::sTheObjectPtr->Property_DoesExists(propertyName))
		{
			menu->Screen_ChangeTo(5, false);
			NMasterPropertyManager::CPropertyManager::sTheObjectPtr->Property_Remove(propertyName);
		}

		return true;
	}

	// Original function: FUN_004021ea
	void CMasterControlProgram::System_ProgramState_MainMenu_ShutDown()
	{
		mProgramState = TProgramState::MainMenuShutDown;

		NGameMusic::StopCdIfPlaying();

		NC2E2::AmbientSoundManager_StopAllAmbientSounds(NC2E2::gE2AmbientSoundManager);

		if (mMainMenuIntroActive && mWantedProgramState == TProgramState::TitleScreen)
		{
			NGameMusic::StopScore();

			mProgramState = TProgramState::None;

			return;
		}

		mMainMenuIntroActive = false;
		NC2MainMenuGuiManager::CGuiManager::sTheObjectPtr->Desktop_Close();
		GameEngine_ShutDownGame();

		auto* mainMenuGuiManager = NC2MainMenuGuiManager::CGuiManager::sTheObjectPtr;

		if (mainMenuGuiManager != nullptr)
		{
			mainMenuGuiManager->~CGuiManager();
			NXBasics::Runtime_Free(mainMenuGuiManager);
		}

		mProgramState = TProgramState::None;
	}

	// Original function: FUN_00402250
	void CMasterControlProgram::System_ProgramState_MainMenu_Update()
	{
		const std::uint32_t currentTime = NRemaster::Platform::Milliseconds();

		if (currentTime - mMainMenuLastMapChangeTick >= 300000U)
		{
			l_MainMenu_Misc_GameMap_LoadRandomMap();
		}

		NRemaster::Rendering::CFramePhaseScope gameLogicProfile(NRemaster::Rendering::EFramePhase::GameLogic);
		NC2Logic::Logic_EntryPoint_GameTime_Update();
		gameLogicProfile.End();

		NRemaster::Rendering::CFramePhaseScope guiProfile(NRemaster::Rendering::EFramePhase::Gui);
		NC2MainMenuGuiManager::CGuiManager::sTheObjectPtr->System_UpdateGui();
		guiProfile.End();

		NRemaster::Rendering::CFramePhaseScope frameCaptureProfile(NRemaster::Rendering::EFramePhase::FrameCapture);
		auto* displayBitmap = NXBaseGui::CDesktop::sTheObjectPtr->GetDisplayBitmap();

		NXSys2DApp::CApplication::sTheObjectPtr->BitmapToScreen(static_cast<NXBasics::CBitmap*>(displayBitmap), 0, 0);
	}

	// Original function: FUN_00402298 (EightWonders); Cultures 2 uses 004022D9.
	void CMasterControlProgram::l_MainMenu_Misc_GameMap_LoadRandomMap()
	{
		mMainMenuLastMapChangeTick = 0;
		char mapRoot[200];

		if (NRemaster::gGameVariant == NRemaster::EGameVariant::Cultures2)
		{
			// Cultures2.exe 004022F6..0040230B selects 00..03 from the current tick.
			NXBasics::Runtime_PrintString(mapRoot, "data\\maps\\demo_mainmenu_%2.2d", static_cast<int>(NRemaster::Platform::Milliseconds() & 3u));
		}
		else
		{
			NXBasics::Runtime_PrintString(mapRoot, "data\\maps\\demo_mainmenu_10");
		}

		NC2Logic::GameIO_Cleanmap_Load(mapRoot, true, true, false);
		NC2MainMenuGuiManager::CGuiManager::sTheObjectPtr->EngineWorldDisplayGuiElement_CenterDisplay();
		PrepareLoadedTerrain(mProgramState == TProgramState::MainMenuStartUp ? "menu_load" : "menu_rotation");
		mMainMenuLastMapChangeTick = NRemaster::Platform::Milliseconds();
	}
}