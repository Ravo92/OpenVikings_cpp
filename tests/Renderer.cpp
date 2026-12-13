#include "render/SDLFrameRenderer.h"
#include "render/Hud.h"
#include <cstdio>
#include <cstdlib>

using namespace NRemaster::Rendering;

static void Check(bool success, int line)
{
	if (!success)
	{
		std::fprintf(stderr, "Renderer check failed at %d: %s\n", line, SDL_GetError());
		std::exit(1);
	}
}
#define CHECK(condition) Check((condition), __LINE__)

int main()
{
	const std::uint32_t palette[] = { 0, 0x112233, 0x445566 };
	const std::uint8_t indexed[] = { 0, 1, 0, 0, 2, 0 };
	const std::uint16_t high[] = { 2, 1 };
	std::uint32_t buffer[4]{};
	BlitBitmap(buffer, 2, 2, -1, 0, indexed, 2, 2, 3, 1, palette);
	CHECK(buffer[0] == palette[1] && buffer[2] == palette[2]);
	BlitBitmap(buffer, 2, 2, 1, -1, high, 1, 2, 1, 2, palette);
	CHECK(buffer[1] == palette[1] && buffer[3] == 0);
	BlitBitmap(buffer, 2, 2, 0, 1, palette + 1, 2, 1, 2, 4, nullptr);
	CHECK(buffer[2] == palette[1] && buffer[3] == palette[2]);
	const auto area = FitFrame(800, 600, 1920, 1080, false);
	CHECK(area.x == 240 && area.width == 1440 && !area.IntegerScale(800, 600));
	CHECK(FitFrame(4, 3, 8, 8, false).IntegerScale(4, 3));
	CHECK(FitFrame(4, 3, 0, 0, false).width == 0);

	std::unique_ptr<SDL_Surface, decltype(&SDL_DestroySurface)> surface(
		SDL_CreateSurface(8, 8, SDL_PIXELFORMAT_XRGB8888), SDL_DestroySurface);
	CHECK(surface != nullptr);
	std::unique_ptr<SDL_Renderer, decltype(&SDL_DestroyRenderer)> renderer(
		SDL_CreateSoftwareRenderer(surface.get()), SDL_DestroyRenderer);
	CHECK(renderer != nullptr);
	CSDLFrameRenderer backend(*renderer);
	IFrameRenderer& output = backend;
	const std::uint32_t world[] = { 0x0000ff, 0x00ff00, 0, 0xff0000, 0x808080, 0 };
	const std::uint32_t hud[] = { 0xff000000, 0x00ff0000, 0x80000040, 0xff000000 };
	auto pixel = [&](int x, int y) {
		CHECK(SDL_FlushRenderer(renderer.get()));
		auto* row = static_cast<std::uint8_t*>(surface->pixels) + y * surface->pitch;
		return reinterpret_cast<std::uint32_t*>(row)[x] & 0xffffffu;
	};
	SFrame frame{ { world, 2, 2, 3 }, { hud, 2, 2, 2 } };
	CHECK(output.Render(frame, 8, 8));
	CHECK(pixel(1, 1) == 0xff && pixel(6, 1) == 0xff0000);
	auto blended = world[3];
	NXSys2DApp::CompositeHudPixel(blended, hud[2]);
	CHECK(pixel(1, 6) == blended);
	CHECK(pixel(6, 6) == 0x808080);
	frame.world.height = 1;
	CHECK(output.Render(frame, 8, 8));
	CHECK(pixel(0, 0) == 0 && pixel(0, 2) == 0xff);
	frame.video = true;
	CHECK(output.Render(frame, 8, 8));
	CHECK(pixel(0, 0) == 0xff && pixel(7, 7) == 0x00ff00);
	frame.world.pitch = 1;
	CHECK(!output.Render(frame, 8, 8));
}
