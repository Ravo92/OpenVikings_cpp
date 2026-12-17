#include "RemasterAILog.h"
#include "ApplicationGlobals.h"
#include "C2EngineLifetimeAccess.h"
#include "C2LanguageTools.h"
#include "C2LogicLifetimeAccess.h"
#include "GameMusic.h"
#include "DSManager.h"
#include "MasterControlProgram.h"
#include "MasterPropertyManager.h"
#include "NetworkSessionAccess.h"
#include "GameMedia.h"
#include "RemasterHumanSprites.h"
#include "X2DApplication.h"
#include "XCrtFileAccess.h"
#include "XFile.h"
#include "XSystemManager.h"

#include <cstddef>
#include <cstdint>
#include <new>

namespace NMasterControlProgram
{
	namespace
	{
		void ApplyDisplayProperties(NXSys2DApp::SApplicationControl& control, NMasterPropertyManager::CPropertyManager& properties)
		{
			control.fullscreen = properties.Property_GetIntegerValue("gfx_fullscreen", control.fullscreen) != 0;
			control.screenWidth = properties.Property_GetIntegerValue("gfx_screen_width", 800);
			control.screenHeight = properties.Property_GetIntegerValue("gfx_screen_height", 600);
			control.minimumScreenWidth = 800;
			control.minimumScreenHeight = 600;
			control.maximumScreenWidth = 10000;
			control.maximumScreenHeight = 10000;
			control.minimumScreenDepth = control.maximumScreenDepth = control.screenDepth = 32;
		}

		void StartSoundEffects(const NXSys2DApp::CApplication& application, NMasterPropertyManager::CPropertyManager& properties)
		{
			if (properties.Property_DoesExists("fx_off"))
				return;

			auto* storage = NXBasics::Runtime_AllocateWithNewHandler(sizeof(NDSManager::CManager), 1);

			if (!storage)
			{

				return;
			}

			auto* sound = ::new (storage) NDSManager::CManager(application.GetWindowHandle(), true);

			if constexpr (NDSManager::HasSoundQualitySelection)
			{
				sound->Quality_Set(properties.Property_GetIntegerValue("fx_quality", 1));
			}

			if (properties.Property_DoesExists("fx_volume"))
				sound->MainVolume_Set(properties.Property_GetIntegerValue("fx_volume"));
		}
	}

	// Original function: FUN_00401000
	CMasterControlProgram::CMasterControlProgram(NXSys2DApp::SApplicationControl control)
	{
		static_assert(offsetof(CMasterControlProgram, mGameControlStartupData) == 0x2C);
		static_assert(offsetof(CMasterControlProgram, mMainMenuIntroActive) == (sizeof(void*) == 8 ? 376 : 360));
		sTheObjectPtr = this;

		if (!new (std::nothrow) NXBasics::CXBSystemManager())
			return;

		auto* properties = new (std::nothrow) NMasterPropertyManager::CPropertyManager();

		if (!properties)
			return;

		properties->Options_Load();
		properties->Property_WorkOnIniFile("game.ini");
		properties->Property_WorkOnCommandLine(control.commandLine);
		properties->System_AddDefaultProperties();
		NC2Logic::RemasterAILog::Initialize();

		NRemaster::GameMedia::MountArchives(*properties);
		const auto spriteMode = properties->Property_GetIntegerValue("remaster_sprites", 1);
		NRemaster::HumanSprites::Initialize(spriteMode != 0, spriteMode > 1);

		ApplyDisplayProperties(control, *properties);
		auto* application = new (std::nothrow) NXSys2DApp::CApplication(control);

		if (!application)
			return;

		NXBasics::CFile::FileSystem_SystemPathName_Set("$gameroot$", ".");

		if (properties->Property_DoesExists("set_language"))
			NC2Logic::LanguageTool_SetCurrentLanguage(properties->Property_GetIntegerValue("set_language"));

		NNetwork::Network_InitializeCallsign();

		if (!application->StartUp())
		{

			return;
		}

		mDisplayWidth = application->GetDisplayWidth();
		mDisplayHeight = application->GetDisplayHeight();
		mDisplayDepth = application->GetDisplayDepth();
		ConfigureGameWindow(*application);
		HardwareMouseCursor_Enable();
		HardwareMouseCursor_SetMode(TMouseCursorModes::Normal);

		StartSoundEffects(*application, *properties);
		NGameMusic::StartUp();
		mProgramState = TProgramState::None;
	}

	// Original function: FUN_004015fb
	CMasterControlProgram::~CMasterControlProgram()
	{
		NC2Logic::RemasterAILog::Shutdown();
		// Cancel pending transitions so suspended menu resources are also retired.
		mWantedProgramState = TProgramState::NoRequest;
		System_ProgramState_EndCurrent();
		NGameMusic::StopWorker();

		NNetwork::Network_ShutDown();
		GameEngine_ShutDownEngine();
		NRemaster::HumanSprites::Shutdown();
		ProgressBar_Exit();

		mProgramState = TProgramState::Inactive;
		auto* application = NXSys2DApp::CApplication::sTheObjectPtr;

		if (application)
			application->ShutDown();

		NGameMusic::ShutDown();

		if (auto* sound = NDSManager::CManager::sTheObjectPtr)
		{
			sound->~CManager();
			NXBasics::Runtime_Free(sound);
		}

		delete application;
		delete NMasterPropertyManager::CPropertyManager::sTheObjectPtr;
		NRemaster::GameMedia::UnmountArchives();
		delete NXBasics::CXBSystemManager::sTheObjectPtr;

		mProgramState = TProgramState::NoRequest;
		sTheObjectPtr = nullptr;
	}

	// Original function: FUN_00401b85
	void CMasterControlProgram::GameEngine_ShutDownEngine()
	{
		if (!mEngineInitialized)
		{

			return;
		}

		GameEngine_ShutDownGame();
		auto* engineManager = NC2E2::gE2Manager;

		if (engineManager != nullptr)
		{
			NC2E2::E2Manager_Destruct(engineManager);
			NXBasics::Runtime_Free(engineManager);
		}

		auto* game = NC2Logic::gGame;

		if (game != nullptr)
		{
			NC2Logic::Game_Destruct(game);
			NXBasics::Runtime_Free(game);
		}

		mEngineInitialized = 0;
	}

	// Original function: FUN_00401bd5.
	void CMasterControlProgram::GameEngine_ShutDownGame()
	{
		if (mGameInitialized != 0)
		{
			NC2Logic::Game_ShutDown();
			mGameInitialized = 0;
		}
	}
}

namespace NC2LogicExternals
{
	// Original function: FUN_00401bfa.
	void External_Misc_PropertyString_AddString(const char* name, const char* value)
	{
		NMasterPropertyManager::CPropertyManager::sTheObjectPtr->Property_Add(name, false, 0, value);
	}
}