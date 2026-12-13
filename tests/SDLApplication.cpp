#include "X2DApplication.h"
#include "X2DDisplay.h"
#include "XCrtFileAccess.h"
#include "XMMouseManager.h"
#include "XSystemManager.h"

#include <cstdlib>

namespace
{
	int toggles = 0;

	void Check(bool condition)
	{
		if (!condition)
		{
			SDL_Log("Application check failed. SDL error: %s", SDL_GetError());
			std::abort();
		}
	}
}

int main()
{
	using namespace NXSys2DApp;
	using NXSysKeyManager::CKeyManager;
	using NXSysMouseManager::CMouseManager;
	Check(SDL_SetHintWithPriority(SDL_HINT_VIDEO_DRIVER, "dummy", SDL_HINT_OVERRIDE));
	const NXBasics::RuntimeNewHandler hostHandler = [](std::size_t)
	{

		return 0;
	};
	const auto previousHandler = NXBasics::Runtime_SetNewHandler(hostHandler);
	const auto previousMode = NXBasics::Runtime_SetNewHandlerMode(0);
	{
		SApplicationControl control;
		control.fullscreenToggledCallback = []
		{
			++toggles;
		};
		CApplication app(control);
		Check(NXBasics::Runtime_SetNewHandlerMode(1) == 1);
		Check(app.StartUp());
		auto* window = app.GetWindowHandle();

		char clipboard[8]{ };
		Check(SDL_SetClipboardText("A\xc4\x8d\xf0\x9f\x8c\x8d!"));
		Check(CApplication::CopyClipboardText(clipboard, sizeof(clipboard)));
		Check(SDL_strcmp(clipboard, "A\xc4\x8d\xf0\x9f\x8c\x8d") == 0);
		Check(CApplication::CopyClipboardText(clipboard, 6));
		Check(SDL_strcmp(clipboard, "A\xc4\x8d") == 0);
		Check(CApplication::CopyClipboardText(clipboard, 3));
		Check(SDL_strcmp(clipboard, "A") == 0);
		Check(!CApplication::CopyClipboardText(clipboard, 1) && clipboard[0] == 0);
		Check(!CApplication::CopyClipboardText(nullptr, 0));
		Check(SDL_ClearClipboardData());
		Check(!CApplication::CopyClipboardText(clipboard, sizeof(clipboard)));

		Check(!app.StartUp() && app.GetWindowHandle() == window);
		const auto& modes = app.GetDisplayModeData();
		Check(modes.desktopWidth && modes.desktopHeight && modes.fullscreenDisplayModeCount);

		for (std::uint32_t i = 0; i < modes.fullscreenDisplayModeCount; ++i)
		{
			const auto& mode = modes.fullscreenDisplayModes[i];
			Check(mode.depth == 32 && app.CanDisplayModeBeActivated(true, mode.width, mode.height, mode.depth));

			if (i > 0)
			{
				const auto& previous = modes.fullscreenDisplayModes[i - 1];
				const auto area = mode.width * mode.height;
				const auto previousArea = previous.width * previous.height;
				Check(area > previousArea || (area == previousArea && mode.width > previous.width));
			}
		}

		Check(app.GetWindowHandle() && app.GetDisplay() && CKeyManager::sTheObjectPtr && CMouseManager::sTheObjectPtr);
		Check(app.GetDisplayWidth() == 800 && app.GetDisplayHeight() == 600);
		Check(SDL_SetWindowSize(window, 1200, 600));
		auto* display = app.GetDisplay();
		const auto view = display->GetPresentationViewport();
		Check(view.x == 200 && view.y == 0 && view.width == 800 && view.height == 600);
		const auto left = display->ClientToGame({ 0, 300 });
		const auto right = display->ClientToGame({ 1199, 300 });
		Check(left.x == 0 && left.y == 300 && right.x == 799 && right.y == 300);
		int width = 800, height = 600;
		Check(display->ConfigureHud(width, height));
		const auto center = display->ClientToGame({ 600, 300 });
		const auto bottom = display->GameToClient({ width, height });
		Check(center.x == width / 2 && center.y == height / 2 && bottom.x == 1000 && bottom.y == 600);
		Check(SDL_SetWindowSize(window, 320, 240));
		const auto corner = display->ClientToGame({ 319, 239 });
		Check(corner.x == width - 1 && corner.y == height - 1);
		display->DisableHud();

		Check(app.SetDisplayMode(1024, 768, 32, false));
		Check(app.GetDisplayWidth() == 1024 && app.GetDisplayHeight() == 768);
		app.UpdateDisplay();
		Check(app.DoMessages());

		SDL_Event event{ };
		event.type = SDL_EVENT_KEY_DOWN;
		event.key.key = SDLK_F11;
		Check(SDL_PushEvent(&event));
		event.key.key = SDLK_LEFT;
		Check(SDL_PushEvent(&event));
		Check(app.DoMessages());
		NXSysKeyManager::SKeyMessage message{ };
		Check(CKeyManager::sTheObjectPtr->GetKey(message) && message.keyCode == 37);
		Check(app.IsFullscreen() && toggles == 1);
		Check(app.ToggleFullscreen() && !app.IsFullscreen() && toggles == 2);

		event = { };
		event.type = SDL_EVENT_KEY_DOWN;
		event.key.key = SDLK_SPACE;
		Check(SDL_PushEvent(&event));
		event.type = SDL_EVENT_WINDOW_FOCUS_LOST;
		event.window.windowID = SDL_GetWindowID(app.GetWindowHandle());
		Check(SDL_PushEvent(&event));
		Check(app.DoMessages());
		Check(!app.IsApplicationActive() && !app.IsWindowActive());
		Check(!app.IsVirtualKeyPressed('A'));
		Check(CKeyManager::sTheObjectPtr->GetKeyboardMessage(message) == 0);
		event.type = SDL_EVENT_WINDOW_FOCUS_GAINED;
		Check(SDL_PushEvent(&event));
		Check(app.DoMessages() && app.IsApplicationActive() && app.IsWindowActive());

		event = { };
		event.type = SDL_EVENT_MOUSE_BUTTON_DOWN;
		event.button.button = SDL_BUTTON_LEFT;
		Check(SDL_PushEvent(&event));
		event.type = SDL_EVENT_MOUSE_BUTTON_UP;
		Check(SDL_PushEvent(&event));
		event.type = SDL_EVENT_QUIT;
		Check(SDL_PushEvent(&event));
		Check(app.DoMessages());
		Check(app.DoMessages());
		Check(!app.DoMessages());

		app.ShutDown();
		Check(!app.GetWindowHandle() && !app.GetDisplay() && !CKeyManager::sTheObjectPtr && !CMouseManager::sTheObjectPtr);
		Check(app.StartUp());
	}
	Check(!CApplication::sTheObjectPtr && !NXBasics::CXBSystemManager::sTheObjectPtr);
	Check(!CKeyManager::sTheObjectPtr && !CMouseManager::sTheObjectPtr);
	Check(SDL_WasInit(SDL_INIT_VIDEO) == 0);
	Check(NXBasics::Runtime_SetNewHandlerMode(1) == 0);
	Check(NXBasics::Runtime_SetNewHandler(hostHandler) == hostHandler);
	{
		NXBasics::CXBSystemManager system;
	}
	Check(NXBasics::Runtime_SetNewHandlerMode(previousMode) == 1);
	Check(NXBasics::Runtime_SetNewHandler(previousHandler) == hostHandler);
}