#pragma once

#include "XMKeyManager.h"
#include <SDL3/SDL.h>

namespace NRemaster::Platform
{
	class CSDLKeyboard
	{
	  public:
		void HandleEvent(const SDL_Event& event, NXSysKeyManager::CKeyManager& keys);
		static bool IsPressed(std::uint32_t virtualKey);

	  private:
		bool mComposing = false;
	};
}