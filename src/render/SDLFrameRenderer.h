#pragma once

#include "FrameRenderer.h"
#include <SDL3/SDL.h>
#include <memory>

namespace NRemaster::Rendering
{
	// The renderer is borrowed and must outlive the textures held here.
	class CSDLFrameRenderer final : public IFrameRenderer
	{
	  public:
		explicit CSDLFrameRenderer(SDL_Renderer& renderer) : mRenderer(&renderer)
		{
		}

		bool Present(const SFrame& frame);

	  private:
		using Texture = std::unique_ptr<SDL_Texture, decltype(&SDL_DestroyTexture)>;
		bool Draw(const SFrame& frame, const SViewport& area) override;
		bool Upload(Texture& texture, const SPlane& plane, bool hud, bool nearest);
		SDL_Renderer* mRenderer;
		Texture mWorld{ nullptr, SDL_DestroyTexture }, mHud{ nullptr, SDL_DestroyTexture };
	};
}