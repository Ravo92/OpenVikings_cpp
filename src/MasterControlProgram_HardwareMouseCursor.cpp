#include "MasterControlProgram.h"
#include "XMMouseManager.h"
#include "XSystemMouseCursor.h"

#include <iterator>

namespace NMasterControlProgram
{
	// Original function: FUN_004016ee
	void CMasterControlProgram::HardwareMouseCursor_Enable()
	{
		mHardwareMouseCursorEnabled = true;
		NXSysMouseManager::CMouseManager::sTheObjectPtr->SetHideSystemMouseCursorWhenFullscreenState(false);
		NXSysMisc::XWS_SystemMouseCursor_SetNormal();
		NXSysMisc::XWS_SystemMouseCursor_Show();
	}

	// Original function: FUN_0040170c
	void CMasterControlProgram::HardwareMouseCursor_Disable()
	{
		mHardwareMouseCursorEnabled = false;
		NXSysMouseManager::CMouseManager::sTheObjectPtr->SetHideSystemMouseCursorWhenFullscreenState(true);
		NXSysMisc::XWS_SystemMouseCursor_SetNormal();
		NXSysMisc::XWS_SystemMouseCursor_Hide();
	}

	// Original function: FUN_0040172a
	void CMasterControlProgram::HardwareMouseCursor_SetMode(TMouseCursorModes mouseCursorMode)
	{
		if (!mHardwareMouseCursorEnabled)
		{

			return;
		}

		const auto index = static_cast<std::size_t>(mouseCursorMode);
		NXSysMisc::XWS_SystemMouseCursor_SetCustom(index < std::size(mMouseCursors) ? mMouseCursors[index] : nullptr);
	}

	// Original function: FUN_00401750
	void CMasterControlProgram::HardwareMouseCursor_ReSet()
	{
		if (mHardwareMouseCursorEnabled)
		{
			HardwareMouseCursor_Enable();
			HardwareMouseCursor_SetMode(TMouseCursorModes::Normal);
		}
		else
		{
			HardwareMouseCursor_Disable();
		}
	}

	void CMasterControlProgram::HardwareMouseCursor_Update(bool enabled)
	{
		if (!enabled)
		{
			if (mHardwareMouseCursorEnabled)
				HardwareMouseCursor_Disable();

			return;
		}

		if (!mHardwareMouseCursorEnabled)
			HardwareMouseCursor_Enable();

		const auto* mouse = NXSysMouseManager::CMouseManager::sTheObjectPtr;

		if (mouse->IsPositionOverridden())
		{
			HardwareMouseCursor_SetMode(TMouseCursorModes::PositionOverride);
		}
		else
		{
			HardwareMouseCursor_SetMode(mouse->IsLeftButtonDown() ? TMouseCursorModes::Pressed : TMouseCursorModes::Normal);
		}
	}
}