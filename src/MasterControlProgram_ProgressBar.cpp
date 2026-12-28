#include "C2EngineDisplayAccess.h"
#include "C2LanguageTools.h"
#include "GameProfile.h"
#include "MasterControlProgram.h"
#include "X2DApplication.h"
#include "XBitmap.h"
#include "XPicture.h"

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <new>
#include <thread>

namespace NC2LogicExternals
{
	// Original function: FUN_00401c12
	void __stdcall External_Misc_ProgressBar_Update()
	{
		NMasterControlProgram::CMasterControlProgram::sTheObjectPtr->ProgressBar_Update();
	}
}

namespace NMasterControlProgram
{
	namespace
	{
		using NXBasics::CBitmap;
		using NXBasics::SColorRGB;
		using NXBasics::SRectangle;

		CBitmap* LoadBackground(const char* fileName)
		{
			NXBasics::CPicture picture(fileName);
			auto* source = picture.GetBitmap();

			if (!source)
				return nullptr;

			const auto* app = NXSys2DApp::CApplication::sTheObjectPtr;
			const auto depth = NXBasics::ConvertBitsToTDepth(app->GetDisplayDepth());
			const auto& bounds = source->GetRectangle();
			CBitmap converted(bounds.width, bounds.height, depth);
			source->CopyIntoBitmap(&converted, 0, 0);

			auto* screen = new (std::nothrow) CBitmap(app->GetDisplayWidth(), app->GetDisplayHeight(), depth);

			if (screen)
				converted.CopyIntoBitmap_FitIn(screen);

			return screen;
		}

		void DrawIndicator(CBitmap& background, std::uint32_t step)
		{
			// Cultures 2 (004025EC) places a 90 x 8 bar twelve rows above the bottom at 600p.
			const bool cultures2 = NRemaster::gGameVariant == NRemaster::EGameVariant::Cultures2;
			const int sourceWidth = cultures2 ? 90 : 84;
			const int referenceHeight = cultures2 ? 600 : 768;
			const auto& area = background.GetRectangle();
			const auto scale = [&](int pixels)
			{

				return static_cast<int>((static_cast<std::int64_t>(pixels) * area.height + referenceHeight / 2) / referenceHeight);
			};
			const int width = (std::clamp)(scale(sourceWidth), 1, area.width);
			const int height = (std::max)(1, scale(cultures2 ? 8 : 4));
			const int bottom = scale(cultures2 ? 12 : 2);
			CBitmap bar(&background, SRectangle((area.width - width) / 2, area.height - bottom - height, width, height));
			bar.Fill(cultures2 ? SColorRGB(40, 40, 40) : SColorRGB(108, 100, 83));

			const auto position = static_cast<int>((step * 2u) % sourceWidth);

			for (int column = 0; column < width; ++column)
			{
				const int distance = std::abs(column * sourceWidth / width - position);

				if (distance > (cultures2 ? 15 : 7))
					continue;

				const auto intensity = static_cast<std::uint8_t>(255 - distance * 14);
				bar.Draw_VerticalLine(column, 0, height, SColorRGB(intensity, intensity, intensity));
			}

			if (!cultures2)
			{

				return;
			}

			const int border = (std::min)((std::min)(width, height) / 2, (std::max)(1, scale(1)));

			for (int inset = 0; inset < border; ++inset)
			{
				bar.Draw_Rectangle(SRectangle(inset, inset, width - inset * 2, height - inset * 2), SColorRGB(20, 20, 20));
			}
		}
	}

	// Original function: FUN_00402530
	void CMasterControlProgram::ProgressBar_Init(bool useTitleScreen)
	{
		ProgressBar_Exit();
		const char* pattern = useTitleScreen ? "data\\gui\\lang\\%s\\pictures\\titlescreen.bmp" : "data\\gui\\lang\\%s\\pictures\\loadscreen.bmp";
		char fileName[260];

		if (!NC2Logic::LanguageTool_GetFilename(pattern, fileName, false))
		{

			return;
		}

		mProgressBar = LoadBackground(fileName);

		if (mProgressBar)
			ProgressBar_PrintToScreen();
	}

	void CMasterControlProgram::PrepareLoadedTerrain(const char* stage)
	{
		if (!NC2E2::Display_PreloadGroundCaches(stage) || !mProgressBar)
		{

			return;
		}

		// Present the completed loading interval once, without incrementing
		// the original progress counter or repeating the progress-bar delay.
		auto* app = NXSys2DApp::CApplication::sTheObjectPtr;
		app->BitmapToScreen(mProgressBar, 0, 0);
		app->UpdateDisplay();
	}

	// Original function: FUN_00402620
	void CMasterControlProgram::ProgressBar_Exit()
	{
		delete mProgressBar;
		mProgressBar = nullptr;
		mProgressBarValue = 0;
	}

	// Original function: FUN_0040263d
	void CMasterControlProgram::ProgressBar_Update()
	{
		if (!mProgressBar)
		{

			return;
		}

		DrawIndicator(*mProgressBar, ++mProgressBarValue);
		ProgressBar_PrintToScreen();
	}

	// Original function: FUN_0040272c
	void CMasterControlProgram::ProgressBar_PrintToScreen()
	{
		auto* app = NXSys2DApp::CApplication::sTheObjectPtr;

		for (int iteration = 0; iteration < 4; ++iteration)
		{
			app->BitmapToScreen(mProgressBar, 0, 0);
			app->UpdateDisplay();
			std::this_thread::sleep_for(std::chrono::milliseconds(10));
		}
	}
}