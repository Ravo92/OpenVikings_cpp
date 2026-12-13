#include "X2DApplication.h"
#include "XMMouseManager.h"

namespace NXSys2DApp
{
	bool CApplication::IsVirtualKeyPressed(std::uint32_t key) const
	{

		return IsApplicationActive() && SDL_GetKeyboardFocus() == GetWindowHandle() && mKeyboard.IsPressed(key);
	}

	bool CApplication::CopyClipboardText(char* destination, std::size_t capacity)
	{
		if (!destination || capacity == 0)
			return false;

		destination[0] = 0;
		auto* text = SDL_GetClipboardText();

		if (!text)
			return false;

		SDL_utf8strlcpy(destination, text, capacity);
		SDL_free(text);

		return destination[0] != 0;
	}

	bool CApplication::InitializePlatform()
	{

		return SDL_InitSubSystem(SDL_INIT_VIDEO);
	}

	void CApplication::ShutdownPlatform()
	{
		SDL_QuitSubSystem(SDL_INIT_VIDEO);
	}

	void CApplication::ResetPlatformInput()
	{
		mKeyboard = { };
	}

	void CApplication::RequestClose()
	{
		SDL_Event quit{ };
		quit.type = SDL_EVENT_QUIT;
		SDL_PushEvent(&quit);
	}

	SDisplayMode CApplication::QueryDesktopMode()
	{
		const auto* mode = SDL_GetDesktopDisplayMode(SDL_GetPrimaryDisplay());

		if (!mode)
			return { };

		return { static_cast<std::uint32_t>(mode->w), static_cast<std::uint32_t>(mode->h), 32 };
	}

	void CApplication::CollectDisplayModes()
	{
		int count = 0;
		auto** modes = SDL_GetFullscreenDisplayModes(SDL_GetPrimaryDisplay(), &count);

		for (int index = 0; index < count; ++index)
		{
			AddDisplayMode(modes[index]->w, modes[index]->h);
		}

		SDL_free(modes);
	}

	bool CApplication::DoMessages()
	{
		if (!mWindow)
			return false;

		auto* mouse = NXSysMouseManager::CMouseManager::sTheObjectPtr;
		auto* keys = NXSysKeyManager::CKeyManager::sTheObjectPtr;
		SDL_Event event;

		for (unsigned count = 0; count < 1024 && SDL_PollEvent(&event); ++count)
		{
			if (event.type == SDL_EVENT_QUIT)
				return false;

			if (auto* target = SDL_GetWindowFromEvent(&event);
			    target && target != GetWindowHandle())
				continue;

			if (windowMessageCallback && windowMessageCallback(GetWindowHandle(), event) == 0)
				continue;

			if (event.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED)
				return false;

			if (fullscreenToggle && (event.type == SDL_EVENT_KEY_DOWN || event.type == SDL_EVENT_KEY_UP) &&
			    (event.key.key == SDLK_F11 || (event.key.key == SDLK_RETURN && (event.key.mod & SDL_KMOD_ALT))))
			{
				if (event.type == SDL_EVENT_KEY_DOWN && !event.key.repeat)
					ToggleFullscreen();

				continue;
			}

			if (keys)
				mKeyboard.HandleEvent(event, *keys);

			mWindow->HandleWindowEvent(event);
			const bool button = event.type == SDL_EVENT_MOUSE_BUTTON_DOWN || event.type == SDL_EVENT_MOUSE_BUTTON_UP;

			if (mouse && (button || event.type == SDL_EVENT_MOUSE_MOTION || event.type == SDL_EVENT_MOUSE_WHEEL || event.type == SDL_EVENT_WINDOW_MOUSE_LEAVE))
				mouse->HandleMouseEvent(event);

			// Preserve one button transition per game update, matching the Win32 pump.

			if (button)
				break;
		}

		if (mouse)
			mouse->UpdateMouseState();

		return true;
	}
}