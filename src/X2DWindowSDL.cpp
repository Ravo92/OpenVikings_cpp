#include "X2DApplication.h"
#include "X2DDisplay.h"
#include "XMMouseManager.h"

#include <new>

namespace NXSys2DApp
{
	CWindow::CWindow(const SApplicationControl& control)
	    : mWindowHandle(SDL_CreateWindow("OpenVikings", control.screenWidth, control.screenHeight, SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY)),
	      mApplicationActive(false), mWindowActive(false), mInitialized(false), mMouseCaptureSuspended(false), mDisplay(nullptr)
	{
		if (!mWindowHandle || !SDL_StartTextInput(mWindowHandle))
			return;

		mDisplay = new (std::nothrow) CDisplay(control.fullscreen);

		if (!mDisplay || !mDisplay->StartUp(mWindowHandle, control.screenWidth, control.screenHeight, control.screenDepth))
		{

			return;
		}

		const auto flags = SDL_GetWindowFlags(mWindowHandle);
		mApplicationActive = (flags & SDL_WINDOW_INPUT_FOCUS) != 0;
		mWindowActive = mApplicationActive && !(flags & SDL_WINDOW_MINIMIZED);
		mInitialized = true;
	}

	CWindow::~CWindow()
	{
		delete mDisplay;

		if (mWindowHandle)
			SDL_DestroyWindow(mWindowHandle);
	}

	void CWindow::Update()
	{
		if (mInitialized && !(SDL_GetWindowFlags(mWindowHandle) & SDL_WINDOW_MINIMIZED))
			mDisplay->Update();
	}

	void CWindow::ReleaseCursorForDialog()
	{
		// Release cursor constraints before displaying a modal dialog.
		SDL_SetWindowMouseRect(mWindowHandle, nullptr);
		SDL_SetWindowRelativeMouseMode(mWindowHandle, false);
	}

	void CWindow::HandleWindowEvent(const SDL_Event& event)
	{
		auto* mouse = NXSysMouseManager::CMouseManager::sTheObjectPtr;

		switch (event.type)
		{
			case SDL_EVENT_WINDOW_FOCUS_GAINED:
			case SDL_EVENT_WINDOW_FOCUS_LOST:
				mApplicationActive = event.type == SDL_EVENT_WINDOW_FOCUS_GAINED;
				mWindowActive = mApplicationActive && !(SDL_GetWindowFlags(mWindowHandle) & SDL_WINDOW_MINIMIZED);

				if (mouse)
					mouse->Callback_WindowActivationChanged(mWindowActive);

				if (auto* app = CApplication::sTheObjectPtr;
				    app && app->applicationActivationCallback)
					app->applicationActivationCallback();

				break;
			case SDL_EVENT_WINDOW_MINIMIZED:
			case SDL_EVENT_WINDOW_RESTORED:
				mWindowActive = mApplicationActive && event.type == SDL_EVENT_WINDOW_RESTORED;

				if (mouse)
					mouse->Callback_WindowActivationChanged(mWindowActive);

				break;
			case SDL_EVENT_WINDOW_RESIZED:
			case SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED:
			case SDL_EVENT_WINDOW_MOVED:
				if (mouse)
					mouse->ResetMouseState();

				break;
			case SDL_EVENT_WINDOW_EXPOSED:
				Update();
				break;
		}
	}
}