#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace NRemaster::Rendering
{
	// Borrowed for one draw. Pitch is measured in pixels, including row padding.
	// World is XRGB. HUD is premultiplied RGB with inverse coverage in the high byte.
	struct SPlane
	{
		const std::uint32_t* pixels = nullptr;
		int width = 0, height = 0;
		std::size_t pitch = 0;

		bool Valid() const
		{

			return pixels && width > 0 && height > 0 && pitch >= static_cast<std::size_t>(width);
		}
	};

	struct SFrame
	{
		SPlane world;
		SPlane hud;
		bool video = false;
	};

	struct SViewport
	{
		int x, y, width, height;

		bool IntegerScale(int w, int h) const
		{

			return w > 0 && h > 0 && width >= w && height >= h &&
			       width % w == 0 && height % h == 0 && width / w == height / h;
		}
	};

	inline SViewport FitFrame(int width, int height, int targetWidth, int targetHeight, bool video)
	{
		if (width <= 0 || height <= 0 || targetWidth <= 0 || targetHeight <= 0)
			return { };

		if (video)
			return { 0, 0, targetWidth, targetHeight };

		std::int64_t w = targetWidth, h = w * height / width;

		if (h > targetHeight)
		{
			h = targetHeight;
			w = h * width / height;
		}

		const int outWidth = (std::max)(1, static_cast<int>(w));
		const int outHeight = (std::max)(1, static_cast<int>(h));

		return { (targetWidth - outWidth) / 2, (targetHeight - outHeight) / 2, outWidth, outHeight };
	}

	class IFrameRenderer
	{
	  public:
		virtual ~IFrameRenderer() = default;

		bool Render(const SFrame& frame, int targetWidth, int targetHeight)
		{
			if (!frame.world.Valid() || targetWidth <= 0 || targetHeight <= 0)
				return false;

			const auto area = FitFrame(frame.world.width, frame.world.height, targetWidth, targetHeight, frame.video);
			const SPlane hud = frame.video ? SPlane{ } : frame.hud;

			if (hud.pixels && !hud.Valid())
				return false;

			return Draw({ frame.world, hud, frame.video }, area);
		}

	  private:
		virtual bool Draw(const SFrame& frame, const SViewport& area) = 0;
	};

	// Convert the original indexed, high-colour or true-colour bitmap into the
	// persistent software frame. The engine owns both conversion tables.
	inline void BlitBitmap(std::uint32_t* output, int width, int height, int x, int y, const void* pixels, int sourceWidth, int sourceHeight, std::size_t pitch, unsigned pixelBytes, const std::uint32_t* table)
	{
		if (!output || !pixels || sourceWidth <= 0 || sourceHeight <= 0 || pitch < static_cast<std::size_t>(sourceWidth))
			return;

		if (pixelBytes != 4 && (!table || (pixelBytes != 1 && pixelBytes != 2)))
			return;

		const int left = (std::max)(0, x), top = (std::max)(0, y);
		const auto right = (std::min<std::int64_t>)(width, static_cast<std::int64_t>(x) + sourceWidth);
		const auto bottom = (std::min<std::int64_t>)(height, static_cast<std::int64_t>(y) + sourceHeight);

		if (right <= left || bottom <= top)
		{

			return;
		}

		for (int row = top; row < bottom; ++row)
		{
			const auto offset = static_cast<std::size_t>(row - y) * pitch + (left - x);
			auto* destination = output + static_cast<std::size_t>(row) * width + left;

			if (pixelBytes == 4)
			{
				std::memcpy(destination, static_cast<const std::uint32_t*>(pixels) + offset, (right - left) * 4);
			}
			else
			{
				for (int i = 0; i < right - left; ++i)
				{
					destination[i] = table[pixelBytes == 1 ? static_cast<const std::uint8_t*>(pixels)[offset + i]
					                                       : static_cast<const std::uint16_t*>(pixels)[offset + i]];
				}
			}
		}
	}
}