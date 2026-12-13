#include "XMMouseManager.h"
#include "X2DApplication.h"
#include "X2DDisplay.h"
#include "XCrtFileAccess.h"
#include "XNumericConstants.h"

namespace NXSysMouseManager
{
	namespace
	{
		struct SRawMouseState
		{
			bool registered = false;
			std::uint32_t deltaX = 0;
			std::uint32_t deltaY = 0;
			bool absolutePositionValid = false;
			HANDLE absoluteDevice = nullptr;
			POINT absolutePosition{ };
			bool cursorPositionValid = false;
			POINT cursorPosition{ };
		};

		SRawMouseState gRawMouse;

		bool HasMouseFocus()
		{
			const auto* application = NXSys2DApp::CApplication::sTheObjectPtr;

			return application != nullptr && application->IsMouseCaptureAllowed() && !IsIconic(application->GetWindowHandle()) && GetForegroundWindow() == application->GetWindowHandle();
		}
	}

	bool CMouseManager::MayConstrainCursor() const
	{
		// A paused debugger cannot release a cursor clip.

		return HasMouseFocus() && !IsDebuggerPresent();
	}

	void CMouseManager::ClearRawMovement()
	{
		gRawMouse.deltaX = gRawMouse.deltaY = 0;
		gRawMouse.absolutePositionValid = false;
		gRawMouse.cursorPositionValid = false;
		sPendingButtonTime.reset();
	}

	void CMouseManager::InitializeInput()
	{
		gRawMouse = { };
		const RAWINPUTDEVICE device{ 1, 0x02, 0, NXSys2DApp::CApplication::sTheObjectPtr->GetWindowHandle() };
		// Foreground delivery only; keep ordinary button and wheel messages enabled.
		gRawMouse.registered = RegisterRawInputDevices(&device, 1, sizeof(device)) != FALSE;

		if (!gRawMouse.registered)
			OutputDebugStringA("OpenVikings: raw mouse registration failed; using cursor-position fallback.\n");
	}

	void CMouseManager::ShutdownInput()
	{
		if (gRawMouse.registered)
		{
			const RAWINPUTDEVICE device{ 1, 0x02, RIDEV_REMOVE, nullptr };
			RegisterRawInputDevices(&device, 1, sizeof(device));
		}

		gRawMouse = { };

		ClipCursor(nullptr);
	}

	void CMouseManager::SetInputActive(bool active)
	{
		ClearRawMovement();

		if (!active)
		{
			ClipCursor(nullptr);
			mCursorLocked = false;
		}
	}

	void CMouseManager::Callback_FullscreenToggled(bool)
	{
		UpdateCursorCapture();
	}

	// Original function: FUN_00479357
	void CMouseManager::UpdateMouseState()
	{
		if (HasMouseFocus())
		{
			l_UpdateMouseState();
			l_UpdateMouseButtonState();

			return;
		}

		ClearRawMovement();
		ClipCursor(nullptr);
		mCursorLocked = false;
		mAccumulatedDeltaX = mAccumulatedDeltaY = mAccumulatedWheelDelta = 0;
		l_SetState_Total(false, false, false, mMouseX, mMouseY, 0, 0, 0);
	}

	void CMouseManager::HandleRawMouseInput(HRAWINPUT input)
	{
		if (!gRawMouse.registered || !HasMouseFocus())
			return;

		RAWINPUT raw{ };
		UINT bytes = sizeof(raw);
		const UINT read = GetRawInputData(input, RID_INPUT, &raw, &bytes, sizeof(RAWINPUTHEADER));

		if (read == static_cast<UINT>(-1) || read < sizeof(RAWINPUTHEADER) + sizeof(RAWMOUSE) || raw.header.dwType != RIM_TYPEMOUSE)
			return;

		// Do not replay old scroll movement when continuing from a debugger pause.

		if (IsDebuggerPresent() && GetTickCount() - static_cast<DWORD>(GetMessageTime()) > 250u)
		{
			ClearRawMovement();

			return;
		}

		const bool stopped = IsPositionOverridden();
		const auto& mouse = raw.data.mouse;
		LONG deltaX = mouse.lLastX, deltaY = mouse.lLastY;

		if ((mouse.usFlags & MOUSE_MOVE_ABSOLUTE) != 0)
		{
			// Remote/absolute devices report normalized desktop coordinates.
			const bool virtualDesktop = (mouse.usFlags & MOUSE_VIRTUAL_DESKTOP) != 0;
			const int width = GetSystemMetrics(virtualDesktop ? SM_CXVIRTUALSCREEN : SM_CXSCREEN);
			const int height = GetSystemMetrics(virtualDesktop ? SM_CYVIRTUALSCREEN : SM_CYSCREEN);
			const int originX = virtualDesktop ? GetSystemMetrics(SM_XVIRTUALSCREEN) : 0;
			const int originY = virtualDesktop ? GetSystemMetrics(SM_YVIRTUALSCREEN) : 0;
			const POINT position{ originX + static_cast<LONG>(static_cast<std::int64_t>(mouse.lLastX) * width / 65535), originY + static_cast<LONG>(static_cast<std::int64_t>(mouse.lLastY) * height / 65535) };
			deltaX = deltaY = 0;

			if (gRawMouse.absolutePositionValid && gRawMouse.absoluteDevice == raw.header.hDevice)
			{
				deltaX = position.x - gRawMouse.absolutePosition.x;
				deltaY = position.y - gRawMouse.absolutePosition.y;
			}

			gRawMouse.absolutePosition = position;
			gRawMouse.absoluteDevice = raw.header.hDevice;
			gRawMouse.absolutePositionValid = true;
		}
		else
		{
			gRawMouse.absolutePositionValid = false;
		}

		if (stopped)
		{
			gRawMouse.deltaX += static_cast<std::uint32_t>(deltaX);
			gRawMouse.deltaY += static_cast<std::uint32_t>(deltaY);
		}
	}

	// Original function: FUN_0047938d
	void CMouseManager::UpdateMouseWheelState(int wheelDelta)
	{
		l_SetState_Wheel(wheelDelta);
		l_UpdateMouseButtonState();
	}

	// Original function: FUN_004793a4
	void CMouseManager::UpdateMouseButtonState(bool leftButton, bool middleButton, bool rightButton)
	{
		// This adapter is called only while dispatching legacy mouse messages.
		// Queue latency must not change the native 400 ms double-click interval.
		l_SetState_Total(leftButton, middleButton, rightButton, mMouseX, mMouseY, 0, 0, 0, static_cast<std::uint32_t>(GetMessageTime()));
	}

	// Original function: FUN_004793c2
	void CMouseManager::l_UpdateMouseState()
	{
		mPointerInWindow = false;
		POINT cursorPosition{ };

		if (!GetCursorPos(&cursorPosition))
		{
			return;
		}

		NXSys2DApp::CApplication* application = NXSys2DApp::CApplication::sTheObjectPtr;

		if (application == nullptr)
		{
			return;
		}

		const auto* display = application->GetDisplay();

		if (display == nullptr)
		{

			return;
		}

		const int fallbackDeltaX = gRawMouse.cursorPositionValid ? cursorPosition.x - gRawMouse.cursorPosition.x : 0;
		const int fallbackDeltaY = gRawMouse.cursorPositionValid ? cursorPosition.y - gRawMouse.cursorPosition.y : 0;

		const bool stopped = IsPositionOverridden();

		if (stopped)
		{
			const int deltaX = gRawMouse.registered ? NXBasics::Runtime_TimeSigned32(gRawMouse.deltaX) : fallbackDeltaX;
			const int deltaY = gRawMouse.registered ? NXBasics::Runtime_TimeSigned32(gRawMouse.deltaY) : fallbackDeltaY;
			l_SetState_Total(mLeftButton, mMiddleButton, mRightButton, mMouseX, mMouseY, deltaX, deltaY, 0);
			UpdateCursorCapture();
			mCursorLocked = MayConstrainCursor() && !gRawMouse.absolutePositionValid;
		}
		else
		{
			POINT client = cursorPosition;

			if (::ScreenToClient(application->GetWindowHandle(), &client))
			{
				RECT bounds{ };
				mPointerInWindow = GetClientRect(application->GetWindowHandle(), &bounds) && PtInRect(&bounds, client);
				const auto point = display->ClientToGame({ static_cast<int>(client.x), static_cast<int>(client.y) });
				l_SetState_Position(point.x, point.y);
			}

			UpdateCursorCapture();
			mCursorLocked = false;
		}

		gRawMouse.deltaX = 0;
		gRawMouse.deltaY = 0;
		// Use the post-warp position as the cursor fallback baseline.
		gRawMouse.cursorPositionValid = GetCursorPos(&gRawMouse.cursorPosition) != FALSE;
	}

	// Original function: FUN_004794eb
	void CMouseManager::l_UpdateMouseButtonState()
	{
		const bool leftButton = (GetKeyState(VK_LBUTTON) & NXBasics::BitMask::Bit15Signed) != 0;
		const bool middleButton = (GetKeyState(VK_MBUTTON) & NXBasics::BitMask::Bit15Signed) != 0;
		const bool rightButton = (GetKeyState(VK_RBUTTON) & NXBasics::BitMask::Bit15Signed) != 0;

		l_SetState_Total(leftButton, middleButton, rightButton, mMouseX, mMouseY, 0, 0, 0);
	}

	// Original function: FUN_0047956d
	void CMouseManager::UpdateCursorCapture()
	{
		NXSys2DApp::CApplication* application = NXSys2DApp::CApplication::sTheObjectPtr;

		const auto* display = application != nullptr ? application->GetDisplay() : nullptr;

		if (!MayConstrainCursor() || display == nullptr)
		{
			ClipCursor(nullptr);
			return;
		}

		const auto window = application->GetWindowHandle();

		if (IsPositionOverridden() && !gRawMouse.absolutePositionValid)
		{
			const auto point = display->GameToClient({ mMouseX, mMouseY });
			POINT cursor{ point.x, point.y };

			if (::ClientToScreen(window, &cursor))
			{
				SetCursorPos(cursor.x, cursor.y);
				const RECT locked{ cursor.x, cursor.y, cursor.x + 1, cursor.y + 1 };
				ClipCursor(&locked);
				return;
			}
		}
		else
		{
			const auto bounds = GetCaptureBounds(*display);
			POINT origin{ bounds.x, bounds.y };

			if (bounds.width > 0 && bounds.height > 0 && ::ClientToScreen(window, &origin))
			{
				const RECT clipped{ origin.x, origin.y, origin.x + bounds.width, origin.y + bounds.height };
				ClipCursor(&clipped);

				return;
			}
		}

		ClipCursor(nullptr);
	}
}