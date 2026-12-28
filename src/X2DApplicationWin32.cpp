#include "X2DApplication.h"
#include "RendererFrameProfile.h"
#include "XMKeyManager.h"
#include "XMMouseManager.h"
#include "XMMessageDialogs.h"
#include "XNumericConstants.h"
#include "XSystemManager.h"

#include <Windows.h>

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <cwchar>

namespace NXSys2DApp
{
	namespace
	{
		wchar_t pendingHighSurrogate = 0;
		bool composingText = false;

		NXSysKeyManager::CKeyManager* KeysForEvent()
		{
			auto* keys = NXSysKeyManager::CKeyManager::sTheObjectPtr;

			if (keys)
			{
				keys->SetModifiers((::GetAsyncKeyState(VK_SHIFT) & NXBasics::BitMask::Bit15Signed) != 0, (::GetAsyncKeyState(VK_CONTROL) & NXBasics::BitMask::Bit15Signed) != 0);
			}

			return keys;
		}
	}

	bool CApplication::IsVirtualKeyPressed(std::uint32_t key) const
	{

		return IsApplicationActive() && (::GetKeyState(static_cast<int>(key)) & NXBasics::BitMask::Bit15Signed) != 0;
	}

	// Original function: FUN_004db3a5. Convert only complete characters that fit.
	bool CApplication::CopyClipboardText(char* destination, std::size_t capacity)
	{
		if (!destination || capacity == 0)
			return false;

		destination[0] = 0;

		if (!::OpenClipboard(nullptr))
			return false;

		const HANDLE handle = ::GetClipboardData(CF_UNICODETEXT);
		const auto units = handle ? ::GlobalSize(handle) / sizeof(wchar_t) : 0;
		const auto* text = units ? static_cast<const wchar_t*>(::GlobalLock(handle)) : nullptr;

		if (text)
		{
			// A malformed clipboard block may lack its required terminator.
			const auto* end = std::wmemchr(text, 0, units);
			std::size_t written = 0;

			while (end && text != end && written < capacity - 1)
			{
				const int count = IS_HIGH_SURROGATE(*text) && end - text >= 2 ? 2 : 1;
				char bytes[4];
				const int size = ::WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, text, count, bytes, sizeof(bytes), nullptr, nullptr);

				if (!size || static_cast<std::size_t>(size) > capacity - 1 - written)
					break;

				std::memcpy(destination + written, bytes, size);
				written += size;
				text += count;
			}

			destination[written] = 0;
			::GlobalUnlock(handle);
		}

		::CloseClipboard();

		return destination[0] != 0;
	}

	bool CApplication::InitializePlatform()
	{
		static_assert(offsetof(SApplicationControl, screenWidth) == (sizeof(void*) == 8 ? 0x20 : 0x14));
		static_assert(offsetof(SApplicationControl, fullscreenToggle) == (sizeof(void*) == 8 ? 0x44 : 0x38));
		static_assert(offsetof(SApplicationControl, fullscreenToggledCallback) == (sizeof(void*) == 8 ? 0x48 : 0x3C));
		static_assert(offsetof(SApplicationControl, windowMessageCallback) == (sizeof(void*) == 8 ? 0x58 : 0x44));
		static_assert(offsetof(CApplication, mWindow) == (sizeof(void*) == 8 ? 0x68 : 0x4C));
		static_assert(offsetof(CApplication, mMouseWheelMessage) == (sizeof(void*) == 8 ? 0x70 : 0x50));
		static_assert(offsetof(CApplication, mDisplayModeData) == (sizeof(void*) == 8 ? 0x7C : 0x5C));

		NXBasics::CXBSystemManager::sFatalErrorFunctionPtr = NXSysMisc::XWS_AbortBox;
		NXBasics::CXBSystemManager::sWarningErrorFunctionPtr = NXSysMisc::XWS_WarningBox;
		NXBasics::CXBSystemManager::sAssertFunctionPtr = NXSysMisc::XWS_AssertBox;

		mMouseWheelMessage = RegisterWindowMessageA("MSWHEEL_ROLLMSG");

		return true;
	}

	void CApplication::ShutdownPlatform()
	{
		NXBasics::CXBSystemManager::sWarningErrorFunctionPtr = nullptr;
		NXBasics::CXBSystemManager::sFatalErrorFunctionPtr = nullptr;
		NXBasics::CXBSystemManager::sAssertFunctionPtr = nullptr;
	}

	void CApplication::ResetPlatformInput()
	{
		pendingHighSurrogate = 0;
		composingText = false;
	}

	void CApplication::RequestClose()
	{
		PostMessageA(GetWindowHandle(), WM_CLOSE, 0, 0);
	}

	SDisplayMode CApplication::QueryDesktopMode()
	{
		HDC context = GetDC(nullptr);

		if (!context)
			return { };

		const SDisplayMode mode{
			static_cast<std::uint32_t>(GetDeviceCaps(context, HORZRES)),
			static_cast<std::uint32_t>(GetDeviceCaps(context, VERTRES)),
			static_cast<std::uint32_t>(GetDeviceCaps(context, BITSPIXEL))
		};
		ReleaseDC(nullptr, context);

		return mode;
	}

	void CApplication::CollectDisplayModes()
	{
		DEVMODEW mode{ };
		mode.dmSize = sizeof(mode);

		for (DWORD index = 0; EnumDisplaySettingsW(nullptr, index, &mode); ++index)
		{
			AddDisplayMode(mode.dmPelsWidth, mode.dmPelsHeight);
		}
	}

	// Original function: FUN_004799d8
	bool CApplication::DoMessages()
	{
		NRemaster::Rendering::CFramePhaseScope messagesProfile(NRemaster::Rendering::EFramePhase::Messages);
		MSG message{ };

		// Keep queue order for raw movement, buttons and wheel, with room for high-rate mice.
		// The finite budget still guarantees that the game receives an update.

		for (std::uint32_t processedMessageCount = 0; processedMessageCount < 1024; ++processedMessageCount)
		{
			if (PeekMessageW(&message, nullptr, 0, 0, PM_NOREMOVE) == FALSE)
			{
				break;
			}

			if (GetMessageW(&message, nullptr, 0, 0) <= 0)
			{
				return false;
			}

			TranslateMessage(&message);
			DispatchMessageW(&message);

			// Deliver each button transition before another can overwrite the
			// aggregated GUI flags. A slow terrain redraw can queue both clicks.

			if (message.message == WM_LBUTTONDOWN || message.message == WM_LBUTTONUP || message.message == WM_MBUTTONDOWN || message.message == WM_MBUTTONUP || message.message == WM_RBUTTONDOWN || message.message == WM_RBUTTONUP)
				break;
		}

		// Update inactive input too, so stale presses and cursor constraints are cleared.

		if (auto* mouse = NXSysMouseManager::CMouseManager::sTheObjectPtr)
			mouse->UpdateMouseState();

		return true;
	}

	// Original function: FUN_00479a61
	LRESULT CApplication::HandleWindowMessage(HWND windowHandle, UINT message, WPARAM wParam, LPARAM lParam)
	{
		// Raw Input cleanup must run even when the application callback consumes other messages.

		if (message == WM_INPUT)
		{
			auto* mouseManager = NXSysMouseManager::CMouseManager::sTheObjectPtr;

			if (mouseManager != nullptr)
				mouseManager->HandleRawMouseInput(reinterpret_cast<HRAWINPUT>(lParam));

			return DefWindowProcW(windowHandle, message, wParam, lParam);
		}

		if (windowMessageCallback != nullptr)
		{
			if (windowMessageCallback(windowHandle, message, wParam, lParam) == 0)
			{
				return 0;
			}
		}

		switch (message)
		{
			case WM_IME_STARTCOMPOSITION:
				composingText = true;
				break;
			case WM_IME_ENDCOMPOSITION:
				composingText = false;
				break;
			case WM_KEYDOWN:
			case WM_KEYUP:
			{
				if (composingText || wParam == VK_PROCESSKEY)
					break;

				auto* keyManager = KeysForEvent();

				if (keyManager != nullptr)
				{
					keyManager->PushKey(static_cast<std::uint8_t>(wParam), 0, message == WM_KEYDOWN);
				}

				return 0;
			}

			case WM_KILLFOCUS:
				pendingHighSurrogate = 0;
				composingText = false;

				if (auto* keys = NXSysKeyManager::CKeyManager::sTheObjectPtr)
					keys->Init();

				break;

			case WM_UNICHAR:
				if (wParam == UNICODE_NOCHAR)
					return TRUE;

				pendingHighSurrogate = 0;

				if (auto* keys = KeysForEvent())
					keys->PushTextCharacter(static_cast<std::uint32_t>(wParam));

				return 0;

			case WM_CHAR:
			{
				auto* keyManager = KeysForEvent();

				if (keyManager != nullptr)
				{
					// DefWindowProc commits the system IME through WM_CHAR too.
					const auto character = static_cast<std::uint32_t>(wParam);

					if (character >= 0xD800 && character <= 0xDBFF)
					{
						pendingHighSurrogate = static_cast<wchar_t>(character);
						return 0;
					}

					if (character >= 0xDC00 && character <= 0xDFFF)
					{
						if (pendingHighSurrogate != 0)
							keyManager->PushTextCharacter(0x10000u + ((pendingHighSurrogate - 0xD800u) << 10) + character - 0xDC00u);
					}
					else
					{
						keyManager->PushTextCharacter(character);
					}

					pendingHighSurrogate = 0;
				}

				return 0;
			}

			case WM_SYSKEYDOWN:
			case WM_SYSKEYUP:
			{
				// Only F10 is intercepted by this branch.

				if (wParam != VK_F10)
				{
					break;
				}

				auto* keyManager = KeysForEvent();

				if (keyManager != nullptr)
				{
					keyManager->PushKey(static_cast<std::uint8_t>(VK_F10), 0, message == WM_SYSKEYDOWN);
				}

				return 0;
			}

			case WM_MOUSEMOVE:
			case WM_LBUTTONDOWN:
			case WM_LBUTTONUP:
			case WM_RBUTTONDOWN:
			case WM_RBUTTONUP:
			case WM_MBUTTONDOWN:
			case WM_MBUTTONUP:
			{
				auto* mouseManager = NXSysMouseManager::CMouseManager::sTheObjectPtr;

				if (mouseManager != nullptr)
				{
					const bool leftButton = (wParam & MK_LBUTTON) != 0;
					const bool middleButton = (wParam & MK_MBUTTON) != 0;
					const bool rightButton = (wParam & MK_RBUTTON) != 0;

					mouseManager->UpdateMouseButtonState(leftButton, middleButton, rightButton);
				}

				return 0;
			}

			case WM_SYSCOMMAND:
				// The original compares the complete value without masking.

				if (wParam == SC_SCREENSAVE || wParam == SC_MONITORPOWER)
				{
					return 0;
				}

				break;

			default:
				break;
		}

		// The registered legacy wheel message uses the low word.

		if (message == mMouseWheelMessage)
		{
			auto* mouseManager = NXSysMouseManager::CMouseManager::sTheObjectPtr;

			if (mouseManager != nullptr)
			{
				const int wheelDelta = static_cast<std::int16_t>(LOWORD(wParam));
				mouseManager->UpdateMouseWheelState(wheelDelta);
			}

			return 0;
		}

		// WM_MOUSEWHEEL uses the high word.

		if (message == WM_MOUSEWHEEL)
		{
			auto* mouseManager = NXSysMouseManager::CMouseManager::sTheObjectPtr;

			if (mouseManager != nullptr)
			{
				const int wheelDelta = static_cast<std::int16_t>(HIWORD(wParam));
				mouseManager->UpdateMouseWheelState(wheelDelta);
			}

			return 0;
		}

		if (mWindow != nullptr && GetWindowHandle() == windowHandle)
		{
			const LRESULT result = mWindow->HandleWindowMessage(windowHandle, message, wParam, lParam);

			// Only zero suppresses default processing.

			if (result == 0)
			{
				return 0;
			}
		}

		return DefWindowProcW(windowHandle, message, wParam, lParam);
	}
}