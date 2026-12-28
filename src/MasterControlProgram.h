#pragma once

#include "C2ControlStartup.h"
#include "XSystemMouseCursor.h"

#include <cstddef>
#include <cstdint>

namespace NXSys2DApp
{
	struct SApplicationControl;
	class CApplication;
}

namespace NC2LogicExternals
{
	void External_Misc_PropertyString_AddString(const char* name, const char* value);
	// Original function: FUN_00401c12
	void __stdcall External_Misc_ProgressBar_Update();
}

namespace NMasterControlProgram
{
	enum class TProgramState : std::int32_t
	{
		NoRequest = 0,
		None = 2,
		Inactive = 3,
		TitleScreenStartUp = 4,
		TitleScreen = 5,
		TitleScreenShutDown = 6,
		MainMenuStartUp = 7,
		MainMenu = 8,
		MainMenuShutDown = 9,
		GameStartUp = 10,
		Game = 11,
		GameAlternate = 12,
		GameShutDown = 13,
		PreIngameFmvStartUp = 14,
		PreIngameFmv = 15,
		PreIngameFmvShutDown = 16
	};

	enum class TMouseCursorModes : std::int32_t
	{
		System = -1,
		Normal,
		Pressed,
		PositionOverride
	};

	class CMasterControlProgram
	{
	  public:
		// Original function: FUN_00401000
		explicit CMasterControlProgram(NXSys2DApp::SApplicationControl control);
		CMasterControlProgram(const CMasterControlProgram&) = delete;
		CMasterControlProgram& operator=(const CMasterControlProgram&) = delete;

		bool IsReady() const
		{

			return mProgramState == TProgramState::None;
		}

		NC2Logic::SGameControlStartupData& PendingGame()
		{

			return mGameControlStartupData;
		}

		void RequestExit()
		{
			mExitRequested = true;
		}

		// Original function: FUN_004015fb
		~CMasterControlProgram();

		// Original function: FUN_004016ee
		void HardwareMouseCursor_Enable();

		// Original function: FUN_0040170c
		void HardwareMouseCursor_Disable();

		// Original function: FUN_0040172a
		void HardwareMouseCursor_SetMode(TMouseCursorModes mouseCursorMode);

		// Original function: FUN_00401750
		void HardwareMouseCursor_ReSet();

		void HardwareMouseCursor_Update(bool enabled);

		// Original function: FUN_004017a7
		void DisplayResolution_SetDirectly(std::int32_t width, std::int32_t height, std::uint32_t depth, bool updateStoredResolution, bool saveOptions, bool skipValidation);

		// Original function: FUN_00401936
		void DisplayResolution_SetDuringNextMainloop(std::int32_t width, std::int32_t height, std::uint32_t depth);

		// Original function: FUN_00401952
		void DisplayResolution_ResetToUserResolution();

		// Original function: FUN_00401967
		void DisplayResolution_CheckChangeRequest();

		void GameEngine_StartUpEngine();
		void GameEngine_StartUpGame();

		// Original function: FUN_00401b85
		void GameEngine_ShutDownEngine();

		void GameEngine_ShutDownGame();

		// Original function: FUN_00401c1d
		bool System_ProgramState_Game_StartUp();

		// Original function: FUN_00401ccb
		void System_ProgramState_Game_ShutDown();

		// Original function: FUN_00401d38
		void System_ProgramState_Game_Update();

		// Original function: FUN_0040212b
		bool System_ProgramState_MainMenu_StartUp();

		// Original function: FUN_004021ea
		void System_ProgramState_MainMenu_ShutDown();

		// Original function: FUN_00402250
		void System_ProgramState_MainMenu_Update();

		// Original function: FUN_004022f0
		bool System_ProgramState_PreIngameFmv_StartUp();

		// Original function: FUN_00402319
		void System_ProgramState_PreIngameFmv_ShutDown();

		// Original function: FUN_00402344
		void System_ProgramState_PreIngameFmv_Update();

		// Original function: FUN_0040234f
		bool System_ProgramState_StartUpSystem();

		// Original function: FUN_0040235c
		bool System_ProgramState_Start(TProgramState programState);

		// Original function: FUN_004023ae
		void System_ProgramState_EndCurrent();

		// Original function: FUN_004023de
		void System_ProgramState_ChangeNextTimePossible(TProgramState programState, bool forceChange);

		// Original function: FUN_004023ef
		void System_ProgramState_ExecuteWantedChange();

		// Original function: FUN_0040241e
		bool System_Update();

		// Original function: FUN_00402530
		void ProgressBar_Init(bool useTitleScreen);

		// Original function: FUN_00402620
		void ProgressBar_Exit();

		// Original function: FUN_0040263d
		void ProgressBar_Update();

		// Original function: FUN_0040272c
		void ProgressBar_PrintToScreen();
		void PrepareLoadedTerrain(const char* stage);

		// Original function: FUN_00402773
		bool System_ProgramState_TitleScreen_StartUp();

		// Original function: FUN_0040279c
		void System_ProgramState_TitleScreen_ShutDown();

		// Original function: FUN_004027c7
		void System_ProgramState_TitleScreen_Update();

		inline static CMasterControlProgram* sTheObjectPtr = nullptr;

		bool Remaster_IsMainMenuActive() const
		{

			return mProgramState == TProgramState::MainMenu;
		}

		bool IsInMainMenuLifecycle() const
		{

			return mProgramState == TProgramState::MainMenuStartUp || Remaster_IsMainMenuActive() || mProgramState == TProgramState::MainMenuShutDown;
		}

		void Remaster_PlayMainMenuIntro();

		bool Remaster_IsMainMenuIntroActive() const
		{

			return mMainMenuIntroActive;
		}

	  private:
		void ConfigureGameWindow(const NXSys2DApp::CApplication& application);
		void l_MainMenu_Misc_GameMap_LoadRandomMap();

		TProgramState mProgramState = TProgramState::Inactive;        // +0x00
		TProgramState mWantedProgramState = TProgramState::NoRequest; // +0x04
		bool mForceProgramStateChange{ };                             // +0x08
		bool mExitRequested{ };                                       // +0x09
		std::byte mUnknown0A[2]{ };                                   // +0x0A

		std::int32_t mDisplayWidth{ };
		std::int32_t mDisplayHeight{ };
		std::int32_t mDisplayDepth{ };

		bool mDisplayResolutionChangeRequested{ };                 // +0x18
		std::byte mPadding19[3]{ };                                // +0x19
		int mRequestedDisplayWidth{ };                             // +0x1C
		int mRequestedDisplayHeight{ };                            // +0x20
		unsigned int mRequestedDisplayDepth{ };                    // +0x24
		std::uint8_t mEngineInitialized{ };                        // +0x28
		std::uint8_t mGameInitialized{ };                          // +0x29
		std::byte mPadding2A[2]{ };                                // +0x2A
		NC2Logic::SGameControlStartupData mGameControlStartupData; // +0x2C

		bool mHardwareMouseCursorEnabled{ }; // +0x14C
		std::byte mPadding14D[3]{ };         // +0x14D

		NXSysMisc::CursorHandle mMouseCursors[3]{ }; // +0x150

		NXBasics::CBitmap* mProgressBar{ };          // +0x15C
		std::uint32_t mProgressBarValue{ };          // +0x160
		std::uint32_t mMainMenuLastMapChangeTick{ }; // +0x164

		// The menu intro flag follows the original owner fields.
		bool mMainMenuIntroActive{ };
	};

	static_assert(sizeof(CMasterControlProgram) == (sizeof(void*) == 8 ? 384 : 364));
}