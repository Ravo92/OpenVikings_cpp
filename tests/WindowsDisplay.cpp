#include "X2DDisplay.h"
#include "XBitmap.h"
#include "XSystemManager.h"
#include <cstdio>

int main()
{
	NXBasics::CXBSystemManager system;
	auto* window = CreateWindowExW(0, L"STATIC", L"OpenVikings display test", WS_POPUP | WS_VISIBLE, 0, 0, 640, 480, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);

	if (!window)
		return 1;

	{
		NXSys2DApp::CDisplay display(false);

		if (!display.StartUp(window, 320, 200, 32))
			return 2;

		NXBasics::CBitmap source(320, 200, 2), capture(320, 200, 2);
		source.Fill(0x00123456u);
		display.BitmapToScreen(&source, 0, 0);
		display.Update();
		display.CopyCompositedFrame(&capture);

		if (capture.Draw_GetPixel_Long(319, 199) != 0x00123456u)
			return 3;

		const auto area = display.GetPresentationViewport();
		const auto w = area.width, h = area.height;

		if (w <= 0 || h <= 0 || w * 200 != h * 320)
			return 4;

		const auto first = display.ClientToGame({ area.x - 1, area.y - 1 });
		const auto last = display.ClientToGame({ area.x + w, area.y + h });
		const auto center = display.GameToClient({ 160, 100 });

		if (first.x != 0 || first.y != 0 || last.x != 319 || last.y != 199 ||
		    center.x != area.x + w / 2 || center.y != area.y + h / 2)
			return 8;

		int width = display.GetWidth(), height = display.GetHeight();

		if (!display.ConfigureHud(width, height))
			return 5;

		const auto bottom = display.GameToClient({ width, height });
		const auto hudLast = display.ClientToGame(bottom);

		if (bottom.x != area.x + w || bottom.y != area.y + h || hudLast.x != width - 1 || hudLast.y != height - 1)
			return 9;

		NXBasics::CBitmap hud(width, height, 2);
		hud.Fill(0x00654321u);
		display.SetHudBitmap(&hud);
		display.GetWorldComposition()->Fill(0u);
		display.BitmapToScreen(display.GetWorldComposition(), 0, 0);
		display.Update();
		display.CopyCompositedFrame(&capture);

		if (capture.Draw_GetPixel_Long(0, 0) != 0x00654321u)
			return 6;

		// During loading, a full-screen bitmap replaces the world and its HUD.
		display.BitmapToScreen(&source, 0, 0);
		display.Update();
		display.CopyCompositedFrame(&capture);

		if (capture.Draw_GetPixel_Long(0, 0) != 0x00123456u)
		{

			return 7;
		}

		display.DisableHud();
		std::printf("D3D11 viewport %d x %d, input mapping, bitmap and HUD capture OK\n", w, h);
	}
	DestroyWindow(window);
}