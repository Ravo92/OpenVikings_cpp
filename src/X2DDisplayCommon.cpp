#include "X2DDisplay.h"
#include "X2DApplication.h"
#include "XBitmap.h"
#include "XCrtFileAccess.h"
#include "render/SpriteSubmission.h"

namespace
{
	int ScaleCoordinate(int value, int numerator, int denominator)
	{
		if (denominator <= 0)
			return -1;

		const auto product = static_cast<std::int64_t>(value) * numerator;

		return static_cast<int>((product + (product < 0 ? -denominator : denominator) / 2) / denominator);
	}

	std::uint32_t ExtractChannel(std::uint32_t pixel, std::uint32_t mask)
	{
		if (mask == 0)
			return 0;

		while ((mask & 1) == 0)
		{
			mask >>= 1;
			pixel >>= 1;
		}

		return static_cast<std::uint32_t>(static_cast<std::uint64_t>(pixel & mask) * 255 / mask);
	}

}

namespace NXSys2DApp
{
	NRemaster::Rendering::SFrame CDisplay::CurrentFrame() const
	{
		NRemaster::Rendering::SFrame frame;
		frame.video = mVideoActive;
		frame.world = { mPixels, mWidth, mHeight, static_cast<std::size_t>(mWidth) };

		if (mVideoActive)
		{
			frame.world = { static_cast<const std::uint32_t*>(mVideoFrame->GetUnclippedPixelPtr(0, 0)),
				            mVideoFrame->GetRectangle().width, mVideoFrame->GetRectangle().height, mVideoFrame->mRowPixelCount };
		}
		else if (mPresentHud && mHudBitmap)
		{
			frame.hud = { mHudBitmap->mTrueColorMemory, mHudWidth, mHudHeight, mHudBitmap->mRowPixelCount };
		}

		return frame;
	}

	CDisplay::CDisplay(bool fullscreen) : mFullscreen(fullscreen)
	{
	}

	CDisplay::~CDisplay()
	{
		DisableHud();
		ShutDown();
	}

	// The display owns the persistent XRGB frame. Keep the existing frame if a
	// resize fails, and leave the platform window and presentation device intact.
	bool CDisplay::ResizeFrameBuffer(std::int32_t width, std::int32_t height, std::int32_t depth)
	{
		const auto bytes = static_cast<std::size_t>(width) * height * sizeof(*mPixels);
		auto* pixels = static_cast<std::uint32_t*>(NXBasics::Runtime_Allocate(bytes));

		if (!pixels)
			return false;

		std::memset(pixels, 0, bytes);
		NXBasics::Runtime_Free(mPixels);
		mPixels = pixels;
		mWidth = width;
		mHeight = height;
		mDepth = depth;

		return true;
	}

	void CDisplay::ReleaseFrameBuffer()
	{
		delete mVideoFrame;
		mVideoFrame = nullptr;
		mVideoActive = mPresentHud = false;
		NXBasics::Runtime_Free(mPixels);
		mPixels = nullptr;
	}

	bool CDisplay::ConfigureHud(std::int32_t& width, std::int32_t& height)
	{
		DisableHud();
		const int logicalWidth = ScaleCoordinate(width, 768, height);

		if (!IsSupportedMode(logicalWidth, 768, 32))
			return false;

		void* memory = NXBasics::Runtime_AllocateWithNewHandler(sizeof(NXBasics::CBitmap));

		if (memory == nullptr)
			return false;

		mWorldComposition = ::new (memory) NXBasics::CBitmap(width, height, 2);
		mHudHeight = 768;
		mHudWidth = logicalWidth;
		width = mHudWidth;
		height = mHudHeight;

		return true;
	}

	void CDisplay::DisableHud()
	{
		if (mHudBitmap != nullptr)
			NRemaster::Rendering::PrepareCpuAccess(nullptr, "hud_change");

		mPresentHud = false;
		SetHudBitmap(nullptr);
		SetHudScratchBitmap(nullptr);
		mMainWorldElement = nullptr;
		mMainWorldBitmap = nullptr;
		mHudWidth = mHudHeight = 0;
		delete mWorldComposition;
		mWorldComposition = nullptr;
	}

	bool IsRemasterHudBitmap(const NXBasics::CBitmap* bitmap)
	{
		const auto* application = CApplication::sTheObjectPtr;
		const auto* display = application != nullptr ? application->GetDisplay() : nullptr;

		return display != nullptr && display->IsHudBitmap(bitmap);
	}

	bool CDisplay::IsHudBitmap(const NXBasics::CBitmap* bitmap) const
	{
		if (mHudBitmap == nullptr || bitmap == nullptr)
			return false;

		while (bitmap->GetSourceBitmap() != nullptr)
			bitmap = bitmap->GetSourceBitmap();

		return bitmap == mHudBitmap || bitmap == mHudScratchBitmap;
	}

	bool CDisplay::IsMainWorldBitmap(const NXBasics::CBitmap* bitmap) const
	{
		while (bitmap != nullptr)
		{
			if (bitmap == mMainWorldBitmap || bitmap == mWorldComposition)
				return true;

			bitmap = bitmap->GetSourceBitmap();
		}

		return false;
	}

	NXBasics::SPoint CDisplay::ClientToGame(NXBasics::SPoint point) const
	{
		const auto area = GetPresentationViewport();

		if (area.width <= 0 || area.height <= 0)
			return { };

		const auto mapAxis = [](int coordinate, int origin, int extent, int logicalSize)
		{
			const int position = (std::clamp)(coordinate, origin, origin + extent) - origin;

			// A downscaled viewport can skip the last few HUD pixels.

			if (position > 0 && position >= extent - 1)
				return logicalSize - 1;

			return (std::min)(ScaleCoordinate(position, logicalSize, extent), logicalSize - 1);
		};

		return { mapAxis(point.x, area.x, area.width, mHudWidth > 0 ? mHudWidth : mWidth),
			     mapAxis(point.y, area.y, area.height, mHudHeight > 0 ? mHudHeight : mHeight) };
	}

	NXBasics::SPoint CDisplay::GameToClient(NXBasics::SPoint point) const
	{
		const auto area = GetPresentationViewport();

		if (area.width <= 0 || area.height <= 0)
			return { };

		// Rectangle edges can reach the exclusive right and bottom bounds.

		return { area.x + ScaleCoordinate(point.x, area.width, mHudWidth > 0 ? mHudWidth : mWidth),
			     area.y + ScaleCoordinate(point.y, area.height, mHudHeight > 0 ? mHudHeight : mHeight) };
	}

	void CDisplay::HudToWorld(std::int32_t* point) const
	{
		if (mHudWidth <= 0 || mHudHeight <= 0)
		{

			return;
		}

		point[0] = ScaleCoordinate(point[0], mWidth, mHudWidth);
		point[1] = ScaleCoordinate(point[1], mHeight, mHudHeight);
	}

	void CDisplay::WorldToHud(std::int32_t* point) const
	{
		if (mHudWidth <= 0 || mHudHeight <= 0)
		{

			return;
		}

		point[0] = ScaleCoordinate(point[0], mHudWidth, mWidth);
		point[1] = ScaleCoordinate(point[1], mHudHeight, mHeight);
	}

	void CDisplay::CompositeHudImage(const NXBasics::CBitmap* source, NXBasics::CBitmap* destination, std::int32_t x, std::int32_t y)
	{
		if (source == nullptr || destination == nullptr || source->mDepth != 2 || destination->mDepth != 2)
		{

			return;
		}

		if (NRemaster::Rendering::HasHardwareSprites && NRemaster::Rendering::TryDrawHardwareBitmapImage(source, destination, x, y, NRemaster::Rendering::EBitmapImageMode::Composite))
		{

			return;
		}

		NRemaster::Rendering::PrepareCpuAccess(source, __FUNCTION__);
		NRemaster::Rendering::PrepareCpuAccess(destination, __FUNCTION__);

		for (int row = 0; row < source->mRectangle.height; ++row)
		{
			for (int column = 0; column < source->mRectangle.width; ++column)
			{
				const int dx = x + column, dy = y + row;

				if (dx < 0 || dy < 0 || dx >= destination->mRectangle.width || dy >= destination->mRectangle.height)
					continue;

				const auto foreground = source->mTrueColorMemory[static_cast<std::size_t>(row) * source->mRowPixelCount + column];
				auto& background = destination->mTrueColorMemory[static_cast<std::size_t>(dy) * destination->mRowPixelCount + dx];
				CompositeHudPixel(background, foreground);
			}
		}
	}

	void CDisplay::CopyCompositedFrame(NXBasics::CBitmap* bitmap) const
	{
		if (!mPixels || bitmap == nullptr || bitmap->mDepth != 2 || bitmap->mRectangle.width != mWidth || bitmap->mRectangle.height != mHeight)
		{

			return;
		}

		ResolveHardwareFrame();
		NRemaster::Rendering::PrepareCpuAccess(bitmap, __FUNCTION__);

		const auto hud = CurrentFrame().hud;
		const bool showHud = hud.Valid();

		if (showHud)
			NRemaster::Rendering::PrepareCpuAccess(mHudBitmap, __FUNCTION__);

		const NRemaster::Rendering::SViewport target{ 0, 0, mWidth, mHeight };
		const bool pointFilter = target.IntegerScale(hud.width, hud.height);

		for (int y = 0; y < mHeight; ++y)
		{
			for (int x = 0; x < mWidth; ++x)
			{
				const auto background = mPixels[static_cast<std::size_t>(y) * mWidth + x];
				auto result = background & 0x00FFFFFF;

				if (showHud)
				{
					const double u = (x + 0.5) * hud.width / mWidth - 0.5;
					const double v = (y + 0.5) * hud.height / mHeight - 0.5;
					const int ix = u < 0 ? -1 : static_cast<int>(u), iy = v < 0 ? -1 : static_cast<int>(v);
					const auto sample = [&hud](int sx, int sy)
					{
						const auto row = static_cast<std::size_t>((std::clamp)(sy, 0, hud.height - 1));

						return hud.pixels[row * hud.pitch + (std::clamp)(sx, 0, hud.width - 1)];
					};
					const auto p00 = sample(ix, iy), p10 = sample(ix + 1, iy), p01 = sample(ix, iy + 1), p11 = sample(ix + 1, iy + 1);
					const auto channel = [&](int shift)
					{
						if (pointFilter)
							return static_cast<double>((sample(static_cast<int>(u + 0.5), static_cast<int>(v + 0.5)) >> shift) & 255u);

						const double fx = u - ix, fy = v - iy;

						return ((p00 >> shift) & 255u) * (1 - fx) * (1 - fy) + ((p10 >> shift) & 255u) * fx * (1 - fy) + ((p01 >> shift) & 255u) * (1 - fx) * fy + ((p11 >> shift) & 255u) * fx * fy;
					};
					const double inverse = channel(24) / 255.0;
					result = 0;

					for (int shift = 0; shift < 24; shift += 8)
					{
						result |= static_cast<std::uint32_t>((std::min)(255.0, channel(shift) + ((background >> shift) & 255u) * inverse) + 0.5) << shift;
					}
				}

				bitmap->mTrueColorMemory[static_cast<std::size_t>(y) * bitmap->mRowPixelCount + x] = result;
			}
		}
	}

	bool CDisplay::IsSupportedMode(std::uint32_t width, std::uint32_t height, std::uint32_t depth)
	{

		// Zooming out doubles both scroll surfaces along each axis. Keep the
		// doubled dimensions representable by the 16384-wide texture backend.
		constexpr std::uint32_t maxZoomedDimension = 16384;

		return width > 0 && height > 0 && width <= maxZoomedDimension / 2 && height <= maxZoomedDimension / 2 && depth == 32;
	}

	// Replaces Windows 0047B9CE..0047C21E; bitmap origin does not affect placement.
	void CDisplay::BitmapToScreen(NXBasics::CBitmap* bitmap, std::int32_t x, std::int32_t y)
	{
		if (bitmap == nullptr || mPixels == nullptr)
			return;

		if (IsHudBitmap(bitmap))
			return;

		mVideoActive = false;
		// Loading screens can still update after the next desktop has been created.
		const bool worldFrame = bitmap == mWorldComposition;
		mPresentHud = worldFrame;

		if (worldFrame && x == 0 && y == 0 && CaptureHardwareFrame(bitmap))
		{

			return;
		}

		UseSoftwareFrame();
		bitmap->BlitToFrame(mPixels, mWidth, mHeight, x, y);
	}

	// Both Bink and DirectShow supply packed RGB frames at the movie resolution.
	bool CDisplay::VideoFrameToScreen(const void* pixels, std::int32_t pitch, std::int32_t width, std::int32_t height, std::uint32_t bits, std::uint32_t redMask, std::uint32_t greenMask, std::uint32_t blueMask)
	{
		if (mPixels == nullptr || pixels == nullptr || !IsSupportedMode(width, height, 32) || (bits != 16 && bits != 24 && bits != 32) || redMask == 0 || greenMask == 0 || blueMask == 0)
			return false;

		UseSoftwareFrame();

		if (mVideoFrame == nullptr || mVideoFrame->GetRectangle().width != width || mVideoFrame->GetRectangle().height != height)
		{
			void* memory = NXBasics::Runtime_AllocateWithNewHandler(sizeof(NXBasics::CBitmap));

			if (memory == nullptr)
				return false;

			auto* frame = ::new (memory) NXBasics::CBitmap(width, height, 2);
			delete mVideoFrame;
			mVideoFrame = frame;
		}
		// The presentation backend scales the decoded frame once at its source resolution.

		for (int row = 0; row < height; ++row)
		{
			const auto* source = static_cast<const std::uint8_t*>(pixels) + static_cast<std::ptrdiff_t>(row) * pitch;
			auto* destination = static_cast<std::uint32_t*>(mVideoFrame->GetUnclippedPixelPtr(0, row));

			for (int column = 0; column < width; ++column)
			{
				std::uint32_t pixel = 0;
				std::memcpy(&pixel, source + column * (bits / 8), bits / 8);
				destination[column] = (ExtractChannel(pixel, redMask) << 16) | (ExtractChannel(pixel, greenMask) << 8) | ExtractChannel(pixel, blueMask);
			}
		}

		mVideoActive = true;

		return true;
	}
}