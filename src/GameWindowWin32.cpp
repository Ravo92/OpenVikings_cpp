#include "GameProfile.h"
#include "MasterControlProgram.h"
#include "X2DApplication.h"
#include "XFile.h"
#include "resource.h"

#include <Windows.h>
#include <iterator>
#include <type_traits>

namespace NMasterControlProgram
{
	void CMasterControlProgram::ConfigureGameWindow(const NXSys2DApp::CApplication& application)
	{
		const auto window = application.GetWindowHandle();
		const auto setIcon = [&](int resource, int kind, int widthMetric, int heightMetric)
		{
			auto icon = LoadImageW(application.GetInstance(), MAKEINTRESOURCEW(resource), IMAGE_ICON, GetSystemMetrics(widthMetric), GetSystemMetrics(heightMetric), LR_SHARED);
			SendMessageW(window, WM_SETICON, kind, reinterpret_cast<LPARAM>(icon));
		};
		setIcon(IDI_OPENVIKINGS_SMALL, ICON_SMALL, SM_CXSMICON, SM_CYSMICON);
		setIcon(IDI_OPENVIKINGS_LARGE, ICON_BIG, SM_CXICON, SM_CYICON);
		SetWindowTextW(window, NRemaster::GetGameWindowTitle());

		constexpr const char* cursors[]{
			"datax\\mouse\\mousenormal.cur",
			"datax\\mouse\\mousepressed.cur",
			"datax\\mouse\\mouseright.cur"
		};
		static_assert(std::size(cursors) == std::extent_v<decltype(mMouseCursors)>);

		for (std::size_t i = 0; i < std::size(cursors); ++i)
		{
			char path[MAX_PATH];

			if (NXBasics::CFile::FileSystem_Tool_GetRealFilename(cursors[i], path))
				mMouseCursors[i] = LoadCursorFromFileA(path);
		}
	}
}