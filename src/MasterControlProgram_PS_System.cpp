#include "GameMusic.h"
#include "DSManager.h"
#include "MainMenuGuiManager.h"
#include "MasterControlProgram.h"
#include "RendererFrameProfile.h"
#include "X2DApplication.h"
#include "XMMouseManager.h"

#include <thread>
#include <chrono>

namespace NMasterControlProgram
{
	// Original function: FUN_0040234f
	bool CMasterControlProgram::System_ProgramState_StartUpSystem()
	{

		return System_ProgramState_Start(TProgramState::TitleScreen);
	}

	// Original function: FUN_0040235c
	bool CMasterControlProgram::System_ProgramState_Start(TProgramState programState)
	{
		if (mProgramState != TProgramState::None)
		{
			return false;
		}

		switch (programState)
		{
			case TProgramState::TitleScreen:
				return System_ProgramState_TitleScreen_StartUp();

			case TProgramState::MainMenu:
				return System_ProgramState_MainMenu_StartUp();

			case TProgramState::Game:
				return System_ProgramState_Game_StartUp();

			case TProgramState::PreIngameFmv:
				return System_ProgramState_PreIngameFmv_StartUp();

			default:

				return false;
		}
	}

	// Original function: FUN_004023ae
	void CMasterControlProgram::System_ProgramState_EndCurrent()
	{
		switch (mProgramState)
		{
			case TProgramState::TitleScreen:
				System_ProgramState_TitleScreen_ShutDown();
				break;

			case TProgramState::MainMenu:
				System_ProgramState_MainMenu_ShutDown();
				break;

			case TProgramState::Game:
			case TProgramState::GameAlternate:
				System_ProgramState_Game_ShutDown();
				break;

			case TProgramState::PreIngameFmv:
				System_ProgramState_PreIngameFmv_ShutDown();
				break;

			default:
				break;
		}
	}

	// Original function: FUN_004023de
	void CMasterControlProgram::System_ProgramState_ChangeNextTimePossible(TProgramState programState, bool forceChange)
	{
		mWantedProgramState = programState;
		mForceProgramStateChange = forceChange;
	}

	// Original function: FUN_004023ef
	void CMasterControlProgram::System_ProgramState_ExecuteWantedChange()
	{
		if (mWantedProgramState == TProgramState::NoRequest)
		{

			return;
		}

		if (mWantedProgramState != mProgramState || mForceProgramStateChange)
		{
			System_ProgramState_EndCurrent();

			if (!System_ProgramState_Start(mWantedProgramState))
				RequestExit();
		}

		mWantedProgramState = TProgramState::NoRequest;
		mForceProgramStateChange = false;
	}

	// Original function: FUN_0040241e
	bool CMasterControlProgram::System_Update()
	{
		// The first menu update consumes input and clears the desktop flag before presentation.
		const bool firstMenuFrame = mProgramState == TProgramState::MainMenu && NC2MainMenuGuiManager::CGuiManager::mStaticVars.desktopUpdateFlag != 0;

		switch (mProgramState)
		{
			case TProgramState::TitleScreen:
				System_ProgramState_TitleScreen_Update();
				break;

			case TProgramState::MainMenu:
				System_ProgramState_MainMenu_Update();
				break;

			case TProgramState::Game:
			case TProgramState::GameAlternate:
				System_ProgramState_Game_Update();
				break;

			case TProgramState::PreIngameFmv:
				System_ProgramState_PreIngameFmv_Update();
				break;

			default:
				break;
		}

		NRemaster::Rendering::CFramePhaseScope audioProfile(NRemaster::Rendering::EFramePhase::Audio);

		if (auto* sound = NDSManager::CManager::sTheObjectPtr)
			sound->System_Update();

		NGameMusic::Update();
		audioProfile.End();

		auto* app = NXSys2DApp::CApplication::sTheObjectPtr;
		app->UpdateDisplay();

		if (firstMenuFrame)
			NXSysMouseManager::CMouseManager::sTheObjectPtr->DiscardMenuLoadingClicks();

		DisplayResolution_CheckChangeRequest();
		System_ProgramState_ExecuteWantedChange();

		if (!app->IsWindowActive() && !app->IsApplicationActive())
		{
			NRemaster::Rendering::CFramePhaseScope inactiveWaitProfile(NRemaster::Rendering::EFramePhase::InactiveWait);
			std::this_thread::sleep_for(std::chrono::milliseconds(10));
		}

		return mExitRequested;
	}
}