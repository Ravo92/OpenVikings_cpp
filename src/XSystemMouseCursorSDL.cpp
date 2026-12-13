#include "XSystemMouseCursor.h"
#include <SDL3/SDL.h>

namespace NXSysMisc
{
	namespace
	{
		// SDL owns the default cursor. Custom cursors belong to their caller.
		SDL_Cursor* selected = nullptr;
		SDL_Cursor* waitCursor = nullptr;

		void Select(SDL_Cursor* cursor)
		{
			selected = cursor;
			SDL_SetCursor(cursor ? cursor : SDL_GetDefaultCursor());

			if (waitCursor && selected != waitCursor)
			{
				SDL_DestroyCursor(waitCursor);
				waitCursor = nullptr;
			}
		}
	}

	void __stdcall XWS_SystemMouseCursor_SetNormal()
	{
		Select(nullptr);
	}

	void __stdcall XWS_SystemMouseCursor_SetWaitMode()
	{
		if (!waitCursor)
			waitCursor = SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_WAIT);

		Select(waitCursor);
	}

	void __cdecl XWS_SystemMouseCursor_SetCustom(CursorHandle cursor)
	{
		Select(cursor);
		SDL_ShowCursor();
	}

	void __stdcall XWS_SystemMouseCursor_Reset()
	{
		Select(selected);
	}

	bool __stdcall XWS_SystemMouseCursor_IsShown()
	{

		return SDL_CursorVisible();
	}

	void __stdcall XWS_SystemMouseCursor_Hide()
	{
		SDL_HideCursor();
	}

	void __stdcall XWS_SystemMouseCursor_Show()
	{
		SDL_ShowCursor();
	}
}