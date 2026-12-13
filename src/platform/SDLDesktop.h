#pragma once

#include "render/FrameRenderer.h"
#include <SDL3/SDL.h>

namespace NRemaster::Platform
{
	class ISDLApplication
	{
	  public:
		virtual ~ISDLApplication() = default;

		// Return false from either callback for a clean exit. Mouse positions
		// are clamped to HUD pixels, or world pixels when no HUD is drawn.
		virtual bool OnEvent(const SDL_Event& event) = 0;
		// The application retains the frame storage until the next callback.
		virtual bool NextFrame(bool focused, Rendering::SFrame& frame) = 0;
	};

	bool RunDesktop(const char* title, int width, int height, ISDLApplication& application);
}