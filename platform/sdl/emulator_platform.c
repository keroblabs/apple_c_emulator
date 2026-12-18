#include "emulator_platform.h"
#include "sdl_input.h"
#include "sdl_window.h"

static sdl_api_t * api;
static pixel_t * framebuffer;
static size_t framebuffer_pitch;
static uint16_t window_width, window_height;

static emulator_key_t keys[64];
static size_t key_head, key_count;
static uint16_t modifiers;
static uint16_t paddle_x, paddle_y;

static struct
{
    uint16_t x, y, pressure;
    uint16_t left, right, top, bottom;
    bool_t enabled, pending;
} mouse;

static uint8_t translate_key( uint8_t key, uint16_t special )
{
    if( key == 1 )
    {
        switch( special )
        {
            case EVENT_KEY_ESC:       return HAL_KEY_ESCAPE;
            case EVENT_KEY_TAB:       return '\t';
            case EVENT_KEY_ENTER:     return HAL_KEY_ENTER;
            case EVENT_KEY_BACKSPACE: return HAL_KEY_BACKSPACE;
            case EVENT_KEY_DELETE:    return 0x7f;
            case EVENT_KEY_UP:        return HAL_KEY_UP;
            case EVENT_KEY_DOWN:      return HAL_KEY_DOWN;
            case EVENT_KEY_LEFT:      return HAL_KEY_LEFT;
            case EVENT_KEY_RIGHT:     return HAL_KEY_RIGHT;
            default:                  return 0;
        }
    }

    if( key >= 'a' && key <= 'z' ) return (uint8_t)(key - 'a' + 'A');
    if( modifiers & SHIFT_FLAG )
    {
        static const char unshifted[] = "1234567890-=[]\\;',./`";
        static const char shifted[] = "!@#$%^&*()_+{}|:\"<>?~";
        const char * position = strchr( unshifted, key );
        if( position != NULL ) return (uint8_t)shifted[position - unshifted];
    }
    return key;
}

static void on_key( uint32_t window_id, uint8_t key, uint16_t control, uint8_t state )
{
    (void)window_id;
    if( key == 0 )
    {
        modifiers = control;
        return;
    }
    if( state != KEY_DOWN ) return;

    key = translate_key( key, control );
    if( key == 0 ) return;
    if( key_count == SIZE_OF_ARRAY( keys ) )
    {
        SDL_LogWarn( SDL_LOG_CATEGORY_INPUT, "Emulator keyboard queue is full" );
        return;
    }

    emulator_key_t * event = &keys[(key_head + key_count) % SIZE_OF_ARRAY( keys )];
    event->key = key;
    event->modifiers = 0;
    if( modifiers & CTRL_FLAG ) event->modifiers |= EMULATOR_MOD_CONTROL;
    if( modifiers & WIN_FLAG ) event->modifiers |= EMULATOR_MOD_SUPER;
    if( modifiers & ALTGR_FLAG ) event->modifiers |= EMULATOR_MOD_ALTGR;
    key_count++;
}

static uint16_t paddle_position( uint16_t position, uint16_t extent )
{
    if( extent <= 1 ) return 128;
    return (uint16_t)(MIN( position, extent - 1u ) * 255u / (extent - 1u));
}

static void on_mouse_position( uint32_t window_id, uint16_t x, uint16_t y,
                               uint16_t pressure, uint8_t button )
{
    (void)window_id;
    (void)pressure;
    (void)button;
    paddle_x = paddle_position( x, window_width );
    paddle_y = paddle_position( y, window_height );
}

static uint16_t clamp_position( int64_t position, uint16_t low, uint16_t high )
{
    if( position < low ) return low;
    if( position > high ) return high;
    return (uint16_t)position;
}

static void on_mouse_delta( uint32_t window_id, int32_t dx, int32_t dy,
                            uint16_t pressure, uint8_t button )
{
    (void)window_id;
    (void)button;
    if( !mouse.enabled ) return;

    uint16_t x = clamp_position( (int64_t)mouse.x + dx, mouse.left, mouse.right );
    uint16_t y = clamp_position( (int64_t)mouse.y + dy, mouse.top, mouse.bottom );
    if( x != mouse.x || y != mouse.y || pressure != mouse.pressure )
    {
        mouse.x = x;
        mouse.y = y;
        mouse.pressure = pressure;
        mouse.pending = TRUE;
    }
}

bool_t emulator_platform_init( uint16_t width, uint16_t height )
{
    _Static_assert( sizeof( pixel_t ) == sizeof( PIXEL_TYPE_T ), "Framebuffer format mismatch" );

    api = library_entry_point();
    if( api == NULL ) return FALSE;

    uint32_t id = api->create_window( "Apple IIe Emulator", width, height );
    if( id == NEG_U32 )
    {
        emulator_platform_shutdown();
        return FALSE;
    }

    framebuffer = api->get_buffer( id );
    uint32_t stride = sdl_window_get_stride( id );
    if( framebuffer == NULL || stride % sizeof( *framebuffer ) != 0 ||
        stride / sizeof( *framebuffer ) < width )
    {
        SDL_LogError( SDL_LOG_CATEGORY_VIDEO, "Invalid emulator framebuffer or row stride" );
        emulator_platform_shutdown();
        return FALSE;
    }
    framebuffer_pitch = stride / sizeof( *framebuffer );
    window_width = width;
    window_height = height;
    key_head = key_count = 0;
    modifiers = 0;
    paddle_x = paddle_y = 128;
    memset( &mouse, 0, sizeof( mouse ) );
    mouse.right = mouse.bottom = 1023;

    api->set_key_handler( id, on_key );
    api->set_mouse_handler( id, on_mouse_position );
    sdl_window_set_mouse_delta_event( id, on_mouse_delta );
    return TRUE;
}

bool_t emulator_platform_process( void )
{
    return api != NULL && api->process() != 0;
}

void emulator_platform_shutdown( void )
{
    if( api != NULL ) api->terminate();
    api = NULL;
    framebuffer = NULL;
    framebuffer_pitch = 0;
}

pixel_t * emulator_framebuffer( size_t * row_pixels )
{
    *row_pixels = framebuffer_pitch;
    return framebuffer;
}

bool_t emulator_read_key( emulator_key_t * event )
{
    if( key_count == 0 ) return FALSE;
    *event = keys[key_head];
    key_head = (key_head + 1) % SIZE_OF_ARRAY( keys );
    key_count--;
    return TRUE;
}

bool_t emulator_read_apple_button( uint8_t button )
{
    return (modifiers & (button == 0 ? OPENAPL_FLAG : CLOSEAPL_FLAG)) != 0;
}

void emulator_read_paddles( uint16_t * x, uint16_t * y )
{
    *x = paddle_x;
    *y = paddle_y;
}

void emulator_mouse_set_enabled( bool_t enabled )
{
    if( !enabled )
    {
        mouse.pressure = 0;
        mouse.pending = FALSE;
    }
    mouse.enabled = enabled;
}

void emulator_mouse_set_bounds( uint16_t left, uint16_t right, uint16_t top, uint16_t bottom )
{
    if( left > right || top > bottom )
    {
        SDL_LogWarn( SDL_LOG_CATEGORY_INPUT, "Invalid Apple mouse bounds" );
        return;
    }
    mouse.left = left;
    mouse.right = right;
    mouse.top = top;
    mouse.bottom = bottom;
    emulator_mouse_set_position( mouse.x, mouse.y );
}

void emulator_mouse_set_position( uint16_t x, uint16_t y )
{
    mouse.x = clamp_position( x, mouse.left, mouse.right );
    mouse.y = clamp_position( y, mouse.top, mouse.bottom );
}

bool_t emulator_mouse_read( uint16_t * x, uint16_t * y, uint16_t * pressure )
{
    if( !mouse.pending ) return FALSE;
    *x = mouse.x;
    *y = mouse.y;
    *pressure = mouse.pressure;
    mouse.pending = FALSE;
    return TRUE;
}
