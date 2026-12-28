#include "RendererFrameProfile.h"
#include "ApplicationGlobals.h"
#include "C2E2AmbientSoundManagerAccess.h"
#include "C2GameTime.h"
#include "C2LifetimeAccess.h"
#include "C2LifetimeGlobals.h"
#include "C2ObjectLayout.h"
#include "GameMusic.h"
#include "GuiToolsBase.h"
#include "InGameGuiManager.h"
#include "MasterControlProgram.h"
#include "MasterPropertyManager.h"
#include "NetworkGameplay.h"
#include "SwitchIdentifiers.h"
#include "X2DApplication.h"
#include "XCrtFileAccess.h"
#include "XGuiDesktop.h"

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <new>

namespace NMasterControlProgram
{
	// Original function: FUN_00401c1d
	bool CMasterControlProgram::System_ProgramState_Game_StartUp()
	{
		const auto mode = mGameControlStartupData.mMode;

		if (!NNetwork::HasTransport && (mode == SwitchIds::GameStartupMode::MultiplayerMap || mode == SwitchIds::GameStartupMode::MultiplayerContinue))
			return false;

		mProgramState = TProgramState::GameStartUp;

		ProgressBar_Init(false);

		auto* storage = NXBasics::Runtime_AllocateWithNewHandler(sizeof(NInGameGuiManager::CInGameGuiManager), 1);

		if (!storage)
		{
			ProgressBar_Exit();
			mProgramState = TProgramState::None;
			return false;
		}

		auto* gui = ::new (storage) NInGameGuiManager::CInGameGuiManager();
		GameEngine_StartUpEngine();
		NInGameGuiManager::CInGameGuiManager::System_StartGame();

		const auto* app = NXSys2DApp::CApplication::sTheObjectPtr;
		gui->Desktop_Open(app->GetDisplayWidth(), app->GetDisplayHeight(), app->GetDisplayDepth());
		gui->MiscWindows_StringOutputWindow_ClearAll();

		if (gui->AreCheatsAllowed())
		{
			auto* message = NC2GuiToolsBase::StringTool_GetMiscMenuStringPtr(0x56);

			gui->MiscWindows_StringOutputWindow_PrintString(message);
		}

		GameEngine_StartUpGame();
		PrepareLoadedTerrain("game_load");
		ProgressBar_Exit();

		mProgramState = TProgramState::Game;

		return true;
	}

	// Original function: FUN_00401ccb
	void CMasterControlProgram::System_ProgramState_Game_ShutDown()
	{
		mProgramState = TProgramState::GameShutDown;

		NC2E2::AmbientSoundManager_StopAllAmbientSounds(NC2E2::gE2AmbientSoundManager);

		NGameMusic::StopScore();

		NNetwork::Network_ShutDown();
		NInGameGuiManager::CInGameGuiManager::sTheObjectPtr->Desktop_Close();
		NInGameGuiManager::CInGameGuiManager::System_EndGame();
		GameEngine_ShutDownGame();

		auto* gui = NInGameGuiManager::CInGameGuiManager::sTheObjectPtr;

		if (gui != nullptr)
		{
			gui->~CInGameGuiManager();
			NXBasics::Runtime_Free(gui);
		}

		mProgramState = TProgramState::None;
	}

	// Original function: FUN_00401d38
	void CMasterControlProgram::System_ProgramState_Game_Update()
	{
		if constexpr (NNetwork::HasTransport)
			NNetwork::Gameplay::ProcessEvents(*this);

		if (NMasterPropertyManager::CPropertyManager::sTheObjectPtr->Property_DoesExists("start_fmv"))
		{
			System_ProgramState_ChangeNextTimePossible(TProgramState::TitleScreen, false);
		}

		NRemaster::Rendering::CFramePhaseScope gameLogicProfile(NRemaster::Rendering::EFramePhase::GameLogic);
		NC2Logic::Logic_EntryPoint_GameTime_Update();
		gameLogicProfile.End();

		NRemaster::Rendering::CFramePhaseScope guiProfile(NRemaster::Rendering::EFramePhase::Gui);
		NInGameGuiManager::CInGameGuiManager::sTheObjectPtr->System_UpdateGui();

		guiProfile.End();

		NRemaster::Rendering::CFramePhaseScope frameCaptureProfile(NRemaster::Rendering::EFramePhase::FrameCapture);
		auto* displayBitmap = NXBaseGui::CDesktop::sTheObjectPtr->GetDisplayBitmap();

		NXSys2DApp::CApplication::sTheObjectPtr->BitmapToScreen(static_cast<NXBasics::CBitmap*>(displayBitmap), 0, 0);
	}
}