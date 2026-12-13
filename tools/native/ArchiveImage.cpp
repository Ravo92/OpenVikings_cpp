#include "ArchiveImage.h"
#include "XBitmap.h"
#include "XFileAccess.h"
#include "XPicture.h"
#include "X2DApplication.h"
#include "X2DDisplay.h"
#include "XMKeyManager.h"
#include "VideoPlayer.h"

#include <string_view>

namespace
{
	bool Present(NXSys2DApp::CApplication& app, NVideo::CVideoPlayer* video, int frameLimit)
	{
		while (frameLimit != 0 && app.DoMessages())
		{
			NXSysKeyManager::SKeyMessage message{ };

			while (NXSysKeyManager::CKeyManager::sTheObjectPtr->GetKey(message))
				if (message.keyCode == 27)
					return true;

			if (video)
			{
				if (!video->IsPlaying())
					break;

				if (!video->Update(app.GetDisplay()))
					return false;
			}

			app.UpdateDisplay();

			if (frameLimit > 0)
				--frameLimit;

			if (SDL_GetWindowFlags(app.GetWindowHandle()) & SDL_WINDOW_MINIMIZED)
				SDL_WaitEventTimeout(nullptr, 100);
		}

		return true;
	}

}

bool RunArchiveImage(const char* archive, const char* entry, int frameLimit)
{
	using namespace NXBasics;
	NXSys2DApp::SApplicationControl control;
	NXSys2DApp::CApplication app(control);
	const auto library = MountArchive(archive);

	if (!library)
		return false;

	if (!entry)
	{
		constexpr std::string_view suffix = "\\pictures\\titlescreen.bmp";

		for (std::uint32_t i = 0; i < library->entryCount; ++i)
		{
			const std::string_view name = library->entries[i].name;

			if (name.size() >= suffix.size() && Runtime_CompareStringsIgnoreCase(name.data() + name.size() - suffix.size(), suffix.data()) == 0)
			{
				entry = name.data();
				break;
			}
		}
	}

	if (!entry || std::strlen(entry) >= 260 || !Archive_IsFileInLibrary(library.get(), entry))
		return false;

	const char* extension = std::strrchr(entry, '.');

	if (!extension || (Runtime_CompareStringsIgnoreCase(extension, ".bmp") && Runtime_CompareStringsIgnoreCase(extension, ".pcx")))
		return false;

	CPicture picture(entry);
	auto* bitmap = picture.GetBitmap();
	const auto& bounds = bitmap->GetRectangle();

	if (!NXSys2DApp::CDisplay::IsSupportedMode(bounds.width, bounds.height, 32))
		return false;

	app.screenWidth = bounds.width;
	app.screenHeight = bounds.height;

	if (!app.StartUp())
	{
		std::fprintf(stderr, "SDL startup failed: %s\n", SDL_GetError());
		return false;
	}

	app.BitmapToScreen(bitmap, 0, 0);
	std::printf("Loaded %s (%dx%d) from %s\n", entry, bounds.width, bounds.height, archive);

	return Present(app, nullptr, frameLimit);
}

bool RunVideo(const char* path, int frameLimit)
{
	NXSys2DApp::SApplicationControl control;
	NXSys2DApp::CApplication app(control);

	if (!app.StartUp())
		return false;

	NVideo::CVideoPlayer player;

	if (!player.Open(path, true))
		return false;

	player.Start();

	return player.IsPlaying() && Present(app, &player, frameLimit);
}