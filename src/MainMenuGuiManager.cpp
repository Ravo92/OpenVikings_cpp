#include "NetworkSessionAccess.h"
#include "XPalette.h"
#include "SkirmishMenu.h"
#include "GameSetupSettings.h"
#include "XTextEncoding.h"
#include "C2CallbackManager.h"
#include "C2CleanMapsManager.h"
#include "C2EngineDisplayAccess.h"
#include "C2GameEngineStartup.h"
#include "C2LanguageTools.h"
#include "C2LifetimeGlobals.h"
#include "C2LogicIOAccess.h"
#include "C2LogicLifetimeAccess.h"
#include "C2MissionStartObjects.h"
#include "C2ObjectLayout.h"
#include "C2RuntimeConstants.h"
#include "C2SavegamesManager.h"
#include "GameMusic.h"

#include "GuiToolsBase.h"
#include "MainMenuGuiManager.h"
#include "MainMenuGuiManager_Access.h"
#include "MasterControlProgram.h"
#include "MasterPropertyManager.h"

#include "RendererFrameProfile.h"
#include "render/SpriteSubmission.h"
#include "OriginalStrings.h"
#include "StringInputHandler.h"
#include "SwitchIdentifiers.h"
#include "X2DApplication.h"
#include "X2DDisplay.h"
#include "XBasicTypes.h"
#include "XBitmap.h"
#include "XBobManager.h"
#include "XCrtFileAccess.h"
#include "XFile.h"
#include "XFileAccess.h"
#include "XFontMetrics.h"
#include "XGuiDesktop.h"
#include "XGuiElementAccess.h"
#include "XIniFileReader.h"
#include "XMemory.h"
#include "XMKeyManager.h"
#include "XMMouseManager.h"
#include "XNumericConstants.h"
#include "XPictureAccess.h"
#include "XStorableIO.h"

#include "platform/Clock.h"

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <new>
#include <string>

static constexpr float cMenuGameSpeed = 12.0f;

namespace NC2MainMenuGuiManager
{
	// Original callback target: 0042c8fd
	bool __cdecl CGuiManager::ls_Logic_CallbackFunction(std::uint32_t /*type*/, std::uintptr_t /*userData*/, std::uintptr_t /*param1*/, std::uintptr_t /*param2*/, std::uintptr_t /*param3*/)
	{

		return true;
	}

	// Original function: FUN_004d2b2d
	CGuiManager::CGuiManager()
	{
		DefaultMessageHandler_Construct(defaultMessageHandlerStorage);
		sTheObjectPtr = this;
		mStaticVars = { };

		ls_GraphicData_Load();
	}

	// Original function: FUN_004d2ba8
	CGuiManager::~CGuiManager()
	{
		ls_GraphicData_Free();
		sTheObjectPtr = nullptr;

		textInput.Exit();
		DefaultMessageHandler_Destruct(defaultMessageHandlerStorage);
	}

	// Original function: FUN_004d2bf2
	void CGuiManager::System_UpdateGui()
	{
		l_ScreenGuiElement_FrameCall_Do();

		const auto now = NRemaster::Platform::Milliseconds();

		if (lastInputActivityTick == 0)
			lastInputActivityTick = now;

		const auto mouse = NXSysMouseManager::CMouseManager::sTheObjectPtr->GetLastActivityTime();
		const auto keyboard = NXSysKeyManager::CKeyManager::sTheObjectPtr->GetLastActivityTime();
		lastInputActivityTick = (std::max)({ lastInputActivityTick, mouse, keyboard });
		UpdatePreviewCamera(now);

		if constexpr (NNetwork::HasTransport)
			l_Network_UpdateMenu();

		NXBaseGui::CDesktop::sTheObjectPtr->Desktop_DoWork(false, mStaticVars.desktopUpdateFlag != 0);
		mStaticVars.desktopUpdateFlag = 0;

		if constexpr (NNetwork::HasTransport)
			l_Network_Draw();

		if (currentScreen == SwitchIds::MainMenuScreen::MainMenu && !suppressPreviewDarkening)
			DrawVersionLabel();
	}

	void CGuiManager::UpdatePreviewCamera(std::uint32_t now)
	{
		if (lastFollowTargetUpdateTick == 0)
			lastFollowTargetUpdateTick = now;

		const auto elapsedSeconds = (now - lastFollowTargetUpdateTick) / 1000u;
		const auto intervalSeconds = followTargetUpdateCount ? 30u : 0u;

		if (elapsedSeconds <= intervalSeconds)
		{

			return;
		}

		lastFollowTargetUpdateTick = now;

		// The preview chooses from the first forty humans marked with mission ID 10000.
		constexpr std::uint32_t cameraSubject = 10000;
		std::array<std::int32_t, 40> candidates;
		std::size_t count = 0;
		auto id = NC2Logic::MissionCheck_GetFirstHumanIdWithMissionCheckId(cameraSubject);

		while (id != -1)
		{
			candidates[count++] = id;

			if (count == candidates.size())
				break;

			id = NC2Logic::MissionCheck_GetNextHumanIdWithMissionCheckId(cameraSubject, id);
		}

		if (count)
		{
			const auto target = candidates[NRemaster::Platform::Milliseconds() % count];
			NC2MainMenuGuiWorldElement::WorldDisplayElement_FollowHuman(worldDisplayElement, target);
		}

		++followTargetUpdateCount;
	}

	void CGuiManager::DrawVersionLabel()
	{
		NRemaster::Rendering::CFramePhaseScope labelsProfile(NRemaster::Rendering::EFramePhase::GuiLabels);
		const auto& resources = NC2GuiToolsBase::CGuiBaseDataManager::mStaticVars.resources;
		const char* suffix = NC2GuiToolsBase::StringTool_GetMainMenuStringPtr(0x1B);
		const char* version = NC2GuiToolsBase::StringTool_GetMainMenuStringPtr(0x1A);
		const char* title = NC2GuiToolsBase::StringTool_GetMainMenuStringPtr(0x19);
		char text[348];
		std::snprintf(text, sizeof(text), "%s - %s %d.%2.2d - %s Nov 29 2003 17:37:45", title, version, 1, 0, suffix);

		auto* bitmap = NXBaseGui::CDesktop::sTheObjectPtr->GetDisplayBitmap();
		const auto& bounds = bitmap->GetRectangle();
		[[maybe_unused]] const auto labels = NRemaster::Rendering::BeginSpritePass(bitmap, false);
		const auto color = resources.fontWhitePalette->GetColor(255);
		const auto y = bounds.height - NXBasics::Font_GetPixelHeight(resources.font08, text) - 1;
		const auto x = bounds.width - NXBasics::Font_GetPixelWidth(resources.font08, text) - 1;
		bitmap->Text_Print(resources.font08, &color, x, y, text);

		// Remaster: mirror the original label and move up if both lines would overlap.
		char remasterText[348];
		std::snprintf(remasterText, sizeof(remasterText), "OpenVikings Remaster - %s %s - %s " __DATE__ " " __TIME__, version, OPENVIKINGS_VERSION, suffix);
		const auto remasterWidth = NXBasics::Font_GetPixelWidth(resources.font08, remasterText);
		const auto remasterHeight = NXBasics::Font_GetPixelHeight(resources.font08, remasterText);
		const auto remasterY = remasterWidth + 2 > x ? y - remasterHeight - 1 : (std::min)(y, bounds.height - remasterHeight - 1);
		bitmap->Text_Print(resources.font08, &color, 1, remasterY, remasterText);
	}

	// Original function: FUN_004d2e77
	void CGuiManager::Desktop_Open(std::int32_t width, std::int32_t height, std::uint32_t depth)
	{
		if (mStaticVars.displayInitialized != 0)
		{

			return;
		}

		// Remaster: share the in-game GUI scale while retaining a native background.
		auto* presentation = NXSys2DApp::CApplication::sTheObjectPtr->GetDisplay();
		presentation->ConfigureHud(width, height);
		mStaticVars.displayWidth = width;
		mStaticVars.displayHeight = height;
		mStaticVars.displayDepth = depth;

		const std::int32_t bitmapDepth = NXBasics::ConvertBitsToTDepth(NXBasics::Runtime_TimeSigned32(depth));
		void* desktopAllocation = NXBasics::Runtime_AllocateWithNewHandler(sizeof(NXBaseGui::CDesktop), 1);

		if (desktopAllocation != nullptr)
			new (desktopAllocation) NXBaseGui::CDesktop(width, height, bitmapDepth);

		if (presentation->GetWorldComposition() != nullptr)
			presentation->SetHudBitmap(NXBaseGui::CDesktop::sTheObjectPtr->GetDisplayBitmap());

		NC2GuiToolsBase::CGuiBaseDataManager::DynamicData_Load();

		void* primaryMessageHandler = NXBasics::Runtime_AllocateWithNewHandler(sizeof(NXBaseGui::SBaseElementStorage), 1);

		if (primaryMessageHandler != nullptr)
			primaryMessageHandler = PrimaryMessageHandler_Construct(primaryMessageHandler);

		NXBaseGui::CDesktop::sTheObjectPtr->PrimaryMessageHandler_Set(static_cast<NXBaseGui::CBaseElement*>(primaryMessageHandler));

		void* mousePointer = NXBasics::Runtime_AllocateWithNewHandler(NC2Layout::ObjectSize::GuiManagerMousePointer, 1);

		if (mousePointer != nullptr)
			mousePointer = MousePointer_Construct(mousePointer);

		NXBaseGui::CDesktop::sTheObjectPtr->SetMousePointerStorage(mousePointer);

		NC2Logic::CCallbackManager::sTheObjectPtr->RegisterCallback(1u, &CGuiManager::ls_Logic_CallbackFunction, 0u, 10);

		NC2E2::Inform_DesktopXTructed(width, height, depth);

		void* worldElement = NXBasics::Runtime_AllocateWithNewHandler(sizeof(NC2MainMenuGuiWorldElement::SMenuWorldElementStorage), 1);

		if (worldElement != nullptr)
		{
			NXBasics::SRectangle rectangle(0, 0, width, height);
			worldElement = NC2MainMenuGuiWorldElement::WorldDisplayElement_Construct(worldElement, &rectangle, true);
		}

		worldDisplayElement = worldElement;

		NXBaseGui::CDesktop::sTheObjectPtr->Element_Add(static_cast<NXBaseGui::CBaseElement*>(worldElement), true);

		mStaticVars.displayInitialized = 1;
		mStaticVars.desktopUpdateFlag = 1;

		if (NMasterPropertyManager::CPropertyManager::sTheObjectPtr->Property_DoesExists("multiplayer_auto_host"))
		{
			Screen_ChangeTo(SwitchIds::MainMenuScreen::AutoHost, false);
			NMasterPropertyManager::CPropertyManager::sTheObjectPtr->Property_Remove("multiplayer_auto_host");
		}
		else if (NMasterPropertyManager::CPropertyManager::sTheObjectPtr->Property_DoesExists("multiplayer_auto_join"))
		{
			Screen_ChangeTo(SwitchIds::MainMenuScreen::AutoJoin, false);
			NMasterPropertyManager::CPropertyManager::sTheObjectPtr->Property_Remove("multiplayer_auto_join");
		}
		else
		{
			Screen_ChangeTo(SwitchIds::MainMenuScreen::MainMenu, false);
		}
	}

	// Original function: FUN_004d2fdc
	void CGuiManager::Desktop_Close()
	{
		if (mStaticVars.displayInitialized == 0)
		{

			return;
		}

		l_ScreenGuiElement_RemoveAll();

		auto* desktop = NXBaseGui::CDesktop::sTheObjectPtr;

		if (desktop != nullptr)
		{
			desktop->~CDesktop();
			NXBasics::Runtime_Free(desktop);
		}

		worldDisplayElement = nullptr;
		// The desktop owned the elements. Only registration nodes can survive it.
		auto& callbacks = frameCalls.Get();

		while (callbacks.GetCount() != 0)
			callbacks.l_Base_RemoveFromStart();

		NC2E2::Inform_DesktopXTructed(0, 0, 0);

		NC2Logic::CCallbackManager::sTheObjectPtr->UnRegisterCallback(1u, &CGuiManager::ls_Logic_CallbackFunction, 0u);

		NXSys2DApp::CApplication::sTheObjectPtr->GetDisplay()->DisableHud();
		mStaticVars.displayInitialized = 0;
	}

	// Original function: FUN_004d303c
	void CGuiManager::ls_GraphicData_Load()
	{
		void* allocation = NXBasics::Runtime_AllocateWithNewHandler(sizeof(NC2GuiToolsBase::CGuiBaseStringsManager), 1);

		if (allocation != nullptr)
			new (allocation) NC2GuiToolsBase::CGuiBaseStringsManager();

		allocation = NXBasics::Runtime_AllocateWithNewHandler(sizeof(NC2GuiToolsBase::CGuiBaseDataManager), 1);

		if (allocation != nullptr)
			new (allocation) NC2GuiToolsBase::CGuiBaseDataManager();

		auto& resources = mStaticVars.resources;
		char fileName[260];

		NC2Logic::LanguageTool_GetFilename("data\\gui\\lang\\%s\\bobs\\LS_menu_logos.bmd", fileName, false);
		resources.menuLogos = reinterpret_cast<NXBasics::CBobManager*>(NXBasics::XB_Storable_LoadObject(fileName));

		NC2Logic::LanguageTool_GetFilename("data\\gui\\lang\\%s\\bobs\\LS_menu_logos_s.bmd", fileName, false);
		resources.smallMenuLogos = reinterpret_cast<NXBasics::CBobManager*>(NXBasics::XB_Storable_LoadObject(fileName));

		resources.funaticsPalette = NXBasics::XB_PictureTool_LoadPaletteOutOfPicture("data\\engine2d\\bin\\palettes\\gui\\menu_funatics.pcx");
		resources.campaignMapPalette = NXBasics::XB_PictureTool_LoadPaletteOutOfPicture("data\\gui\\palettes\\campaignmap.pcx");
		resources.campaignButtonsPalette = NXBasics::XB_PictureTool_LoadPaletteOutOfPicture("data\\gui\\palettes\\campaignbuttons.pcx");
	}

	// Original function: FUN_004d30e5
	void CGuiManager::ls_GraphicData_Free()
	{
		auto& resources = mStaticVars.resources;

		delete resources.campaignButtonsPalette;
		delete resources.campaignMapPalette;
		delete resources.funaticsPalette;
		delete resources.menuLogos;
		delete resources.smallMenuLogos;

		resources = { };

		auto* guiResourceManager = NC2GuiToolsBase::CGuiBaseDataManager::sTheObjectPtr;

		if (guiResourceManager != nullptr)
		{
			guiResourceManager->~CGuiBaseDataManager();
			NXBasics::Runtime_Free(guiResourceManager);
		}

		auto* textResourceManager = NC2GuiToolsBase::CGuiBaseStringsManager::sTheObjectPtr;

		if (textResourceManager != nullptr)
		{
			textResourceManager->~CGuiBaseStringsManager();
			NXBasics::Runtime_Free(textResourceManager);
		}
	}

	// Original function: FUN_004d31bc
	bool CGuiManager::StringInput_HandleKeys(std::uint32_t key, std::uint32_t character)
	{
		if (textInput.mEditing == 0)
			return false;

		if (textInput.WorkOnKey(key, character) != 3)
			return true;

		if constexpr (NNetwork::HasTransport)
			l_Network_CommitInput();

		return true;
	}

	// Original function: FUN_004d3308
	void CGuiManager::Debug_ErrorString_Add(const char* text)
	{
		if constexpr (NNetwork::HasTransport)
			NNetwork::Network_LogMenuError(text);

		if (errorCount != 0)
		{
			const std::uint32_t movedCount = errorCount == 10u ? 9u : errorCount;

			std::memmove(errorTexts[1], errorTexts[0], movedCount * 202u);
		}

		NXBasics::Text_Copy(errorTexts[0], 0xC9, text);
		errorTexts[0][0xC8] = '\0';

		if (errorCount != 10u)
			++errorCount;
	}

	// Original function: FUN_004d33c6
	void CGuiManager::Screen_ChangeTo(std::int32_t screen, bool shutDownNetwork)
	{
		if (screen == currentScreen)
		{

			return;
		}

		l_ScreenData_Exit(shutDownNetwork);
		l_ScreenData_Init(screen);

		// Rebuild elements for the newly initialized screen.
		Screen_UpdateGui();
	}

	// Original function: FUN_004d33ef
	void CGuiManager::l_ScreenData_Exit(bool shutDownNetwork)
	{
		NC2Logic::GameTime_SetSpeed(0.0f);

		if constexpr (NNetwork::HasTransport)
			l_Network_ExitScreen(shutDownNetwork);

		currentScreen = 0;
	}

	// Original function: FUN_004d34d2
	void CGuiManager::l_ScreenData_Init(std::int32_t screen)
	{
		if (currentScreen != 0)
		{

			return;
		}

		currentScreen = screen;

		if (screen == SwitchIds::MainMenuScreen::Skirmish)
		{
			textInput.Exit();
			NRemaster::GameSetup::Skirmish::Init(*this);
		}
		else if constexpr (NNetwork::HasTransport)
		{
			l_Network_EnterScreen(screen);
		}

		NC2Logic::GameTime_SetSpeed(cMenuGameSpeed);
	}

	// Original function: FUN_004d6b4a
	bool CGuiManager::Screen_IsMultiPlayerScreen() const
	{

		return currentScreen >= 9 && currentScreen <= 20;
	}

}