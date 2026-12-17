#include "platform/Clock.h"
#include "C2LanguageTools.h"
#include "C2LifetimeAccess.h"
#include "C2ObjectLayout.h"
#include "C2RuntimeConstants.h"
#include "MasterControlProgram.h"
#include "MasterPropertyManager.h"
#include "RemasterLog.h"
#include "SwitchIdentifiers.h"
#include "X2DApplication.h"
#include "XBitmap.h"
#include "XCrtFileAccess.h"
#include "XFile.h"
#include "XFont.h"
#include "XMKeyManager.h"
#include "XMMouseManager.h"
#include "XNumericConstants.h"
#include "XPalette.h"
#include "XPicture.h"
#include "XStorableIO.h"

#include <new>
#include <utility>

namespace
{
	using NMasterControlProgram::STitleScreenStorage;

	// Complete 0050F630..0050F637 region: unclassified cleared byte, padding, manager pointer.
	// Windows has no read xref for the cleared byte; its legacy field name is retained.
	struct STitleScreenStaticVars
	{
		std::uint8_t state;
		std::byte padding[3];
		STitleScreenStorage* manager;
	};

	static STitleScreenStaticVars gTitleScreen{ };
	// Remaster-only input latch; not part of the original static region or saved data.
	static bool gTitleScreenMouseButtonDown = false;

	static NXBasics::CBitmap* LoadDisplayPicture(const char* fileName)
	{
		NXBasics::CPicture picture(fileName);
		auto* source = picture.GetBitmap();

		if (!source)
			return nullptr;

		const auto& bounds = source->GetRectangle();
		const auto depth = NXBasics::ConvertBitsToTDepth(NXSys2DApp::CApplication::sTheObjectPtr->GetDisplayDepth());
		auto* copy = new (std::nothrow) NXBasics::CBitmap(bounds.width, bounds.height, depth);

		if (copy)
			source->CopyIntoBitmap(copy, 0, 0);

		return copy;
	}

	// Original function: FUN_00402e88.
	static bool TitleScreen_GfxData_Load(STitleScreenStorage* manager)
	{
		char fileName[260];

		if (!NC2Logic::LanguageTool_GetFilename("data\\gui\\lang\\%s\\pictures\\titlescreen.bmp", fileName, false))
			return false;

		manager->pictureBitmap = LoadDisplayPicture(fileName);

		if (!manager->pictureBitmap)
			return false;

		manager->screenBitmap = NMasterControlProgram::SMoviePlayback::CreateScreen();

		if (!manager->screenBitmap)
			return false;

		manager->font = static_cast<NXBasics::CFont*>(NXBasics::XB_Storable_LoadObject("data\\gui\\fonts\\font10.fnt"));

		if (!manager->font)
			return false;

		NC2Lifetime::Write<std::int32_t>(manager->font, NC2Layout::FontOffset::CharacterSpacing, -1);

		manager->grayscalePalette = new (std::nothrow) NXBasics::CPalette();

		if (!manager->grayscalePalette)
			return false;

		auto* colors = reinterpret_cast<NXBasics::SColorRGB*>(manager->grayscalePalette->GetColorData());

		for (std::uint32_t index = 0; index < NC2Runtime::TitleScreenLimits::PaletteColors; ++index)
		{
			const auto level = static_cast<std::uint8_t>(index);
			colors[index].SetColors(level, level, level);
		}

		return true;
	}

	// Original function: FUN_00402fcb.
	static void TitleScreen_GfxData_Free(STitleScreenStorage* manager)
	{
		delete std::exchange(manager->grayscalePalette, nullptr);
		delete std::exchange(manager->font, nullptr);
		delete std::exchange(manager->screenBitmap, nullptr);
		delete std::exchange(manager->pictureBitmap, nullptr);
	}

	// Original function: FUN_00402c08.
	static void TitleScreen_UpdateDisplay(STitleScreenStorage* manager)
	{
		if (manager->movie.IsPlaying())
		{
			manager->movie.Update();

			return;
		}

		if (!manager->movie.active)
			manager->pictureBitmap->CopyIntoBitmap_FitIn(manager->screenBitmap);

		NXSys2DApp::CApplication::sTheObjectPtr->BitmapToScreen(manager->screenBitmap, 0, 0);
	}

	// Original function: FUN_00402c90.
	static void TitleScreen_ToNextMode(STitleScreenStorage* manager)
	{
		manager->movie.Stop();

		if (manager->nextIntroPending != 0)
		{
			manager->nextIntroPending = 0;
			manager->movie.Request("intro");

			if (manager->movie.Start(*manager->screenBitmap))
				return;
		}

		auto* master = NMasterControlProgram::CMasterControlProgram::sTheObjectPtr;

		if (master->Remaster_IsMainMenuIntroActive())
		{
			// Remaster: do not flash the title image or reload the menu's map.
			master->DisplayResolution_ResetToUserResolution();
			master->System_ProgramState_ChangeNextTimePossible(NMasterControlProgram::TProgramState::MainMenu, false);

			return;
		}

		if (manager->movie.requested != 0)
		{
			NMasterControlProgram::CMasterControlProgram::sTheObjectPtr->DisplayResolution_ResetToUserResolution();
			TitleScreen_GfxData_Free(manager);

			if (!TitleScreen_GfxData_Load(manager))
			{
				master->RequestExit();
				return;
			}
		}

		if (manager->prePictureSequence != 0 || manager->postPictureSequence != 0)
		{
			const auto index = manager->pictureIndex + 1u;
			manager->pictureIndex = index;
			const char* prefix = manager->prePictureSequence != 0 ? "pre" : "post";
			char fileName[200];
			NXBasics::Runtime_PrintString(fileName, "datax\\pictures\\%s%2.2d.bmp", prefix, NXBasics::Runtime_TimeSigned32(index));

			if (NXBasics::CFile::FileSystem_Tool_FileExists(fileName, true))
			{
				auto* picture = LoadDisplayPicture(fileName);

				if (!picture)
				{
					master->RequestExit();
					return;
				}

				delete std::exchange(manager->pictureBitmap, picture);
				manager->pictureStartedAtMilliseconds = NRemaster::Platform::Milliseconds();
				return;
			}

			if (NMasterPropertyManager::CPropertyManager::sTheObjectPtr->Property_DoesExists("game_start_pre_intro"))
			{
				NMasterPropertyManager::CPropertyManager::sTheObjectPtr->Property_Remove("game_start_pre_intro");
				NMasterControlProgram::CMasterControlProgram::sTheObjectPtr->System_ProgramState_ChangeNextTimePossible(NMasterControlProgram::TProgramState::TitleScreen, true);
				return;
			}

			if (manager->postPictureSequence != 0)
			{
				master->RequestExit();

				return;
			}
		}

		for (std::uint32_t frame = 0; frame < NC2Runtime::TitleScreenLimits::TransitionDisplayUpdates; ++frame)
		{
			TitleScreen_UpdateDisplay(manager);
			NXSys2DApp::CApplication::sTheObjectPtr->UpdateDisplay();
		}

		const bool startGame = NMasterPropertyManager::CPropertyManager::sTheObjectPtr->Property_DoesExists("start_map") || NMasterPropertyManager::CPropertyManager::sTheObjectPtr->Property_DoesExists("skip_main_menu");
		NMasterControlProgram::CMasterControlProgram::sTheObjectPtr->System_ProgramState_ChangeNextTimePossible(startGame ? NMasterControlProgram::TProgramState::Game : NMasterControlProgram::TProgramState::MainMenu, false);
	}

	// Original function: FUN_004027d2.
	static bool TitleScreen_Construct(STitleScreenStorage* manager)
	{
		gTitleScreen.manager = manager;
		gTitleScreen.state = 0;
		gTitleScreenMouseButtonDown = NXSysMouseManager::CMouseManager::sTheObjectPtr->IsAnyButtonDown();

		if (NMasterPropertyManager::CPropertyManager::sTheObjectPtr->Property_DoesExists("game_start_pre_picture_sequence"))
		{
			NMasterPropertyManager::CPropertyManager::sTheObjectPtr->Property_Remove("game_start_pre_picture_sequence");

			if (NXBasics::CFile::FileSystem_Tool_FileExists("datax\\pictures\\pre00.bmp", true))
			{
				manager->pictureIndex = NXBasics::IntegerRange::UInt32Maximum;
				manager->prePictureSequence = 1;
				NMasterPropertyManager::CPropertyManager::sTheObjectPtr->Property_Add("game_start_pre_intro", false, 0, nullptr);
			}
		}

		if (manager->prePictureSequence == 0)
		{
			if (!NMasterPropertyManager::CPropertyManager::sTheObjectPtr->Property_DoesExists("intro_skip"))
			{
				manager->movie.Request("intro_00");
				manager->nextIntroPending = 1;
			}

			NMasterPropertyManager::CPropertyManager::sTheObjectPtr->Property_Add("intro_skip", false, 0, nullptr);

			manager->movie.ConsumeProperty("start_fmv");
		}

		if (manager->movie.requested == 0 && NMasterPropertyManager::CPropertyManager::sTheObjectPtr->Property_DoesExists("game_start_post_picture_sequence"))
		{
			NMasterPropertyManager::CPropertyManager::sTheObjectPtr->Property_Remove("game_start_post_picture_sequence");
			manager->pictureIndex = NXBasics::IntegerRange::UInt32Maximum;
			manager->postPictureSequence = 1;
		}

		manager->movie.SetResolution();

		if (!TitleScreen_GfxData_Load(manager))
			return false;

		if (manager->movie.requested != 0)
		{
			manager->movie.Start(*manager->screenBitmap);
		}
		else if (manager->prePictureSequence != 0 || manager->postPictureSequence != 0 || NMasterPropertyManager::CPropertyManager::sTheObjectPtr->Property_DoesExists("tincat") || NMasterPropertyManager::CPropertyManager::sTheObjectPtr->Property_DoesExists("game_pre_stuff_skip"))
		{
			TitleScreen_ToNextMode(manager);
		}

		return true;
	}

	// Original function: FUN_00402a15.
	static void TitleScreen_Destruct(STitleScreenStorage* manager)
	{
		manager->movie.Release();
		TitleScreen_GfxData_Free(manager);
		gTitleScreen.manager = nullptr;
	}

	// Original function: FUN_00402a58.
	static void TitleScreen_System_Update(STitleScreenStorage* manager)
	{
		const bool mouseButtonDown = NXSysMouseManager::CMouseManager::sTheObjectPtr->IsAnyButtonDown();
		const bool mousePressed = mouseButtonDown && !gTitleScreenMouseButtonDown;
		gTitleScreenMouseButtonDown = mouseButtonDown;

		bool advance = manager->movie.requested != 0 && !manager->movie.IsPlaying();

		if (!advance && (manager->postPictureSequence != 0 || manager->prePictureSequence != 0))
			advance = NRemaster::Platform::Milliseconds() - manager->pictureStartedAtMilliseconds > NC2Runtime::TitleScreenTiming::PictureDurationMillisecondsUnsigned;

		if (advance)
		{
			TitleScreen_ToNextMode(manager);

			return;
		}

		NXSysKeyManager::SKeyMessage message;

		if ((NXSysKeyManager::CKeyManager::sTheObjectPtr->GetKey(message) && message.state != 0 && (message.TextCharacter() == SwitchIds::TitleScreenSkipKey::Space || message.keyCode == SwitchIds::TitleScreenSkipKey::Escape)) || mousePressed)
		{
			NXSysKeyManager::CKeyManager::sTheObjectPtr->Init();
			NRemaster::Logging::Event(NRemaster::Logging::ECategory::Renderer, "title_input_skip", "mouse_press=%u fmv=%u next_intro=%u", static_cast<unsigned>(mousePressed), static_cast<unsigned>(manager->movie.requested), static_cast<unsigned>(manager->nextIntroPending));
			TitleScreen_ToNextMode(manager);
		}
		else
		{
			TitleScreen_UpdateDisplay(manager);
		}
	}
}

namespace NMasterControlProgram
{
	void CMasterControlProgram::Remaster_PlayMainMenuIntro()
	{
		if (!Remaster_IsMainMenuActive() || mWantedProgramState != TProgramState::NoRequest)
		{

			return;
		}

		mMainMenuIntroActive = true;
		NMasterPropertyManager::CPropertyManager::sTheObjectPtr->Property_Remove("intro_skip");
		System_ProgramState_ChangeNextTimePossible(TProgramState::TitleScreen, false);
	}

	// Original function: FUN_00402773.
	bool CMasterControlProgram::System_ProgramState_TitleScreen_StartUp()
	{
		mProgramState = TProgramState::TitleScreenStartUp;

		auto* memory = NXBasics::Runtime_AllocateWithNewHandler(sizeof(STitleScreenStorage));

		if (!memory || !TitleScreen_Construct(::new (memory) STitleScreenStorage{ }))
		{
			System_ProgramState_TitleScreen_ShutDown();
			RequestExit();
			return false;
		}

		mProgramState = TProgramState::TitleScreen;

		return true;
	}

	// Original function: FUN_0040279c.
	void CMasterControlProgram::System_ProgramState_TitleScreen_ShutDown()
	{
		mProgramState = TProgramState::TitleScreenShutDown;

		if (auto* manager = gTitleScreen.manager)
		{
			TitleScreen_Destruct(manager);
			NXBasics::Runtime_Free(manager);
		}

		if (mMainMenuIntroActive && mWantedProgramState != TProgramState::MainMenu)
		{
			// A window close or another transition still owns full menu cleanup.
			mMainMenuIntroActive = false;
			System_ProgramState_MainMenu_ShutDown();
		}

		mProgramState = TProgramState::None;
	}

	// Original function: FUN_004027c7.
	void CMasterControlProgram::System_ProgramState_TitleScreen_Update()
	{
		TitleScreen_System_Update(gTitleScreen.manager);
	}
}