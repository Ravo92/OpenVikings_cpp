#include "X2DDisplay.h"
#include "X2DApplication.h"
#include "MasterPropertyManager.h"
#include "XBitmap.h"
#include "XMMouseManager.h"
#include "XPixelFormatConverter.h"
#include "render/SDLFrameRenderer.h"

#include <memory>
#include <new>
#include <utility>

namespace NXSys2DApp
{
	struct CDisplay::SGraphics
	{
		using Renderer = std::unique_ptr<SDL_Renderer, decltype(&SDL_DestroyRenderer)>;
		// Textures in frames must be destroyed before the renderer.
		Renderer renderer;
		NRemaster::Rendering::CSDLFrameRenderer frames;
		bool vsync = false, limitWithoutVSync = false;
		Uint64 lastFrameStart = 0;

		explicit SGraphics(Renderer device) : renderer(std::move(device)), frames(*renderer)
		{
		}
	};

	bool CDisplay::StartUp(SDL_Window* window, int width, int height, int depth)
	{
		if (!window || mGraphics || !IsSupportedMode(width, height, depth))
			return false;

		mWindowHandle = window;
		NXBasics::g16BitPixelConverter->SetColorMasks(0xf800, 0x07e0, 0x001f);
		NXBasics::g32BitPixelConverter->SetColorMasks(0x00ff0000, 0x0000ff00, 0x000000ff);

		if (!SetDisplayMode(width, height, depth) || (mFullscreen && !SDL_SetWindowFullscreen(window, true)))
		{
			ShutDown();
			return false;
		}

		SGraphics::Renderer device(SDL_CreateRenderer(window, nullptr), SDL_DestroyRenderer);

		if (device)
			mGraphics = new (std::nothrow) SGraphics(std::move(device));

		if (!mGraphics)
		{
			ShutDown();
			return false;
		}

		auto* properties = NMasterPropertyManager::CPropertyManager::sTheObjectPtr;

		return SetVSync(properties == nullptr || properties->Property_GetIntegerValue("gfx_vsync", 1) != 0);
	}

	bool CDisplay::SetVSync(bool enabled)
	{
		if (!mGraphics)
			return false;

		auto& graphics = *mGraphics;

		if (graphics.vsync != enabled)
		{
			if (SDL_SetRenderVSync(graphics.renderer.get(), enabled ? 1 : 0))
			{
				graphics.vsync = enabled;
			}
			else if (!enabled)
			{
				SDL_LogError(SDL_LOG_CATEGORY_RENDER, "Could not disable VSync: %s", SDL_GetError());
				return false;
			}
		}

		// Cap only when synchronization was requested but the backend cannot supply it.
		graphics.limitWithoutVSync = enabled && !graphics.vsync;
		graphics.lastFrameStart = 0;

		return true;
	}

	void CDisplay::ShutDown()
	{
		delete mGraphics;
		mGraphics = nullptr;
		mWindowHandle = nullptr;
		ReleaseFrameBuffer();
	}

	bool CDisplay::SetDisplayMode(int width, int height, int depth)
	{
		if (!IsSupportedMode(width, height, depth))
			return false;

		if ((!mPixels || mWidth != width || mHeight != height) && !ResizeFrameBuffer(width, height, depth))
			return false;

		mVideoActive = false;

		return true;
	}

	void CDisplay::Update()
	{
		if (!mGraphics || (SDL_GetWindowFlags(mWindowHandle) & (SDL_WINDOW_MINIMIZED | SDL_WINDOW_HIDDEN)))
		{

			return;
		}

		if (mGraphics->limitWithoutVSync)
		{
			constexpr Uint64 frameInterval = SDL_NS_PER_SECOND / 60;
			const auto elapsed = SDL_GetTicksNS() - mGraphics->lastFrameStart;

			if (mGraphics->lastFrameStart && elapsed < frameInterval)
				SDL_DelayNS(frameInterval - elapsed);

			mGraphics->lastFrameStart = SDL_GetTicksNS();
		}

		if (!mGraphics->frames.Present(CurrentFrame()))
			SDL_LogError(SDL_LOG_CATEGORY_RENDER, "OpenVikings presentation failed: %s", SDL_GetError());
	}

	bool CDisplay::ToggleFullscreen()
	{
		if (!mWindowHandle || !SDL_SetWindowFullscreen(mWindowHandle, !mFullscreen))
			return false;

		mFullscreen = !mFullscreen;
		auto* application = CApplication::sTheObjectPtr;

		if (application && application->fullscreenToggledCallback)
			application->fullscreenToggledCallback();

		if (auto* mouse = NXSysMouseManager::CMouseManager::sTheObjectPtr)
			mouse->Callback_FullscreenToggled(mFullscreen);

		return true;
	}

	void CDisplay::UpdateWindowPlacement()
	{
		if (mWindowHandle && !mFullscreen)
			SDL_SetWindowSize(mWindowHandle, mWidth, mHeight);
	}

	NRemaster::Rendering::SViewport CDisplay::GetPresentationViewport() const
	{
		int width, height;

		if (!mWindowHandle || !SDL_GetWindowSize(mWindowHandle, &width, &height))
			return { };

		return NRemaster::Rendering::FitFrame(mWidth, mHeight, width, height, mVideoActive);
	}

	int CDisplay::GetWindowOffsetX() const
	{
		int x = 0;
		SDL_GetWindowPosition(mWindowHandle, &x, nullptr);

		return x;
	}

	int CDisplay::GetWindowOffsetY() const
	{
		int y = 0;
		SDL_GetWindowPosition(mWindowHandle, nullptr, &y);

		return y;
	}
}