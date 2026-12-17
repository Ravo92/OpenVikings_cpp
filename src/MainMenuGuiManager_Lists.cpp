#include "XGuiElementAccess.h"
#include "C2LifetimeAccess.h"
#include "C2ObjectLayout.h"
#include "MainMenuGuiManager.h"
#include "MainMenuGuiManager_Access.h"
#include "XBitmap.h"
#include "XGuiDesktop.h"
#include "XGuiLists.h"

#include <new>

namespace NC2MainMenuGuiManager
{
	using ElementList = NXBasics::CList<NXBaseGui::CBaseElement>;

	CMenuElementList::CMenuElementList()
	{
		::new (storage) ElementList(false);
	}

	CMenuElementList::~CMenuElementList()
	{
		Get().~CListBase();
	}

	NXBasics::CListBase& CMenuElementList::Get()
	{

		return *std::launder(reinterpret_cast<ElementList*>(storage));
	}

	// Original function: FUN_004d32ff.
	NXBasics::CBitmap* CGuiManager::Debug_GetDesktopBitmapPtr() const
	{

		return NXBaseGui::CDesktop::sTheObjectPtr->GetDisplayBitmap();
	}

	// Original function: FUN_004d6aa5.
	void CGuiManager::l_ScreenGuiElement_RemoveAll()
	{
		auto& elements = screenElements.Get();

		while (auto* element = elements.l_Base_RemoveFromStart())
		{
			NXBaseGui::CDesktop::sTheObjectPtr->Element_Remove(static_cast<NXBaseGui::CBaseElement*>(element));
			using TDelete = void*(__thiscall*)(void*, std::uint32_t);
			NC2Lifetime::Read<TDelete*>(element, NC2Layout::GuiBaseElementOffset::VirtualTable)[0](element, 1);
		}

		for (auto& button : playerButtons)
		{
			button = nullptr;
		}
	}

	void CGuiManager::l_ScreenGuiElement_Add(void* element)
	{
		screenElements.Get().InsertAtEnd(element);
		NXBaseGui::CDesktop::sTheObjectPtr->Element_Add(static_cast<NXBaseGui::CBaseElement*>(element), true);
	}

	// Original function: FUN_004d6aea.
	void CGuiManager::ScreenGuiElement_FrameCall_Register(void* element)
	{
		frameCalls.Get().InsertAtEnd(element);
	}

	// Original function: FUN_004d6af9.
	void CGuiManager::ScreenGuiElement_FrameCall_UnRegister(void* element)
	{
		frameCalls.Get().l_Base_RemoveElement(element);
	}

	// Original function: FUN_004d6b08.
	void CGuiManager::l_ScreenGuiElement_FrameCall_Do()
	{
		NXBasics::CListBase::Iterator iterator(frameCalls.Get());
		using TMessage = NXBaseGui::TGuiMessage;

		for (void* element = iterator.First(); element != nullptr; element = iterator.Next())
		{
			NC2Lifetime::Read<TMessage*>(element, NC2Layout::GuiBaseElementOffset::VirtualTable)[2](element, 0x800, 0x7EE, 0, 0, 0);
		}
	}
}