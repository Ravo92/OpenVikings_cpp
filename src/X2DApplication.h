#pragma once

#ifndef _WIN32
#include "platform/SDLKeyboard.h"
#endif

#include "X2DWindow.h"
#include <cstddef>
#include <cstdint>

namespace NXBasics
{
	class CBitmap;
}

namespace NXSys2DApp
{
	using TApplicationCallback = void(__cdecl*)();
#ifdef _WIN32
	using TWindowMessageCallback = int(__cdecl*)(HWND windowHandle, UINT message, WPARAM wParam, LPARAM lParam);
#else
	using TWindowMessageCallback = int (*)(SDL_Window*, const SDL_Event&);
#endif

	struct SApplicationControl
	{
		// Original function: FUN_00479076
		SApplicationControl() = default;

#ifdef _WIN32
		HINSTANCE instance = nullptr;
		HINSTANCE previousInstance = nullptr;
		char* commandLine = nullptr;
		int showCommand = 0;
#else
		char* commandLine = nullptr;
#endif

		bool fullscreen = false;
		std::byte padding11[3]{ };

		std::int32_t screenWidth = 800;
		std::int32_t screenHeight = 600;
		std::int32_t screenDepth = 32;

		std::int32_t minimumScreenWidth = 640;
		std::int32_t minimumScreenHeight = 400;
		std::int32_t minimumScreenDepth = 32;

		std::int32_t maximumScreenWidth = 1600;
		std::int32_t maximumScreenHeight = 1200;
		std::int32_t maximumScreenDepth = 32;

		bool fullscreenToggle = true;
		std::byte padding39[3]{ };

		TApplicationCallback fullscreenToggledCallback = nullptr;
		TApplicationCallback applicationActivationCallback = nullptr;
		TWindowMessageCallback windowMessageCallback = nullptr;
	};

#ifdef _WIN32
	static_assert(sizeof(SApplicationControl) == (sizeof(void*) == 8 ? 96 : 72), "Unexpected native application control layout");
#endif

	struct SDisplayMode
	{
		std::uint32_t width;
		std::uint32_t height;
		std::uint32_t depth;
	};

	static_assert(sizeof(SDisplayMode) == 12);

	struct SDisplayModeData
	{
		std::uint32_t desktopWidth;
		std::uint32_t desktopHeight;
		std::uint32_t desktopDepth;
		std::uint32_t fullscreenDisplayModeCount;
		SDisplayMode fullscreenDisplayModes[80];
	};

	static_assert(sizeof(SDisplayModeData) == 976);

	class CWindow;

	class CApplication : public SApplicationControl
	{
	  public:
		// Original function: FUN_00478c02
		bool SetDisplayMode(std::int32_t width, std::int32_t height, std::uint32_t depth, bool skipDisplayModeValidation);

		// Original function: FUN_00478c98
		bool ToggleFullscreen();

		// Original function: FUN_00478ce0
		void ReleaseCursorForDialog();

		// Original function: FUN_00478ced
		TWindowHandle GetWindowHandle() const;
		CDisplay* GetDisplay() const;

		bool IsMouseCaptureAllowed() const
		{

			return mWindow != nullptr && mWindow->IsMouseCaptureAllowed();
		}

		// Original function: FUN_00478cfa
		bool IsWindowActive() const;

		// Original function: FUN_00478d08
		bool IsApplicationActive() const;
		bool IsVirtualKeyPressed(std::uint32_t key) const;

		// Copy complete UTF-8 characters, reserving one byte for the terminator.
		static bool CopyClipboardText(char* destination, std::size_t capacity);

		// Original function: FUN_00478d16
		int GetDisplayWidth() const;

		// Original function: FUN_00478d27
		int GetDisplayHeight() const;

		// Original function: FUN_00478d38
		int GetWindowOffsetX() const;

		// Original function: FUN_00478d4b
		int GetWindowOffsetY() const;

		// Original function: FUN_00478d5e
		int GetDisplayDepth() const;

		// Original function: FUN_00478d6f
		bool IsFullscreen() const;

		// Original function: FUN_00478efa
		bool CanDisplayModeBeActivated(bool fullscreen, std::uint32_t width, std::uint32_t height, std::uint32_t depth) const;
		bool CheckFullscreenDisplayMode(std::uint32_t width, std::uint32_t height, std::uint32_t depth) const;

		std::uint32_t GetDesktopDepth() const;

		const SDisplayModeData& GetDisplayModeData() const
		{

			return mDisplayModeData;
		}

		void BitmapToScreen(NXBasics::CBitmap* bitmap, std::int32_t x, std::int32_t y);

		// Original function: FUN_004790cd
		explicit CApplication(const SApplicationControl& applicationControl);
		CApplication(const CApplication&) = delete;
		CApplication& operator=(const CApplication&) = delete;

		// Original function: FUN_00479169
		~CApplication();

		// Original function: FUN_004791a6
		bool StartUp();

		// Original function: FUN_0047929c
		void ShutDown();

		// Original function: FUN_00479a54
		void UpdateDisplay();

#ifdef _WIN32
		// Original function: FUN_00479a61
		LRESULT HandleWindowMessage(HWND windowHandle, UINT message, WPARAM wParam, LPARAM lParam);

		HINSTANCE GetInstance() const
		{

			return instance;
		}
#endif

		// Original function: FUN_004799d8
		bool DoMessages();

		// Original data: 00554d74.
		inline static CApplication* sTheObjectPtr = nullptr;

	  private:
		// Original function: FUN_00478d8a
		static SDisplayMode QueryDesktopMode();
		void CollectDisplayModes();
		void AddDisplayMode(std::uint32_t width, std::uint32_t height);

		bool InitializePlatform();
		void ShutdownPlatform();
		void ResetPlatformInput();
		void RequestClose();

		// Original function: FUN_00478ddf
		void l_GetFullscreenDisplayModes();

		bool mOwnsSystemManager = false; // +0x48
		bool mPlatformReady = false;     // +0x49
		std::byte mPadding4A[2]{ };      // +0x4A
		CWindow* mWindow = nullptr;      // +0x4C
#ifdef _WIN32
		UINT mMouseWheelMessage = 0; // +0x50
		DWORD mDirectXVersion = 0;   // +0x54
		DWORD mDirectXPlatform = 0;  // +0x58
#else
		NRemaster::Platform::CSDLKeyboard mKeyboard;
#endif
		SDisplayModeData mDisplayModeData{ }; // +0x5C
	};

#ifdef _WIN32
	static_assert(sizeof(CApplication) == (sizeof(void*) == 8 ? 1104 : 1068), "Unexpected native application layout");
#endif
}