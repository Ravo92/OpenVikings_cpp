#include "XMMouseManager.h"
#include "X2DApplication.h"
#include "X2DDisplay.h"
#include "XBasicTypes.h"
#include "XSystemMouseCursor.h"
#include "platform/Clock.h"

#include <cstdlib>
#include <utility>

namespace NXSysMouseManager
{
	namespace
	{
		// Remaster input state belongs to the singleton, outside the original mouse layout.
		struct SMenuLoadingClicks
		{
			std::optional<std::uint32_t> discardThrough;
			bool ignoreLeftRelease;
			bool ignoreMiddleRelease;
			bool ignoreRightRelease;
		};

		SMenuLoadingClicks menuLoadingClicks{ };
	}

	NXBasics::SRectangle CMouseManager::GetCaptureBounds(const NXSys2DApp::CDisplay& display) const
	{
		if (!mMouseAreaEnabled && !display.IsFullscreen())
			return { 0, 0, 0, 0 };

		const auto view = display.GetPresentationViewport();
		const NXBasics::SRectangle frame(view.x, view.y, view.width, view.height);

		if (!mMouseAreaEnabled)
			return frame;

		const auto first = display.GameToClient({ mMouseAreaX, mMouseAreaY });
		const auto last = display.GameToClient({ mMouseAreaX + mMouseAreaWidth, mMouseAreaY + mMouseAreaHeight });
		NXBasics::SRectangle bounds(first.x, first.y, last.x - first.x, last.y - first.y);
		bounds.CutInside(frame);

		return bounds;
	}

	// Original function: FUN_00403014.
	bool CMouseManager::IsAnyButtonDown() const
	{

		return mLeftButton || mMiddleButton || mRightButton;
	}

	bool CMouseManager::GetHoverPosition(NXBasics::SPoint& point) const
	{
		const auto* app = NXSys2DApp::CApplication::sTheObjectPtr;

		if (!mPointerInWindow || !app || !app->IsMouseCaptureAllowed() || IsPositionOverridden())
			return false;

		point = { mMouseX, mMouseY };

		return true;
	}

	// Original function: FUN_004792ec
	CMouseManager::CMouseManager()
	{
		// The desktop copies only the two fixed-width coordinates at offset zero.
		static_assert(offsetof(CMouseManager, mMouseX) == 0);
		static_assert(offsetof(CMouseManager, mMouseY) == 4);
		static_assert(offsetof(CMouseManager, mLastStateChangeTime) == 0x24);
		static_assert(offsetof(CMouseManager, mPositionCallback) == (sizeof(void*) == 8 ? 0x50 : 0x4C));
		static_assert(offsetof(CMouseManager, mHideSystemMouseCursorWhenFullscreen) == (sizeof(void*) == 8 ? 0x58 : 0x50));
		sTheObjectPtr = this;
		menuLoadingClicks = { };
		sPendingButtonTime.reset();
		sInputMessageTime = 0;
		InitializeInput();
		ResetMouseState();
	}

	// Original function: FUN_00479323
	CMouseManager::~CMouseManager()
	{
		ShutdownInput();
		NXSysMisc::XWS_SystemMouseCursor_SetNormal();
		NXSysMisc::XWS_SystemMouseCursor_Show();

		sTheObjectPtr = nullptr;
	}

	// Original function: FUN_0047953d
	void CMouseManager::ResetMouseState()
	{
		UpdateCursorCapture();

		NXSys2DApp::CApplication* application = NXSys2DApp::CApplication::sTheObjectPtr;

		if (MayConstrainCursor() && application->IsFullscreen() && mHideSystemMouseCursorWhenFullscreen)
		{
			NXSysMisc::XWS_SystemMouseCursor_Hide();
		}
		else
		{
			NXSysMisc::XWS_SystemMouseCursor_Show();
		}

		NXSysMisc::XWS_SystemMouseCursor_Reset();
	}

	// Original function: FUN_0047969a
	void CMouseManager::Callback_WindowActivationChanged(bool active)
	{
		sPendingButtonTime.reset();
		SetInputActive(active);

		if (!active)
		{
			mPointerInWindow = false;
			mAccumulatedDeltaX = mAccumulatedDeltaY = mAccumulatedWheelDelta = 0;
			mPreviousLeftButtonClickTime = 0;
			mLeftButtonPressed = mMiddleButtonPressed = mRightButtonPressed = mLeftButtonDoubleClicked = false;
			l_SetState_Total(false, false, false, mMouseX, mMouseY, 0, 0, 0);
			NXSysMisc::XWS_SystemMouseCursor_Show();

			return;
		}

		ResetMouseState();
	}

	// Original function: FUN_004796b7
	void CMouseManager::l_SetState_Position(int mouseX, int mouseY)
	{
		l_SetState_Total(mLeftButton, mMiddleButton, mRightButton, mouseX, mouseY, mouseX - mMouseX, mouseY - mMouseY, 0);
	}

	// Original function: FUN_004796ea
	void CMouseManager::l_SetState_Wheel(int wheelDelta)
	{
		l_SetState_Total(mLeftButton, mMiddleButton, mRightButton, mMouseX, mMouseY, 0, 0, wheelDelta);
	}

	void CMouseManager::DiscardMenuLoadingClicks()
	{
		// Both message pumps can still have multiple button transitions queued at first presentation.
		menuLoadingClicks = { NRemaster::Platform::Milliseconds(), mLeftButton, mMiddleButton, mRightButton };
		mPreviousLeftButtonClickTime = 0;
		sPendingButtonTime.reset();
	}

	// Original function: FUN_00479711
	void CMouseManager::l_SetState_Total(bool leftButton, bool middleButton, bool rightButton, int mouseX, int mouseY, int deltaX, int deltaY, int wheelDelta, std::optional<std::uint32_t> buttonTime)
	{
		bool discard = false;

		// Win32 also supplies a timestamp on mouse moves. Only a button transition ends the filter.

		if (menuLoadingClicks.discardThrough && buttonTime && (leftButton != mLeftButton || middleButton != mMiddleButton || rightButton != mRightButton))
		{
			// Compare queued event times across the 32-bit tick rollover.
			discard = *menuLoadingClicks.discardThrough - *buttonTime < 0x80000000u;

			if (!discard)
				menuLoadingClicks.discardThrough.reset();
		}

		if (buttonTime && !discard)
			sPendingButtonTime = buttonTime;

		mAccumulatedDeltaX += deltaX;
		mAccumulatedDeltaY += deltaY;
		mAccumulatedWheelDelta += wheelDelta;

		const bool newLeftButtonPress = leftButton && !mLeftButton && !discard;

		const auto updateButton = [this, discard](bool down, bool& held, bool& pressed, bool& released, bool& ignoreRelease)
		{
			if (held == down)
			{

				return;
			}

			held = down;

			// Keep polling in sync and consume the matching release even if it arrives after loading.

			if (discard || ignoreRelease)
			{
				ignoreRelease = down;

				return;
			}

			// A press and release can both arrive before the next desktop update.

			if (down)
			{
				pressed = true;
			}
			else
			{
				released = true;
			}

			mStateChanged = true;
			mLastStateChangeTime = NRemaster::Platform::Milliseconds();
		};
		updateButton(leftButton, mLeftButton, mLeftButtonPressed, mLeftButtonReleased, menuLoadingClicks.ignoreLeftRelease);
		updateButton(middleButton, mMiddleButton, mMiddleButtonPressed, mMiddleButtonReleased, menuLoadingClicks.ignoreMiddleRelease);
		updateButton(rightButton, mRightButton, mRightButtonPressed, mRightButtonReleased, menuLoadingClicks.ignoreRightRelease);

		if (IsPositionOverridden())
		{
			if (deltaX != 0 || deltaY != 0)
			{
				mPositionChanged = true;
				mStateChanged = true;
				mLastStateChangeTime = NRemaster::Platform::Milliseconds();
			}
		}
		else if (mMouseX != mouseX || mMouseY != mouseY)
		{
			mPositionChanged = true;
			mMouseX = mouseX;
			mMouseY = mouseY;

			if (mMouseAreaEnabled)
			{
				NXBasics::SPoint position{ mMouseX, mMouseY };
				const NXBasics::SRectangle rectangle(mMouseAreaX, mMouseAreaY, mMouseAreaWidth, mMouseAreaHeight);
				position.PlaceInside(rectangle);
				mMouseX = position.x;
				mMouseY = position.y;
			}

			mStateChanged = true;
			mLastStateChangeTime = NRemaster::Platform::Milliseconds();
		}

		if (mPositionChanged && mPreviousLeftButtonClickTime != 0)
		{
			if (std::abs(mPreviousLeftButtonClickX - mMouseX) > 4 || std::abs(mPreviousLeftButtonClickY - mMouseY) > 4)
			{
				mPreviousLeftButtonClickTime = 0;
			}
		}

		if (newLeftButtonPress)
		{
			const std::uint32_t currentTime = buttonTime ? *buttonTime : NRemaster::Platform::Milliseconds();

			if (mPreviousLeftButtonClickTime != 0 && currentTime - mPreviousLeftButtonClickTime < 400)
			{
				mPreviousLeftButtonClickTime = 0;
				mLeftButtonDoubleClicked = true;
				mStateChanged = true;
				mLastStateChangeTime = NRemaster::Platform::Milliseconds();
			}
			else
			{
				mPreviousLeftButtonClickTime = currentTime;
				mPreviousLeftButtonClickX = mMouseX;
				mPreviousLeftButtonClickY = mMouseY;
			}
		}

		if (wheelDelta != 0)
		{
			mStateChanged = true;
			mLastStateChangeTime = NRemaster::Platform::Milliseconds();
		}
	}

	// Original function: FUN_00479880
	void CMouseManager::GetNewMouseMessage(SMouseMessage& mouseMessage)
	{
		mouseMessage = { };

		if (!mStateChanged)
		{

			return;
		}

		mStateChanged = false;
		sInputMessageTime = sPendingButtonTime ? *sPendingButtonTime : NRemaster::Platform::Milliseconds();
		sPendingButtonTime.reset();

		mouseMessage.mouseX = mMouseX;
		mouseMessage.mouseY = mMouseY;
		mouseMessage.deltaX = mAccumulatedDeltaX;
		mouseMessage.deltaY = mAccumulatedDeltaY;
		mouseMessage.wheelDelta = mAccumulatedWheelDelta;

		mAccumulatedDeltaX = 0;
		mAccumulatedDeltaY = 0;
		mAccumulatedWheelDelta = 0;

		const auto consume = [&mouseMessage](bool& pending, EMouseMessageFlags flag)
		{
			if (std::exchange(pending, false))
				mouseMessage.flags |= static_cast<std::uint32_t>(flag);
		};
		consume(mLeftButtonReleased, EMouseMessageFlags::LeftButtonReleased);
		consume(mLeftButtonPressed, EMouseMessageFlags::LeftButtonPressed);
		consume(mMiddleButtonReleased, EMouseMessageFlags::MiddleButtonReleased);
		consume(mMiddleButtonPressed, EMouseMessageFlags::MiddleButtonPressed);
		consume(mRightButtonReleased, EMouseMessageFlags::RightButtonReleased);
		consume(mRightButtonPressed, EMouseMessageFlags::RightButtonPressed);
		consume(mLeftButtonDoubleClicked, EMouseMessageFlags::LeftButtonDoubleClicked);
		consume(mPositionChanged, EMouseMessageFlags::PositionChanged);

		if (mouseMessage.wheelDelta != 0)
		{
			mouseMessage.flags |= static_cast<std::uint32_t>(EMouseMessageFlags::WheelChanged);
		}
	}

	std::uint32_t CMouseManager::GetInputMessageTime() const
	{

		return sInputMessageTime;
	}

	// Original function: FUN_00479923
	void CMouseManager::SetHideSystemMouseCursorWhenFullscreenState(bool hideSystemMouseCursor)
	{
		mHideSystemMouseCursorWhenFullscreen = hideSystemMouseCursor;

		if (hideSystemMouseCursor)
		{
			NXSysMisc::XWS_SystemMouseCursor_Hide();
		}
		else
		{
			NXSysMisc::XWS_SystemMouseCursor_Show();
		}
	}
}