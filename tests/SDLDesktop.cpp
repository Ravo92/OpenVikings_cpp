#include "platform/SDLDesktop.h"

#include <cstdlib>

namespace
{
	void Check(bool condition)
	{
		if (!condition)
		{
			SDL_Log("SDL desktop test failed on frame or input check. SDL error: %s", SDL_GetError());
			std::abort();
		}
	}

	class TestApplication final : public NRemaster::Platform::ISDLApplication
	{
	  public:
		bool OnEvent(const SDL_Event& event) override
		{
			if (event.type == SDL_EVENT_MOUSE_BUTTON_DOWN)
			{
				Check(event.button.x == 50 && event.button.y == 50);
				++events;
			}

			if (event.type == SDL_EVENT_MOUSE_WHEEL)
			{
				Check(event.wheel.mouse_x == 0 && event.wheel.mouse_y == 99 && event.wheel.y == 4);
				++events;
			}

			if (event.type == SDL_EVENT_MOUSE_BUTTON_UP)
			{
				Check(event.button.x == 50 && event.button.y == 150);
				++events;
			}

			return true;
		}

		bool NextFrame(bool, NRemaster::Rendering::SFrame& frame) override
		{
			frame.world = { pixels, 400, 300, 400 };
			frame.hud = { pixels, 200, 100, 400 };
			SDL_Event event{ };

			switch (frames++)
			{
				case 0:
					// World fits at (200,0) to (1000,600). HUD fills the same area.
					event.type = SDL_EVENT_MOUSE_BUTTON_DOWN;
					event.button.x = 400;
					event.button.y = 300;
					Check(SDL_PushEvent(&event));
					event = { };
					event.type = SDL_EVENT_MOUSE_WHEEL;
					event.wheel.mouse_y = 599;
					event.wheel.y = 4;
					Check(SDL_PushEvent(&event));
					return true;
				case 1:
					Check(events == 2);
					frame.video = true;
					event.type = SDL_EVENT_MOUSE_BUTTON_UP;
					event.button.x = 150;
					event.button.y = 300;
					Check(SDL_PushEvent(&event));
					return true;
				default:

					return false;
			}
		}

		int frames = 0, events = 0;
		std::uint32_t pixels[400 * 300]{ };
	};
}

int main()
{
	Check(SDL_SetHintWithPriority(SDL_HINT_VIDEO_DRIVER, "dummy", SDL_HINT_OVERRIDE));
	static TestApplication application;
	Check(NRemaster::Platform::RunDesktop("test", 1200, 600, application));
	Check(application.frames == 3 && application.events == 3);
}