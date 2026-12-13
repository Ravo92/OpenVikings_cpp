#include "C2ControlStartup.h"
#include "C2LanguageTools.h"
#include "C2RuntimeConstants.h"
#include "GameProfile.h"
#include "MasterControlProgram.h"
#include "MasterPropertyManager.h"
#include "RemasterLog.h"
#include "VideoPlayer.h"
#include "X2DApplication.h"
#include "XBitmap.h"
#include "XCrtFileAccess.h"
#include "XMMouseManager.h"

#include <cstring>
#include <new>

namespace NMasterControlProgram
{
	using NVideo::CVideoPlayer;

	void SMoviePlayback::Request(const char* name)
	{
		requested = 1;
		// Treat malformed requests as missing movies. The language lookup uses
		// the assembled path as a printf pattern, so only its language slot may contain '%'.
		stem[0] = '\0';

		if (!name || std::strlen(name) >= sizeof(stem) || std::strchr(name, '%'))
		{

			return;
		}

		std::strcpy(stem, name);
	}

	void SMoviePlayback::ConsumeProperty(const char* property)
	{
		auto* properties = NMasterPropertyManager::CPropertyManager::sTheObjectPtr;

		if (properties->Property_DoesExists(property))
		{
			Request(properties->Property_GetStringValuePtr(property));
			properties->Property_Remove(property);
		}
	}

	void SMoviePlayback::SetResolution() const
	{
		if (requested)
			CMasterControlProgram::sTheObjectPtr->DisplayResolution_SetDirectly(NC2Runtime::TitleScreenGeometry::IntroWidth, NC2Runtime::TitleScreenGeometry::IntroHeight, NC2Runtime::DisplayDepthBits::TrueColor, false, false, true);
	}

	NXBasics::CBitmap* SMoviePlayback::CreateScreen()
	{
		const auto* app = NXSys2DApp::CApplication::sTheObjectPtr;
		const auto depth = NXBasics::ConvertBitsToTDepth(app->GetDisplayDepth());
		auto* screen = new (std::nothrow) NXBasics::CBitmap(app->GetDisplayWidth(), app->GetDisplayHeight(), depth);

		if (screen)
			screen->Fill(NXBasics::SColorRGB(0, 0, 0));

		return screen;
	}

	// Original functions: FUN_00402af2 and FUN_004031f7.
	bool SMoviePlayback::Start(NXBasics::CBitmap& screen)
	{
		if (!requested || !stem[0])
			return false;

		char pattern[260], fileName[260];
		NXBasics::Runtime_PrintString(pattern, "datax\\FMV\\%%s\\%s.%s", stem, NRemaster::GetFmvFileExtension());

		if (!NC2Logic::LanguageTool_GetFilename(pattern, fileName, false))
		{
			NRemaster::Logging::Event(NRemaster::Logging::ECategory::Renderer, "fmv_missing", "pattern=%s", pattern);
			return false;
		}

		screen.Fill(NXBasics::SColorRGB(0, 0, 0));
		auto* video = CVideoPlayer::sTheObjectPtr;

		if (!video)
			video = new (std::nothrow) CVideoPlayer();

		const bool enableAudio = !NMasterPropertyManager::CPropertyManager::sTheObjectPtr->Property_DoesExists("fx_off");

		if (video && video->Open(fileName, enableAudio))
		{
			video->Start();
			active = video->IsPlaying();
		}

		NRemaster::Logging::Event(NRemaster::Logging::ECategory::Renderer, "fmv_start", "file=%s playing=%u", fileName, static_cast<unsigned>(active));

		if (!active)
			return false;

		NXSysMouseManager::CMouseManager::sTheObjectPtr->SetHideSystemMouseCursorWhenFullscreenState(true);
		cursorHideRequested = 1;

		return true;
	}

	bool SMoviePlayback::IsPlaying() const
	{

		return active && CVideoPlayer::sTheObjectPtr->IsPlaying();
	}

	void SMoviePlayback::Update() const
	{
		CVideoPlayer::sTheObjectPtr->Update(NXSys2DApp::CApplication::sTheObjectPtr->GetDisplay());
	}

	void SMoviePlayback::Stop()
	{
		if (active)
		{
			CVideoPlayer::sTheObjectPtr->Stop();
			active = 0;
		}
	}

	void SMoviePlayback::Release()
	{
		if (cursorHideRequested)
			NXSysMouseManager::CMouseManager::sTheObjectPtr->SetHideSystemMouseCursorWhenFullscreenState(false);

		delete CVideoPlayer::sTheObjectPtr;
	}
}