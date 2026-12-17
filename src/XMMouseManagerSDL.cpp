#include "XMMouseManager.h"
#include "X2DApplication.h"
#include "X2DDisplay.h"
#include "platform/Clock.h"

#include <SDL3/SDL.h>

namespace NXSysMouseManager
{
	namespace
	{
		struct SMouseInput
		{
			bool active = true;
			std::uint32_t clockOrigin = 0;
			float deltaX = 0, deltaY = 0, wheel = 0;
		};

		SMouseInput input;
	}

	bool CMouseManager::MayConstrainCursor() const
	{
		const auto* app = NXSys2DApp::CApplication::sTheObjectPtr;

		return input.active && app && app->IsMouseCaptureAllowed();
	}

	void CMouseManager::InitializeInput()
	{
		input = { };
		// Align queued SDL timestamps with the engine clock once at startup.
		input.clockOrigin = NRemaster::Platform::Milliseconds() - static_cast<std::uint32_t>(SDL_GetTicks());
	}

	void CMouseManager::ShutdownInput()
	{
		SetInputActive(false);
	}

	void CMouseManager::SetInputActive(bool active)
	{
		input.active = active;
		input.deltaX = input.deltaY = input.wheel = 0;

		if (!active)
			UpdateCursorCapture();
	}

	void CMouseManager::Callback_FullscreenToggled(bool)
	{
		ResetMouseState();
	}

	// SDL dispatch owns the input stream. Polling the final button state here
	// would apply queued transitions before their coordinates and timestamps.
	void CMouseManager::UpdateMouseState()
	{
		UpdateCursorCapture();
	}

	void CMouseManager::HandleMouseEvent(const SDL_Event& event)
	{
		if (!input.active)
		{

			return;
		}

		const auto* app = NXSys2DApp::CApplication::sTheObjectPtr;
		const auto* display = app ? app->GetDisplay() : nullptr;
		const auto position = [&](float x, float y)
		{
			int width, height;
			mPointerInWindow = app && SDL_GetWindowSize(app->GetWindowHandle(), &width, &height) && x >= 0 && y >= 0 && x < width && y < height;
			NXBasics::SPoint point{ static_cast<int>(x), static_cast<int>(y) };

			if (display)
				point = display->ClientToGame(point);

			l_SetState_Position(point.x, point.y);
		};
		const bool relative = IsPositionOverridden();

		switch (event.type)
		{
			case SDL_EVENT_WINDOW_MOUSE_LEAVE:
				mPointerInWindow = false;
				break;
			case SDL_EVENT_MOUSE_MOTION:
				if (relative)
				{
					input.deltaX += event.motion.xrel;
					input.deltaY += event.motion.yrel;
					const auto dx = static_cast<int>(input.deltaX);
					const auto dy = static_cast<int>(input.deltaY);
					input.deltaX -= dx;
					input.deltaY -= dy;
					l_SetState_Total(mLeftButton, mMiddleButton, mRightButton, mMouseX, mMouseY, dx, dy, 0);
				}
				else
				{
					position(event.motion.x, event.motion.y);
				}

				break;
			case SDL_EVENT_MOUSE_BUTTON_DOWN:
			case SDL_EVENT_MOUSE_BUTTON_UP:
			{
				if (!relative)
					position(event.button.x, event.button.y);

				const auto button = event.button.button;
				const bool down = event.type == SDL_EVENT_MOUSE_BUTTON_DOWN;
				const auto ticks = event.button.timestamp ? SDL_NS_TO_MS(event.button.timestamp) : SDL_GetTicks();
				l_SetState_Total(button == SDL_BUTTON_LEFT ? down : mLeftButton, button == SDL_BUTTON_MIDDLE ? down : mMiddleButton, button == SDL_BUTTON_RIGHT ? down : mRightButton, mMouseX, mMouseY, 0, 0, 0, input.clockOrigin + static_cast<std::uint32_t>(ticks));
				break;
			}
			case SDL_EVENT_MOUSE_WHEEL:
			{
				// Preserve sub-detent motion from high-resolution wheels and trackpads.
				const float scale = event.wheel.direction == SDL_MOUSEWHEEL_FLIPPED ? -120.f : 120.f;
				input.wheel += event.wheel.y * scale;
				const auto delta = static_cast<int>(input.wheel);
				input.wheel -= delta;
				UpdateMouseWheelState(delta);
				break;
			}
		}
	}

	void CMouseManager::UpdateMouseWheelState(int wheelDelta)
	{
		l_SetState_Wheel(wheelDelta);
	}

	void CMouseManager::UpdateMouseButtonState(bool leftButton, bool middleButton, bool rightButton)
	{
		l_SetState_Total(leftButton, middleButton, rightButton, mMouseX, mMouseY, 0, 0, 0, NRemaster::Platform::Milliseconds());
	}

	void CMouseManager::UpdateCursorCapture()
	{
		const auto* app = NXSys2DApp::CApplication::sTheObjectPtr;
		auto* window = app ? app->GetWindowHandle() : nullptr;

		if (!window)
		{

			return;
		}

		const auto* display = app->GetDisplay();
		const bool focused = MayConstrainCursor() && display;
		const bool relative = focused && IsPositionOverridden();

		if (relative != mCursorLocked)
		{
			input.deltaX = input.deltaY = 0;

			if (SDL_SetWindowRelativeMouseMode(window, relative))
			{
				mCursorLocked = relative;

				if (!relative && focused)
				{
					const auto point = display->GameToClient({ mMouseX, mMouseY });
					SDL_WarpMouseInWindow(window, point.x, point.y);
				}
			}
		}

		SDL_Rect area{ };

		if (focused)
		{
			const auto bounds = GetCaptureBounds(*display);
			area = { bounds.x, bounds.y, bounds.width, bounds.height };
		}

		const auto* previous = SDL_GetWindowMouseRect(window);

		if (SDL_RectEmpty(&area))
		{
			if (previous)
				SDL_SetWindowMouseRect(window, nullptr);
		}
		else if (!previous || !SDL_RectsEqual(previous, &area))
		{
			SDL_SetWindowMouseRect(window, &area);
		}
	}
}