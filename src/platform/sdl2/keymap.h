#pragma once

#include <string>

namespace tg {

// SDL_Keycode -> Windows virtual-key code; 0 when unmapped.
int sdl_key_to_vk(int sdl_keycode);

// True for the auto-repeat of the port's own keys (F10, F11): the SDL layer drops these key-downs,
// so a held key toggles once. Other keys keep their repeats (the scripts see them as in Windows).
bool drop_repeated_port_key(int vk, bool repeat);

// The WM_CHAR TranslateMessage makes from a key-down that SDL sends no SDL_TEXTINPUT for:
// Backspace 8, Tab 9, Enter 13 (Ctrl+Enter 10), Escape 27; 0 for every other key.
int vk_control_char(int vk, bool ctrl);
// An SDL_TEXTINPUT string as the cp1252 bytes of its WM_CHARs: characters with no cp1252 byte
// (and malformed UTF-8) never arrive.
std::string text_input_chars(const char* utf8);

}  // namespace tg
