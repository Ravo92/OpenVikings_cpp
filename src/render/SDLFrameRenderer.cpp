#include "SDLFrameRenderer.h"

namespace NRemaster::Rendering
{
	bool CSDLFrameRenderer::Upload(Texture& texture, const SPlane& plane, bool hud, bool nearest)
	{
		if (!texture || texture->w != plane.width || texture->h != plane.height)
		{
			texture.reset(SDL_CreateTexture(mRenderer, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STREAMING, plane.width, plane.height));

			if (!texture)
				return false;
		}

		if (!SDL_SetTextureBlendMode(texture.get(), hud ? SDL_BLENDMODE_BLEND_PREMULTIPLIED : SDL_BLENDMODE_NONE) ||
		    !SDL_SetTextureScaleMode(texture.get(), nearest ? SDL_SCALEMODE_NEAREST : SDL_SCALEMODE_LINEAR))
			return false;

		void* memory;
		int pitch;

		if (!SDL_LockTexture(texture.get(), nullptr, &memory, &pitch))
			return false;

		for (int y = 0; y < plane.height; ++y)
		{
			auto* destination = reinterpret_cast<std::uint32_t*>(static_cast<std::uint8_t*>(memory) + static_cast<std::size_t>(y) * pitch);
			const auto* source = plane.pixels + y * plane.pitch;

			if (hud)
			{
				for (int x = 0; x < plane.width; ++x)
				{
					destination[x] = source[x] ^ 0xff000000u;
				}
			}
			else
			{
				std::memcpy(destination, source, static_cast<std::size_t>(plane.width) * 4);
			}
		}

		SDL_UnlockTexture(texture.get());

		return true;
	}

	bool CSDLFrameRenderer::Draw(const SFrame& frame, const SViewport& area)
	{
		const SDL_FRect destination{ static_cast<float>(area.x), static_cast<float>(area.y),
		                             static_cast<float>(area.width), static_cast<float>(area.height) };

		if (!Upload(mWorld, frame.world, false, !frame.video && area.IntegerScale(frame.world.width, frame.world.height)) ||
		    !SDL_SetRenderDrawColor(mRenderer, 0, 0, 0, 255) || !SDL_RenderClear(mRenderer) ||
		    !SDL_RenderTexture(mRenderer, mWorld.get(), nullptr, &destination))
			return false;

		return !frame.hud.pixels || (Upload(mHud, frame.hud, true, area.IntegerScale(frame.hud.width, frame.hud.height)) &&
		                             SDL_RenderTexture(mRenderer, mHud.get(), nullptr, &destination));
	}

	bool CSDLFrameRenderer::Present(const SFrame& frame)
	{
		int width, height;

		return SDL_GetRenderOutputSize(mRenderer, &width, &height) && Render(frame, width, height) && SDL_RenderPresent(mRenderer);
	}
}