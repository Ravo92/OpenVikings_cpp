#pragma once

#ifdef _WIN32
#include <Windows.h>
#else
struct SDL_Window;
union SDL_Event;
#endif

#include <cstddef>
#include <cstdint>

namespace NXSys2DApp
{
	class CDisplay;
	struct SApplicationControl;
#ifdef _WIN32
	using TWindowHandle = HWND;
#else
	using TWindowHandle = SDL_Window*;
#endif

	class CWindow
	{
	  public:
		// Original function: FUN_0047b524
		explicit CWindow(const SApplicationControl& control);
#ifdef _WIN32

		// Original function: FUN_0047b662
		LRESULT HandleWindowMessage(HWND windowHandle, UINT message, WPARAM wParam, LPARAM lParam);
#else
		void HandleWindowEvent(const SDL_Event& event);
#endif

		~CWindow();
		CWindow(const CWindow&) = delete;
		CWindow& operator=(const CWindow&) = delete;

		// Original function: FUN_0047b888
		void Update();

		// Original function: FUN_0047b895
		void ReleaseCursorForDialog();

		TWindowHandle GetWindowHandle() const
		{

			return mWindowHandle;
		}

		bool IsApplicationActive() const
		{

			return mApplicationActive;
		}

		bool IsWindowActive() const
		{

			return mWindowActive;
		}

		bool IsMouseCaptureAllowed() const
		{

			return mWindowActive && mApplicationActive && !mMouseCaptureSuspended;
		}

		bool IsInitialized() const
		{

			return mInitialized;
		}

		CDisplay* GetDisplay() const
		{

			return mDisplay;
		}

	  private:
#ifdef _WIN32
		void l_DeleteDisplay();

		static constexpr const wchar_t* WindowClassName = L"OpenVikings.Remaster.Window";

		// Original function: FUN_0047b638
		static LRESULT CALLBACK WindowProcedure(HWND windowHandle, UINT message, WPARAM wParam, LPARAM lParam);
#endif

		TWindowHandle mWindowHandle; // +0x00
		bool mApplicationActive;     // +0x04
		bool mWindowActive;          // +0x05
		bool mInitialized;           // +0x06
		bool mMouseCaptureSuspended; // Remaster state in the former padding byte.
		CDisplay* mDisplay;          // +0x08
#ifdef _WIN32
		HINSTANCE mInstance; // +0x0C
		int mShowCommand;    // +0x10
#endif
	};

#ifdef _WIN32
	static_assert(sizeof(CWindow) == (sizeof(void*) == 8 ? 40 : 20), "Unexpected native window layout");
#endif
}
