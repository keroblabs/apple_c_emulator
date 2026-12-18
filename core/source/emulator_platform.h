#ifndef EMULATOR_PLATFORM_H
#define EMULATOR_PLATFORM_H

#include "types.h"

typedef uint32_t pixel_t;

enum
{
    EMULATOR_MOD_CONTROL = 1u << 0,
    EMULATOR_MOD_SUPER   = 1u << 1,
    EMULATOR_MOD_ALTGR   = 1u << 2,
};

typedef struct
{
    uint8_t key;
    uint8_t modifiers;
} emulator_key_t;

bool_t emulator_platform_init( uint16_t width, uint16_t height );
bool_t emulator_platform_process( void );
void emulator_platform_shutdown( void );

/* The buffer is owned by the platform and valid until shutdown. */
pixel_t * emulator_framebuffer( size_t * row_pixels );

bool_t emulator_read_key( emulator_key_t * event );
bool_t emulator_read_apple_button( uint8_t button );
void emulator_read_paddles( uint16_t * x, uint16_t * y );

void emulator_mouse_set_enabled( bool_t enabled );
void emulator_mouse_set_bounds( uint16_t left, uint16_t right, uint16_t top, uint16_t bottom );
void emulator_mouse_set_position( uint16_t x, uint16_t y );
bool_t emulator_mouse_read( uint16_t * x, uint16_t * y, uint16_t * pressure );

#endif
