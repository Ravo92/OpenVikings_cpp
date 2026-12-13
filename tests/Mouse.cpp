#include "XMMouseManager.h"
#include "XSystemMouseCursor.h"
#include <SDL3/SDL.h>
#include <cstdlib>

namespace
{
	void Check(bool condition)
	{
		if (!condition)
			std::abort();
	}

	void TestMouse()
	{
		using namespace NXSysMouseManager;
		CMouseManager mouse;
		SMouseMessage message{ };
		auto read = [&]
		{
			mouse.GetNewMouseMessage(message);

			return message.flags;
		};
		auto button = [&](Uint32 type, Uint8 id, Uint64 ms)
		{
			SDL_Event event{ };
			event.type = type;
			event.button.button = id;
			event.button.timestamp = SDL_MS_TO_NS(ms);
			event.button.x = 24;
			event.button.y = 17;
			mouse.HandleMouseEvent(event);
		};
		Check(CMouseManager::sTheObjectPtr == &mouse && !mouse.IsAnyButtonDown());
		button(SDL_EVENT_MOUSE_BUTTON_DOWN, SDL_BUTTON_LEFT, 100);
		Check(read() == 0x005 && mouse.IsLeftButtonDown());
		Check(message.mouseX == 24 && message.mouseY == 17 && message.deltaX == 24);
		const auto first = mouse.GetInputMessageTime();
		button(SDL_EVENT_MOUSE_BUTTON_UP, SDL_BUTTON_LEFT, 120);
		button(SDL_EVENT_MOUSE_BUTTON_DOWN, SDL_BUTTON_LEFT, 499);
		Check(read() == 0x10C && mouse.GetInputMessageTime() - first == 399);
		Check(read() == 0);

		button(SDL_EVENT_MOUSE_BUTTON_UP, SDL_BUTTON_LEFT, 520);
		button(SDL_EVENT_MOUSE_BUTTON_DOWN, SDL_BUTTON_LEFT, 600);
		button(SDL_EVENT_MOUSE_BUTTON_UP, SDL_BUTTON_LEFT, 700);
		button(SDL_EVENT_MOUSE_BUTTON_DOWN, SDL_BUTTON_LEFT, 1000);
		Check(read() == 0x00C);
		button(SDL_EVENT_MOUSE_BUTTON_DOWN, SDL_BUTTON_RIGHT, 1001);
		button(SDL_EVENT_MOUSE_BUTTON_DOWN, SDL_BUTTON_MIDDLE, 1002);
		Check(read() == 0x050 && mouse.IsMiddleButtonDown());
		mouse.Callback_WindowActivationChanged(false);
		Check(read() == 0x0A8 && !mouse.IsAnyButtonDown());
		button(SDL_EVENT_MOUSE_BUTTON_DOWN, SDL_BUTTON_LEFT, 1100);
		Check(read() == 0);
		mouse.Callback_WindowActivationChanged(true);

		SDL_Event event{ };
		event.type = SDL_EVENT_MOUSE_WHEEL;
		event.wheel.y = .25f;
		event.wheel.direction = SDL_MOUSEWHEEL_FLIPPED;
		mouse.HandleMouseEvent(event);
		mouse.HandleMouseEvent(event);
		Check(read() == 0x002 && message.wheelDelta == -60);

		mouse.SetPositionOverrideCallback([]
		                                  {

			                                  return true;
		                                  });
		Check(mouse.IsPositionOverridden());
		event = { };
		event.type = SDL_EVENT_MOUSE_MOTION;
		event.motion.xrel = 2.5f;
		event.motion.yrel = -3.5f;
		mouse.HandleMouseEvent(event);
		mouse.HandleMouseEvent(event);
		Check(read() == 0x001 && message.deltaX == 5 && message.deltaY == -7);
		Check(message.mouseX == 24 && message.mouseY == 17);
		mouse.SetPositionOverrideCallback(nullptr);
		Check(!mouse.IsPositionOverridden());
		event.motion.x = 14;
		event.motion.y = 40;
		mouse.HandleMouseEvent(event);
		Check(read() == 0x001 && message.deltaX == -10 && message.deltaY == 23);
		Check(read() == 0);
	}
}

int main()
{
	SDL_SetHint(SDL_HINT_VIDEO_DRIVER, "dummy");
	Check(SDL_Init(SDL_INIT_VIDEO));
	TestMouse();
	Check(!NXSysMouseManager::CMouseManager::sTheObjectPtr);
	SDL_Quit();
}