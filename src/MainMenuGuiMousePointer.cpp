#include "platform/Clock.h"
#include "C2LifetimeAccess.h"
#include "C2ObjectLayout.h"
#include "C2RuntimeConstants.h"
#include "GuiToolsBase.h"
#include "MasterControlProgram.h"
#include "MasterPropertyManager.h"
#include "XBitmap.h"
#include "XFontMetrics.h"
#include "XGuiDesktop.h"

namespace NC2MainMenuGuiManager
{
	using namespace NC2Lifetime;

	// Original function: FUN_004db00a; this main-menu tooltip uses font10 and a darkened background.
	static void PrintTooltip(NXBasics::CBitmap* bitmap, std::int32_t* point, const char* text)
	{
		const auto& resources = NC2GuiToolsBase::CGuiBaseDataManager::mStaticVars.resources;
		const auto width = NXBasics::Font_GetPixelWidth(resources.font10, text);
		NXBasics::SRectangle rectangle(point[0] - width / 2 - 2, point[1], width + 4, NXBasics::Font_GetPixelHeight(resources.font10, text) + 1);
		rectangle.PlaceInside(bitmap->GetRectangle());
		bitmap->Tool_Darken(rectangle);
		bitmap->Text_Print(resources.font10, NC2GuiToolsBase::DrawTool_GetFontColorRef(), rectangle.x + 2, rectangle.y, text);
		point[1] += rectangle.height;
	}

	// Original function: FUN_004dae69
	void __fastcall GuiManagerMousePointer_DrawMouse(void* pointer, void*, NXBasics::CBitmap* bitmap, const std::int32_t* mousePoint)
	{
		const bool software = NMasterPropertyManager::CPropertyManager::sTheObjectPtr->Property_GetIntegerValue("gui_mouse_software") != 0;
		NMasterControlProgram::CMasterControlProgram::sTheObjectPtr->HardwareMouseCursor_Update(!software);

		std::int32_t point[2]{ mousePoint[0], mousePoint[1] + 20 };
		auto* element = NXBaseGui::CDesktop::sTheObjectPtr->Element_GetUnderMousePtr();
		const char* text = nullptr;
		using TTooltip = bool(__thiscall*)(void*, const char**);
		using TImmediate = bool(__thiscall*)(void*);

		if (element != nullptr && Read<TTooltip*>(element, NC2Layout::GuiBaseElementOffset::VirtualTable)[NC2Runtime::GuiVirtualSlot::TooltipAvailable](element, &text))
		{
			const auto tick = NRemaster::Platform::Milliseconds();

			if (text != Read<const char*>(pointer, NC2Layout::GuiMousePointerOffset::TooltipText) || mousePoint[0] != Read<std::int32_t>(pointer, NC2Layout::GuiMousePointerOffset::TooltipMouseX) || mousePoint[1] != Read<std::int32_t>(pointer, NC2Layout::GuiMousePointerOffset::TooltipMouseY))
			{
				Write(pointer, NC2Layout::GuiMousePointerOffset::TooltipDeadlineTick, tick);

				if (!Read<TImmediate*>(element, NC2Layout::GuiBaseElementOffset::VirtualTable)[NC2Runtime::GuiVirtualSlot::ImmediateTooltip](element))
					Write(pointer, NC2Layout::GuiMousePointerOffset::TooltipDeadlineTick, tick + NC2Runtime::GuiMouseTiming::TooltipDelayMillisecondsUnsigned);

				Write(pointer, NC2Layout::GuiMousePointerOffset::TooltipText, text);
				Write(pointer, NC2Layout::GuiMousePointerOffset::TooltipMouseX, mousePoint[0]);
				Write(pointer, NC2Layout::GuiMousePointerOffset::TooltipMouseY, mousePoint[1]);
			}

			if (tick >= Read<std::uint32_t>(pointer, NC2Layout::GuiMousePointerOffset::TooltipDeadlineTick))
				PrintTooltip(bitmap, point, Read<const char*>(pointer, NC2Layout::GuiMousePointerOffset::TooltipText));
		}
		else
		{
			Write<const char*>(pointer, NC2Layout::GuiMousePointerOffset::TooltipText, nullptr);
		}

		if (software)
			NC2GuiToolsBase::DrawTool_DrawSoftwareCursor(bitmap, mousePoint[0], mousePoint[1]);
	}
}

// Existing global virtual-table binding delegates to the reconstructed main-menu method.
void __fastcall MainMenuGuiManagerMousePointer_DrawMouse(void* pointer, void* unusedEdx, NXBasics::CBitmap* bitmap, const std::int32_t* mousePoint)
{
	NC2MainMenuGuiManager::GuiManagerMousePointer_DrawMouse(pointer, unusedEdx, bitmap, mousePoint);
}
