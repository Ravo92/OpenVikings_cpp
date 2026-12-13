#pragma once

#ifdef _WIN32
#include <Windows.h>
#else
struct SDL_Cursor;
#endif

namespace NXSysMisc
{
#ifdef _WIN32
	using CursorHandle = HCURSOR;
#else
	using CursorHandle = SDL_Cursor*;
#endif

	// Original function: FUN_00478b1b
	void __stdcall XWS_SystemMouseCursor_SetNormal();

	// Original function: FUN_00478b37
	void __stdcall XWS_SystemMouseCursor_SetWaitMode();

	// Original function: FUN_00478b53
	// The caller retains ownership of the selected cursor.
	void __cdecl XWS_SystemMouseCursor_SetCustom(CursorHandle cursor);

	// Original function: FUN_00478b94
	void __stdcall XWS_SystemMouseCursor_Reset();

	// Original function: FUN_00478bc6
	bool __stdcall XWS_SystemMouseCursor_IsShown();

	// Original function: FUN_00478bcc
	void __stdcall XWS_SystemMouseCursor_Hide();

	// Original function: FUN_00478be9
	void __stdcall XWS_SystemMouseCursor_Show();
}
