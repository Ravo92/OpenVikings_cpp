#include "C2CleanMapsManager.h"
#include "C2GameState.h"
#include "C2LogicLifetimeGlobals.h"
#include "GameApplication.h"
#include "MainMenuGuiManager.h"
#include "SwitchIdentifiers.h"
#include "MasterControlProgram.h"
#include "MasterPropertyManager.h"
#include "X2DApplication.h"
#include "X2DDisplay.h"
#include "XBitmap.h"

#ifdef _WIN32
#include <Windows.h>
#else
#include "XGuiDesktop.h"
#include <SDL3/SDL.h>
#endif
#include <cstdio>
#include <string>

static bool HasGameTitle(NXSys2DApp::TWindowHandle window)
{
#ifdef _WIN32
	wchar_t title[128]{};
	return GetWindowTextW(window, title, 128) && std::wstring(title) == L"OpenVikings - Cultures 2";
#else
	return std::string(SDL_GetWindowTitle(window)) == "OpenVikings - Cultures 2";
#endif
}

#ifndef _WIN32
static bool ClickOpeningMission(NXSys2DApp::CApplication& app, NMasterControlProgram::CMasterControlProgram& game)
{
	auto* window = app.GetWindowHandle();
	auto* menu = NC2MainMenuGuiManager::CGuiManager::sTheObjectPtr;
	menu->HandleCommand(SwitchIds::MainMenuCommand::ShowCampaignMap);
	if (!SDL_SetWindowSize(window, 800, 584) || !app.DoMessages() || game.System_Update())
		return false;

	// Greenland's red marker in the letterboxed 800 × 584 client area.
	constexpr float x = 316, y = 214;
	SDL_Event motion{};
	motion.type = SDL_EVENT_MOUSE_MOTION;
	motion.motion.windowID = SDL_GetWindowID(window);
	motion.motion.x = x;
	motion.motion.y = y;
	if (!SDL_PushEvent(&motion) || !app.DoMessages() || game.System_Update())
		return false;

	const auto* hovered = NXBaseGui::CDesktop::sTheObjectPtr->Element_GetUnderMousePtr();
	if (!hovered || hovered == menu->worldDisplayElement)
		return false;

	// Both transitions may be queued before the next game update.
	for (const auto type : { SDL_EVENT_MOUSE_BUTTON_DOWN, SDL_EVENT_MOUSE_BUTTON_UP })
	{
		SDL_Event button{};
		button.type = type;
		button.button.windowID = motion.motion.windowID;
		button.button.button = SDL_BUTTON_LEFT;
		button.button.down = type == SDL_EVENT_MOUSE_BUTTON_DOWN;
		button.button.x = x;
		button.button.y = y;
		if (!SDL_PushEvent(&button))
			return false;
	}
	return true;
}
#endif

int main(int argc, char** argv)
{
	if (argc != 2)
		return 1;
	NRemaster::InitializeGame(NRemaster::EGameVariant::Cultures2);

	std::string options = "intro_skip game_pre_stuff_skip set_language:";
	options += argv[1];
	NXSys2DApp::SApplicationControl control;
#ifdef _WIN32
	control.instance = GetModuleHandleW(nullptr);
	control.showCommand = SW_SHOW;
#endif
	control.commandLine = options.data();
	NMasterControlProgram::CMasterControlProgram game(control);
	if (!game.IsReady() || !game.System_ProgramState_StartUpSystem())
		return 2;

	auto* app = NXSys2DApp::CApplication::sTheObjectPtr;
	if (!HasGameTitle(app->GetWindowHandle()))
		return 5;
	int menuFrames = 0;
	while (menuFrames < 3)
	{
		if (!app->DoMessages() || game.System_Update())
			return 3;
		if (game.Remaster_IsMainMenuActive())
			++menuFrames;
	}

	auto* properties = NMasterPropertyManager::CPropertyManager::sTheObjectPtr;
	const auto resizeMenu = [&](int width, int height, bool softwareCursor)
	{
		properties->Property_Add("gui_mouse_software", true, softwareCursor, nullptr);
		game.DisplayResolution_SetDirectly(width, height, 16, false, false, false);
		return app->DoMessages() && !game.System_Update() && game.Remaster_IsMainMenuActive() &&
		       app->GetDisplayWidth() == width && app->GetDisplayHeight() == height && app->GetDisplayDepth() == 32;
	};
	if (!resizeMenu(1024, 768, true) || !resizeMenu(800, 600, false))
		return 6;

	// Exercise the real map, GUI callbacks, and composited output without
	// depending on which randomized map the main menu picked.
	bool varied = false;
	{
		NXBasics::CBitmap frame(app->GetDisplayWidth(), app->GetDisplayHeight(), 2);
		app->GetDisplay()->CopyCompositedFrame(&frame);
		const auto first = frame.Draw_GetPixel_Long(0, 0);
		for (int y = 0; y < app->GetDisplayHeight() && !varied; y += 16)
		{
			for (int x = 0; x < app->GetDisplayWidth(); x += 16)
			{
				if (frame.Draw_GetPixel_Long(x, y) != first)
				{
					varied = true;
					break;
				}
			}
		}
	}
	if (!varied)
		return 4;

	const auto* map = NC2Logic::gCleanMapsManager->CleanMapList_GetCampaignMapInfoPtr(1, 10);
	if (!map)
		return 7;
	const auto campaign = static_cast<unsigned>(map->campaignId);
	const auto mission = static_cast<unsigned>(map->campaignMapId);
	const auto selected = map->guid;
#ifdef _WIN32
	auto* menu = NC2MainMenuGuiManager::CGuiManager::sTheObjectPtr;
	menu->HandleCommand(SwitchIds::MainMenuCommand::StartSelectedCampaignMap, reinterpret_cast<std::uintptr_t>(&selected));
	if (game.PendingGame().mMode != SwitchIds::GameStartupMode::SingleMap ||
	    !game.PendingGame().mSingleMapGuid.IsEqualTo(selected))
		return 8;
#else
	if (!ClickOpeningMission(*app, game))
		return 8;
#endif
	for (int frame = 0; frame < 3; ++frame)
	{
		if (!app->DoMessages() || game.System_Update())
			return 9;
	}
	if (game.Remaster_IsMainMenuActive() || game.PendingGame().mMode != SwitchIds::GameStartupMode::None ||
	    !NC2Logic::gGameStaticVars.mapGuid.IsEqualTo(selected))
		return 10;

	game.DisplayResolution_SetDirectly(1024, 768, 32, false, false, false);
	if (!app->DoMessages() || game.System_Update() || app->GetDisplayWidth() != 1024 ||
	    app->GetDisplayHeight() != 768 || !NC2Logic::gGameStaticVars.mapGuid.IsEqualTo(selected))
		return 11;

	game.System_ProgramState_ChangeNextTimePossible(NMasterControlProgram::TProgramState::MainMenu, false);
	if (!app->DoMessages() || game.System_Update() || !game.Remaster_IsMainMenuActive())
		return 12;

	game.System_ProgramState_EndCurrent();
	std::printf("Campaign %u, map %u loaded, resized and returned to the menu.\n", campaign, mission);
	std::fflush(stdout);
	return 0;
}
