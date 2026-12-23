#pragma once

#include "X2DWindow.h"
#include "XBasicTypes.h"
#include "render/FrameRenderer.h"
#include "render/Hud.h"
#include <cstdint>

#ifdef _WIN32
struct ID3D11ShaderResourceView;

namespace NRemaster::Rendering
{
	class CTerrainRenderer;
	class CSpriteRenderer;
}
#endif

namespace NXBasics
{
	class CBitmap;
}

namespace NXSys2DApp
{
	// Remaster presentation backend; no native object-layout contract.
	class CDisplay
#ifdef _WIN32
	    : private NRemaster::Rendering::IFrameRenderer
#endif
	{
	  public:
		explicit CDisplay(bool fullscreen);
		CDisplay(const CDisplay&) = delete;
		CDisplay& operator=(const CDisplay&) = delete;
		~CDisplay();
		bool StartUp(TWindowHandle windowHandle, std::int32_t width, std::int32_t height, std::int32_t depth);
		void ShutDown();
		bool SetDisplayMode(std::int32_t width, std::int32_t height, std::int32_t depth);
		bool ToggleFullscreen();
		bool SetVSync(bool enabled);
		void Update();
#ifdef _WIN32
		NRemaster::Rendering::CTerrainRenderer* GetTerrainRenderer();
		NRemaster::Rendering::CSpriteRenderer* GetSpriteRenderer();
#endif
		void BitmapToScreen(NXBasics::CBitmap* bitmap, std::int32_t x, std::int32_t y);
		bool VideoFrameToScreen(const void* pixels, std::int32_t pitch, std::int32_t width, std::int32_t height, std::uint32_t bits, std::uint32_t redMask, std::uint32_t greenMask, std::uint32_t blueMask);
		void UpdateWindowPlacement();

		// Coordinates are relative to the window's client area on every platform.
		NRemaster::Rendering::SViewport GetPresentationViewport() const;
		NXBasics::SPoint ClientToGame(NXBasics::SPoint point) const;
		NXBasics::SPoint GameToClient(NXBasics::SPoint point) const;

		std::int32_t GetWidth() const
		{

			return mWidth;
		}

		std::int32_t GetHeight() const
		{

			return mHeight;
		}

		std::int32_t GetDepth() const
		{

			return mDepth;
		}

		bool IsFullscreen() const
		{

			return mFullscreen;
		}

		std::int32_t GetWindowOffsetX() const;
		std::int32_t GetWindowOffsetY() const;
		static bool IsSupportedMode(std::uint32_t width, std::uint32_t height, std::uint32_t depth);
		bool ConfigureHud(std::int32_t& width, std::int32_t& height);
		void DisableHud();

		void SetHudBitmap(NXBasics::CBitmap* bitmap)
		{
			mHudBitmap = bitmap;
		}

		void SetHudScratchBitmap(NXBasics::CBitmap* bitmap)
		{
			mHudScratchBitmap = bitmap;
		}

		bool IsHudBitmap(const NXBasics::CBitmap* bitmap) const;

		bool RegisterMainWorld(void* element)
		{
			if (mWorldComposition == nullptr || mMainWorldElement != nullptr)
				return false;

			mMainWorldElement = element;

			return true;
		}

		bool IsMainWorld(const void* element) const
		{

			return element != nullptr && element == mMainWorldElement;
		}

		NXBasics::CBitmap* GetWorldComposition() const
		{

			return mWorldComposition;
		}

		void HudToWorld(std::int32_t* point) const;
		void WorldToHud(std::int32_t* point) const;

		void SetMainWorldBitmap(NXBasics::CBitmap* bitmap)
		{
			mMainWorldBitmap = bitmap;
		}

		bool IsMainWorldBitmap(const NXBasics::CBitmap* bitmap) const;

#ifdef _WIN32
		bool IsHardwareFrameBitmap(const NXBasics::CBitmap* bitmap) const
		{

			return bitmap != nullptr && bitmap == mHardwareFrameBitmap;
		}
#endif

		NXBasics::CBitmap* GetHudBitmap() const
		{

			return mHudBitmap;
		}

		void CopyCompositedFrame(NXBasics::CBitmap* bitmap) const;
		static void CompositeHudImage(const NXBasics::CBitmap* source, NXBasics::CBitmap* destination, std::int32_t x, std::int32_t y);

	  private:
		struct SGraphics;
		bool ResizeFrameBuffer(std::int32_t width, std::int32_t height, std::int32_t depth);
		void ReleaseFrameBuffer();
		NRemaster::Rendering::SFrame CurrentFrame() const;
#ifdef _WIN32
		bool CreateGraphics();
		void ReleaseGraphics();
		bool CreateFrameTexture();
		void ResolveHardwareFrame() const;
		void UseSoftwareFrame();
		bool CaptureHardwareFrame(NXBasics::CBitmap* bitmap);
		ID3D11ShaderResourceView* ConvertHardwareBitmap(NXBasics::CBitmap* bitmap, bool hud);
		bool ResizeTarget();
		bool Draw(const NRemaster::Rendering::SFrame& frame, const NRemaster::Rendering::SViewport& area) override;
		bool DrawHud(ID3D11ShaderResourceView* image, const NRemaster::Rendering::SPlane& hud, const NRemaster::Rendering::SViewport& area);
		void DrawRenderInfo(const RECT& area, bool hardwareWorld, bool showHud, bool hardwareHud);
		bool mHasWindowedPlacement = false;
		RECT mWindowedRectangle{ };
#else
		// SDL always presents the CPU frame. It has no separate hardware copy.
		void ResolveHardwareFrame() const
		{
		}

		void UseSoftwareFrame()
		{
		}

		bool CaptureHardwareFrame(NXBasics::CBitmap*)
		{

			return false;
		}

#endif
		TWindowHandle mWindowHandle = nullptr;
		std::int32_t mWidth = 0;
		std::int32_t mHeight = 0;
		std::int32_t mDepth = 0;
		bool mFullscreen;
		std::uint32_t* mPixels = nullptr;
		SGraphics* mGraphics = nullptr;
		// Both HUD roots are borrowed from the GUI. Virtual views share their root's coverage format.
		NXBasics::CBitmap* mHudBitmap = nullptr;
		NXBasics::CBitmap* mHudScratchBitmap = nullptr;
		NXBasics::CBitmap* mWorldComposition = nullptr;
		NXBasics::CBitmap* mMainWorldBitmap = nullptr;
#ifdef _WIN32
		NXBasics::CBitmap* mHardwareFrameBitmap = nullptr;
		bool mHardwareFrame = false;
#endif
		NXBasics::CBitmap* mVideoFrame = nullptr;
		bool mVideoActive = false;
		bool mPresentHud = false;
		void* mMainWorldElement = nullptr;
		std::int32_t mHudWidth = 0;
		std::int32_t mHudHeight = 0;
	};
}