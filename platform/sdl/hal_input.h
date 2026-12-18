#ifndef APPLE_SDL_HAL_INPUT_H
#define APPLE_SDL_HAL_INPUT_H

/* Standalone definitions for the subset the supplied SDL wrapper imports. */
enum
{
    HAL_MOD_SHIFT = 1u << 0,
    HAL_MOD_CAPS  = 1u << 1,
    HAL_MOD_CTRL  = 1u << 2,
    HAL_MOD_ALT   = 1u << 3,
    HAL_MOD_ALTGR = 1u << 4,
    HAL_MOD_SUPER = 1u << 5,
};

enum
{
    HAL_KEY_BACKSPACE = 0x08,
    HAL_KEY_ENTER     = 0x0d,
    HAL_KEY_ESCAPE    = 0x1b,
    HAL_KEY_LEFT      = 0x08,
    HAL_KEY_DOWN      = 0x0a,
    HAL_KEY_UP        = 0x0b,
    HAL_KEY_RIGHT     = 0x15,
};

#endif
