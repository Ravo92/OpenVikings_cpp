#include "InGameGuiKeyAssignmentManager.h"
#include "platform/SDLKeyboard.h"
#include <cstdlib>

namespace
{
	void Check(bool condition)
	{
		if (!condition)
			std::abort();
	}
}

int main()
{
	NXSysKeyManager::CKeyManager keys;
	NXSysKeyManager::SKeyMessage message{ };
	NC2InGameGuiKeyAssignmentManager::CKeyAssignmentManager assignments;
	NRemaster::Platform::CSDLKeyboard keyboard;
	Check(!assignments.CheckDirectKeyVirtualOnly(51));

	auto sendKey = [&](SDL_Keycode key, SDL_Keymod mod, bool down)
	{
		SDL_Event event{ };
		event.type = down ? SDL_EVENT_KEY_DOWN : SDL_EVENT_KEY_UP;
		event.key.key = key;
		event.key.mod = mod;
		keyboard.HandleEvent(event, keys);
	};

	sendKey(SDLK_1, SDL_KMOD_RCTRL, true);
	Check(keys.GetKey(message) && message.modifierFlags == 2);
	Check(assignments.CheckKey(51, message.keyCode, message.auxiliaryCode));
	Check(!assignments.CheckKey(41, message.keyCode, message.auxiliaryCode));
	sendKey(SDLK_1, SDL_KMOD_NONE, false);
	Check(keys.GetKeyboardMessage(message) == 2 && message.keyCode == '1' && message.modifierFlags == 0);

	sendKey(SDLK_KP_7, SDL_KMOD_NONE, true);
	Check(keys.GetKey(message) && assignments.CheckKey(24, message.keyCode, message.auxiliaryCode));
	Check(assignments.CheckKey(26, message.keyCode, message.auxiliaryCode));
	sendKey(SDLK_F10, SDL_KMOD_NONE, true);
	Check(keys.GetKey(message) && assignments.CheckKey(10, message.keyCode, message.auxiliaryCode));

	sendKey(SDLK_B, SDL_KMOD_LSHIFT, true);
	Check(keys.GetKey(message) && message.keyCode == 'B' && message.modifierFlags == 1);
	SDL_Event event{ };
	event.type = SDL_EVENT_TEXT_INPUT;
	event.text.text = "B\xc4\x8d\xf0\x9f\x8c\x8d";
	keyboard.HandleEvent(event, keys);
	Check(keys.GetKey(message) && assignments.CheckKey(8, message.keyCode, message.auxiliaryCode));
	Check(keys.GetKey(message) && message.TextCharacter() == 0x10D);
	Check(keys.GetKey(message) && message.TextCharacter() == 0x1F30D);

	event.type = SDL_EVENT_TEXT_EDITING;
	event.edit.text = "composing";
	keyboard.HandleEvent(event, keys);
	sendKey(SDLK_RETURN, SDL_KMOD_NONE, true);
	Check(keys.GetKeyboardMessage(message) == 0);
	event.type = SDL_EVENT_WINDOW_FOCUS_LOST;
	keyboard.HandleEvent(event, keys);
	sendKey(SDLK_RETURN, SDL_KMOD_NONE, true);
	Check(keys.GetKey(message) && message.keyCode == 13);
	sendKey(SDLK_X, SDL_KMOD_SHIFT, true);
	keyboard.HandleEvent(event, keys);
	Check(keys.GetKeyboardMessage(message) == 0);
}