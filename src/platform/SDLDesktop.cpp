#include "SDLDesktop.h"
#include "render/SDLFrameRenderer.h"

#include <memory>

namespace NRemaster::Platform
{
	namespace
	{
		struct FrameSize
		{
			int width, height;
			int inputWidth, inputHeight;
			bool video;
		};

		void MapMouse(SDL_Event& event, SDL_Window* window, SDL_Renderer* renderer, FrameSize frame)
		{
			float *x, *y;

			switch (event.type)
			{
				case SDL_EVENT_MOUSE_MOTION:
					x = &event.motion.x;
					y = &event.motion.y;
					break;
				case SDL_EVENT_MOUSE_BUTTON_DOWN:
				case SDL_EVENT_MOUSE_BUTTON_UP:
					x = &event.button.x;
					y = &event.button.y;
					break;
				case SDL_EVENT_MOUSE_WHEEL:
					x = &event.wheel.mouse_x;
					y = &event.wheel.mouse_y;
					break;
				default:
					return;
			}

			// Window units and drawable pixels can differ on high-density displays.
			int w, h, pixelsW, pixelsH;

			if (!SDL_GetWindowSize(window, &w, &h) || !SDL_GetRenderOutputSize(renderer, &pixelsW, &pixelsH) ||
			    w <= 0 || h <= 0 || pixelsW <= 0 || pixelsH <= 0)
			{

				return;
			}

			const auto area = Rendering::FitFrame(frame.width, frame.height, pixelsW, pixelsH, frame.video);
			const float sx = static_cast<float>(pixelsW) / w;
			const float sy = static_cast<float>(pixelsH) / h;
			*x = std::clamp((*x * sx - area.x) * frame.inputWidth / area.width, 0.f, float(frame.inputWidth - 1));
			*y = std::clamp((*y * sy - area.y) * frame.inputHeight / area.height, 0.f, float(frame.inputHeight - 1));

			if (event.type == SDL_EVENT_MOUSE_MOTION)
			{
				event.motion.xrel *= sx * frame.inputWidth / area.width;
				event.motion.yrel *= sy * frame.inputHeight / area.height;
			}
		}

		bool RunWindow(const char* title, int width, int height, ISDLApplication& application)
		{
			std::unique_ptr<SDL_Window, decltype(&SDL_DestroyWindow)> window(SDL_CreateWindow(title, width, height, SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY), SDL_DestroyWindow);

			if (!window || !SDL_StartTextInput(window.get()))
				return false;

			std::unique_ptr<SDL_Renderer, decltype(&SDL_DestroyRenderer)> renderer(SDL_CreateRenderer(window.get(), nullptr), SDL_DestroyRenderer);

			if (!renderer)
				return false;

			Rendering::CSDLFrameRenderer presenter(*renderer);
			const bool vsync = SDL_SetRenderVSync(renderer.get(), 1);
			FrameSize size{ width, height, width, height, false };

			for (;;)
			{
				const auto start = SDL_GetTicksNS();
				SDL_Event event;

				while (SDL_PollEvent(&event))
				{
					if (event.type == SDL_EVENT_QUIT || event.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED)
						return true;

					if ((event.type == SDL_EVENT_KEY_DOWN || event.type == SDL_EVENT_KEY_UP) &&
					    (event.key.key == SDLK_F11 || (event.key.key == SDLK_RETURN && (event.key.mod & SDL_KMOD_ALT))))
					{
						const bool fullscreen = (SDL_GetWindowFlags(window.get()) & SDL_WINDOW_FULLSCREEN) != 0;

						if (event.type == SDL_EVENT_KEY_DOWN && !event.key.repeat && !SDL_SetWindowFullscreen(window.get(), !fullscreen))
							SDL_Log("Fullscreen toggle failed: %s", SDL_GetError());

						continue;
					}

					MapMouse(event, window.get(), renderer.get(), size);

					if (!application.OnEvent(event))
						return true;
				}

				const auto flags = SDL_GetWindowFlags(window.get());

				if (flags & SDL_WINDOW_MINIMIZED)
				{
					SDL_WaitEventTimeout(nullptr, 100);
					continue;
				}

				Rendering::SFrame frame;

				if (!application.NextFrame((flags & SDL_WINDOW_INPUT_FOCUS) != 0, frame))
					return true;

				if (!presenter.Present(frame))
				{

					return false;
				}

				const auto& input = !frame.video && frame.hud.Valid() ? frame.hud : frame.world;
				size = { frame.world.width, frame.world.height, input.width, input.height, frame.video };

				const auto elapsed = SDL_GetTicksNS() - start;

				if (!vsync && elapsed < SDL_NS_PER_SECOND / 60)
					SDL_DelayNS(SDL_NS_PER_SECOND / 60 - elapsed);
			}
		}
	}

	bool RunDesktop(const char* title, int width, int height, ISDLApplication& application)
	{
		if (!SDL_InitSubSystem(SDL_INIT_VIDEO))
			return false;

		const bool success = RunWindow(title, width, height, application);
		SDL_QuitSubSystem(SDL_INIT_VIDEO);

		return success;
	}
}