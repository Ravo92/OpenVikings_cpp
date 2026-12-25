#include "X2DApplication.h"
#include "X2DDisplay.h"
#include "XDiagnostics.h"
#include "XMKeyManager.h"
#include "XMMouseManager.h"
#include "XSystemManager.h"
#include "XUnicodeFont.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <iterator>
#include <new>

namespace NXSys2DApp
{
	// Original function: FUN_00478f4e.
	std::uint32_t CApplication::GetDesktopDepth() const
	{

		return mDisplayModeData.desktopDepth;
	}

	// Original function: FUN_00479052.
	void CApplication::BitmapToScreen(NXBasics::CBitmap* bitmap, std::int32_t x, std::int32_t y)
	{
		if (auto* display = GetDisplay())
			display->BitmapToScreen(bitmap, x, y);
	}

	// Original function: FUN_004790cd
	CApplication::CApplication(const SApplicationControl& applicationControl) : SApplicationControl(applicationControl)
	{
		sTheObjectPtr = this;

		if (!NXBasics::CXBSystemManager::sTheObjectPtr)
		{
			if (!new (std::nothrow) NXBasics::CXBSystemManager())
				return;

			mOwnsSystemManager = true;
		}

		mPlatformReady = InitializePlatform();

		if (!mPlatformReady)
		{

			return;
		}

		auto desktop = QueryDesktopMode();

		if (!desktop.width || !desktop.height)
			desktop = { 1024, 768, 32 };

		mDisplayModeData.desktopWidth = desktop.width;
		mDisplayModeData.desktopHeight = desktop.height;
		mDisplayModeData.desktopDepth = desktop.depth;
		l_GetFullscreenDisplayModes();
	}

	// Original function: FUN_00478c02
	bool CApplication::SetDisplayMode(std::int32_t width, std::int32_t height, std::uint32_t depth, bool skipDisplayModeValidation)
	{
		CDisplay* display = GetDisplay();

		if (display == nullptr)
		{
			return false;
		}

		if (!skipDisplayModeValidation && !CanDisplayModeBeActivated(IsFullscreen(), width, height, depth))
		{
			NXBasics::ReportWarning("Display mode unavailable (%d*%d-%u)", width, height, depth);
			return false;
		}

		if (!display->SetDisplayMode(width, height, static_cast<std::int32_t>(depth)))
		{
			NXBasics::ReportWarning("Could not set display mode (%d*%d-%u)", width, height, depth);
			RequestClose();
			return false;
		}

		if (auto* mouse = NXSysMouseManager::CMouseManager::sTheObjectPtr)
			mouse->ResetMouseState();

		return true;
	}

	// Original function: FUN_00478c98
	bool CApplication::ToggleFullscreen()
	{
		auto* display = GetDisplay();

		if (!display || !CanDisplayModeBeActivated(!display->IsFullscreen(), display->GetWidth(), display->GetHeight(), display->GetDepth()))
			return false;

		return display->ToggleFullscreen();
	}

	// Original function: FUN_00478ce0
	void CApplication::ReleaseCursorForDialog()
	{
		if (mWindow != nullptr)
		{
			mWindow->ReleaseCursorForDialog();
		}
	}

	// Original function: FUN_00478ced
	TWindowHandle CApplication::GetWindowHandle() const
	{

		return mWindow ? mWindow->GetWindowHandle() : nullptr;
	}

	// Original function: FUN_00478cfa
	bool CApplication::IsWindowActive() const
	{

		return mWindow && mWindow->IsWindowActive();
	}

	// Original function: FUN_00478d08
	bool CApplication::IsApplicationActive() const
	{

		return mWindow && mWindow->IsApplicationActive();
	}

	CDisplay* CApplication::GetDisplay() const
	{

		return mWindow != nullptr ? mWindow->GetDisplay() : nullptr;
	}

	int CApplication::GetDisplayWidth() const
	{
		const auto* display = GetDisplay();

		return display != nullptr ? display->GetWidth() : 0;
	}

	int CApplication::GetDisplayHeight() const
	{
		const auto* display = GetDisplay();

		return display != nullptr ? display->GetHeight() : 0;
	}

	int CApplication::GetDisplayDepth() const
	{
		const auto* display = GetDisplay();

		return display != nullptr ? display->GetDepth() : 0;
	}

	bool CApplication::IsFullscreen() const
	{
		const auto* display = GetDisplay();

		return display != nullptr && display->IsFullscreen();
	}

	int CApplication::GetWindowOffsetX() const
	{
		const auto* display = GetDisplay();

		return display != nullptr ? display->GetWindowOffsetX() : 0;
	}

	int CApplication::GetWindowOffsetY() const
	{
		const auto* display = GetDisplay();

		return display != nullptr ? display->GetWindowOffsetY() : 0;
	}

	void CApplication::AddDisplayMode(std::uint32_t width, std::uint32_t height)
	{
		if (!CDisplay::IsSupportedMode(width, height, 32))
			return;

		if (width < static_cast<std::uint32_t>(minimumScreenWidth) || width > static_cast<std::uint32_t>(maximumScreenWidth) ||
		    height < static_cast<std::uint32_t>(minimumScreenHeight) || height > static_cast<std::uint32_t>(maximumScreenHeight))
			return;

		auto& count = mDisplayModeData.fullscreenDisplayModeCount;
		auto& modes = mDisplayModeData.fullscreenDisplayModes;

		for (std::uint32_t index = 0; index < count; ++index)
		{
			if (modes[index].width == width && modes[index].height == height)
			{

				return;
			}
		}

		if (count < std::size(modes))
			modes[count++] = { width, height, 32 };
	}

	void CApplication::l_GetFullscreenDisplayModes()
	{
		mDisplayModeData.fullscreenDisplayModeCount = 0;
		AddDisplayMode(screenWidth, screenHeight);
		AddDisplayMode(mDisplayModeData.desktopWidth, mDisplayModeData.desktopHeight);

		// Internal render sizes remain usable even when the monitor omits them.

		for (const auto& mode : { SDisplayMode{ 640, 480, 0 }, SDisplayMode{ 800, 600, 0 }, SDisplayMode{ 1024, 768, 0 }, SDisplayMode{ 1280, 720, 0 }, SDisplayMode{ 1280, 1024, 0 }, SDisplayMode{ 1600, 900, 0 }, SDisplayMode{ 1600, 1200, 0 } })
		{
			AddDisplayMode(mode.width, mode.height);
		}

		CollectDisplayModes();

		const auto bySize = [](const SDisplayMode& left, const SDisplayMode& right)
		{
			const std::uint64_t leftPixels = static_cast<std::uint64_t>(left.width) * left.height;
			const std::uint64_t rightPixels = static_cast<std::uint64_t>(right.width) * right.height;

			if (leftPixels != rightPixels)
				return leftPixels < rightPixels;

			if (left.width != right.width)
				return left.width < right.width;

			return left.height < right.height;
		};
		std::sort(mDisplayModeData.fullscreenDisplayModes, mDisplayModeData.fullscreenDisplayModes + mDisplayModeData.fullscreenDisplayModeCount, bySize);
	}

	bool CApplication::CheckFullscreenDisplayMode(std::uint32_t width, std::uint32_t height, std::uint32_t depth) const
	{

		return CDisplay::IsSupportedMode(width, height, depth);
	}

	bool CApplication::CanDisplayModeBeActivated(bool targetFullscreen, std::uint32_t width, std::uint32_t height, std::uint32_t depth) const
	{
		// Borderless fullscreen and windowed presentation accept the same render sizes.
		(void)targetFullscreen;

		return CheckFullscreenDisplayMode(width, height, depth);
	}

	// Original function: FUN_00479169
	CApplication::~CApplication()
	{
		ShutDown();

		if (mPlatformReady)
			ShutdownPlatform();

		if (mOwnsSystemManager && NXBasics::CXBSystemManager::sTheObjectPtr != nullptr)
		{
			delete NXBasics::CXBSystemManager::sTheObjectPtr;
		}

		sTheObjectPtr = nullptr;
	}

	// Original function: FUN_004791a6
	bool CApplication::StartUp()
	{
		if (!mPlatformReady || mWindow || NXSysKeyManager::CKeyManager::sTheObjectPtr || NXSysMouseManager::CMouseManager::sTheObjectPtr)
			return false;

		ResetPlatformInput();
		mWindow = new (std::nothrow) CWindow(*this);

		if (mWindow == nullptr || !mWindow->IsInitialized())
		{
			delete mWindow;
			mWindow = nullptr;
			return false;
		}

		if (!new (std::nothrow) NXSysKeyManager::CKeyManager() || !new (std::nothrow) NXSysMouseManager::CMouseManager())
		{
			ShutDown();
			return false;
		}

		return true;
	}

	// Original function: FUN_0047929c
	void CApplication::ShutDown()
	{
		if (!mWindow)
		{

			return;
		}
		// Unregister foreground input before destroying its target window.
		delete NXSysMouseManager::CMouseManager::sTheObjectPtr;
		delete NXSysKeyManager::CKeyManager::sTheObjectPtr;
		delete mWindow;
		mWindow = nullptr;
	}

	// Original function: FUN_00479a54
	void CApplication::UpdateDisplay()
	{
		if (mWindow != nullptr)
		{
			mWindow->Update();
			NXBasics::UnicodeFont_FinishFrame();
		}
	}
}