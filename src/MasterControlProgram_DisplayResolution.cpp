#include "C2EngineDisplayAccess.h"
#include "C2LifetimeAccess.h"
#include "C2ObjectLayout.h"
#include "InGameGuiManager.h"
#include "MainMenuGuiManager.h"
#include "MasterControlProgram.h"
#include "MasterPropertyManager.h"
#include "X2DApplication.h"

#include <cstdint>

namespace NMasterControlProgram
{
	// Original function: FUN_004017a7
	void CMasterControlProgram::DisplayResolution_SetDirectly(std::int32_t width, std::int32_t height, std::uint32_t depth, bool updateStoredResolution, bool saveOptions, bool skipValidation)
	{
		// Saved options and movie requests can still specify 16-bit color.
		depth = 32;

		if (updateStoredResolution)
		{
			mDisplayWidth = width;
			mDisplayHeight = height;
			mDisplayDepth = static_cast<std::int32_t>(depth);
		}

		auto* app = NXSys2DApp::CApplication::sTheObjectPtr;

		if (app->GetDisplayWidth() == width && app->GetDisplayHeight() == height && app->GetDisplayDepth() == static_cast<int>(depth))
		{

			return;
		}

		const auto resizeDesktop = [&](auto& gui)
		{
			// Reopening the desktop replaces both the world element and its display.
			const auto worldDisplay = [&gui]
			{

				return NC2Lifetime::Read<void*>(gui.GetDesktop(), NC2Layout::WorldGuiElementOffset::Display);
			};
			std::uint32_t center = 0;
			NC2E2::DE_Misc_GetDisplayedCenterMapPosition(worldDisplay(), &center);
			gui.Desktop_Close();
			app->SetDisplayMode(width, height, depth, skipValidation);
			gui.Desktop_Open(app->GetDisplayWidth(), app->GetDisplayHeight(), app->GetDisplayDepth());
			NC2E2::DE_SetWantedPositionToMapPoint(worldDisplay(), &center);
		};

		if (mProgramState == TProgramState::Game || mProgramState == TProgramState::GameAlternate)
		{
			resizeDesktop(*NInGameGuiManager::CInGameGuiManager::sTheObjectPtr);
		}
		else if (mProgramState == TProgramState::MainMenu)
		{
			resizeDesktop(*NC2MainMenuGuiManager::CGuiManager::sTheObjectPtr);
		}
		else
		{
			app->SetDisplayMode(width, height, depth, skipValidation);
		}

		if (saveOptions)
		{
			NMasterPropertyManager::CPropertyManager::sTheObjectPtr->Options_Save_Global();
		}

		HardwareMouseCursor_ReSet();
	}

	// Original function: FUN_00401936
	void CMasterControlProgram::DisplayResolution_SetDuringNextMainloop(std::int32_t width, std::int32_t height, std::uint32_t depth)
	{
		mRequestedDisplayWidth = width;
		mRequestedDisplayHeight = height;
		mRequestedDisplayDepth = depth;
		mDisplayResolutionChangeRequested = true;
	}

	// Original function: FUN_00401952
	void CMasterControlProgram::DisplayResolution_ResetToUserResolution()
	{
		DisplayResolution_SetDirectly(mDisplayWidth, mDisplayHeight, static_cast<std::uint32_t>(mDisplayDepth), true, false, false);
	}

	// Original function: FUN_00401967
	void CMasterControlProgram::DisplayResolution_CheckChangeRequest()
	{
		if (!mDisplayResolutionChangeRequested)
		{

			return;
		}

		mDisplayResolutionChangeRequested = false;

		DisplayResolution_SetDirectly(mRequestedDisplayWidth, mRequestedDisplayHeight, mRequestedDisplayDepth, true, true, false);
	}
}