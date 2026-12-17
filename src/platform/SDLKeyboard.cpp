#include "SDLKeyboard.h"

namespace NRemaster::Platform
{
	// Key assignments and saved shortcuts use the original virtual-key numbers.
	// Printable text arrives separately from SDL's layout-aware text input.
	static std::uint8_t VirtualKey(SDL_Keycode key)
	{
		if (key >= SDLK_A && key <= SDLK_Z)
			return 'A' + (key - SDLK_A);

		if (key >= SDLK_0 && key <= SDLK_9)
			return key;

		if (key >= SDLK_F1 && key <= SDLK_F12)
			return 0x70 + (key - SDLK_F1);

		if (key >= SDLK_F13 && key <= SDLK_F24)
			return 0x7C + (key - SDLK_F13);

		if (key >= SDLK_KP_1 && key <= SDLK_KP_9)
			return 0x61 + (key - SDLK_KP_1);

		switch (key)
		{
			case SDLK_BACKSPACE:
			case SDLK_TAB:
			case SDLK_RETURN:
			case SDLK_ESCAPE:
			case SDLK_SPACE:
				return key;
			case SDLK_KP_ENTER:
				return 0x0D;
			case SDLK_LSHIFT:
			case SDLK_RSHIFT:
				return 0x10;
			case SDLK_LCTRL:
			case SDLK_RCTRL:
				return 0x11;
			case SDLK_PAUSE:
				return 0x13;
			case SDLK_CAPSLOCK:
				return 0x14;
			case SDLK_PAGEUP:
				return 0x21;
			case SDLK_PAGEDOWN:
				return 0x22;
			case SDLK_END:
				return 0x23;
			case SDLK_HOME:
				return 0x24;
			case SDLK_LEFT:
				return 0x25;
			case SDLK_UP:
				return 0x26;
			case SDLK_RIGHT:
				return 0x27;
			case SDLK_DOWN:
				return 0x28;
			case SDLK_PRINTSCREEN:
				return 0x2C;
			case SDLK_INSERT:
				return 0x2D;
			case SDLK_DELETE:
				return 0x2E;
			case SDLK_KP_0:
				return 0x60;
			case SDLK_KP_MULTIPLY:
				return 0x6A;
			case SDLK_KP_PLUS:
				return 0x6B;
			case SDLK_KP_MINUS:
				return 0x6D;
			case SDLK_KP_PERIOD:
				return 0x6E;
			case SDLK_KP_DIVIDE:
				return 0x6F;
			case SDLK_NUMLOCKCLEAR:
				return 0x90;
			case SDLK_SCROLLLOCK:
				return 0x91;
			case SDLK_SEMICOLON:
				return 0xBA;
			case SDLK_EQUALS:
			case SDLK_PLUS:
				return 0xBB;
			case SDLK_COMMA:
				return 0xBC;
			case SDLK_MINUS:
				return 0xBD;
			case SDLK_PERIOD:
				return 0xBE;
			case SDLK_SLASH:
				return 0xBF;
			case SDLK_GRAVE:
				return 0xC0;
			case SDLK_LEFTBRACKET:
				return 0xDB;
			case SDLK_BACKSLASH:
				return 0xDC;
			case SDLK_RIGHTBRACKET:
				return 0xDD;
			case SDLK_APOSTROPHE:
				return 0xDE;
			default:

				return 0;
		}
	}

	bool CSDLKeyboard::IsPressed(std::uint32_t virtualKey)
	{
		int count;
		const bool* pressed = SDL_GetKeyboardState(&count);

		for (int i = 0; i < count; ++i)
		{
			if (pressed[i] && VirtualKey(SDL_GetKeyFromScancode(static_cast<SDL_Scancode>(i), SDL_KMOD_NONE, true)) == virtualKey)
				return true;
		}

		return false;
	}

	void CSDLKeyboard::HandleEvent(const SDL_Event& event, NXSysKeyManager::CKeyManager& keys)
	{
		switch (event.type)
		{
			case SDL_EVENT_WINDOW_FOCUS_LOST:
				mComposing = false;
				keys.Init();
				break;
			case SDL_EVENT_TEXT_EDITING:
				mComposing = event.edit.text && *event.edit.text;
				break;
			case SDL_EVENT_TEXT_INPUT:
			{
				mComposing = false;
				const char* text = event.text.text;

				while (text && *text)
					keys.PushTextCharacter(SDL_StepUTF8(&text, nullptr));

				break;
			}
			case SDL_EVENT_KEY_DOWN:
			case SDL_EVENT_KEY_UP:
				keys.SetModifiers(event.key.mod & SDL_KMOD_SHIFT, event.key.mod & SDL_KMOD_CTRL);

				if (!mComposing)
				{
					if (const auto key = VirtualKey(event.key.key))
						keys.PushKey(key, 0, event.type == SDL_EVENT_KEY_DOWN);
				}

				break;
		}
	}
}