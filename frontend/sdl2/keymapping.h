#ifndef __SDL2__KEYMAPPING_H__
#define __SDL2__KEYMAPPING_H__

#include <SDL2/SDL.h>
#include <cluterm.h>

typedef enum KeyBindingAction {
    ACTION_NONE = 0,
    ACTION_TEXT_PASTE,
    ACTION_TEXT_COPY,
    ACTION_ZOOM_RESET,
    ACTION_ZOOM_IN,
    ACTION_ZOOM_OUT,
} KeyBindingAction;

KeyBindingAction get_keybinding_action(SDL_KeyCode, SDL_Keymod);
ClutermKeyCode get_mapped_keycode(SDL_KeyCode);
ClutermMod get_mapped_mod(SDL_Keymod);

#endif // __SDL2__KEYMAPPING_H__
