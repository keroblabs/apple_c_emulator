#include "apl_emulator.h"
#include "cpu.h"
#include "emulator_platform.h"
#include "io_addr.h"
#include "ram_ctrl.h"
#include "system_timer.h"
#include "video.h"
#include <SDL.h>

#define CHECK(condition) do { \
    if( !(condition) ) { \
        fprintf( stderr, "%s:%d: %s failed\n", __FILE__, __LINE__, #condition ); \
        exit( EXIT_FAILURE ); \
    } \
} while( 0 )

static void check_clock( void )
{
    uint64_t before = system_timer_get_us();
    uint64_t deadline = system_timer_deadline_after_ms( 25 );
    uint64_t after = system_timer_get_us();
    CHECK( deadline >= before + 25000 && deadline <= after + 25000 );
    CHECK( system_timer_deadline_reached( before ) );
    CHECK( !system_timer_deadline_reached( SYSTEM_TIMER_DISARMED ) );
    CHECK( system_timer_init() );
    CHECK( system_timer_get_us() >= after );
    uint64_t long_deadline = system_timer_deadline_after_ms( UINT32_MAX );
    CHECK( long_deadline >= after + (uint64_t)UINT32_MAX * 1000u );
    CHECK( !system_timer_deadline_reached( long_deadline ) );
}

static void send_key( uint32_t window, SDL_Keycode key, SDL_Keymod mod, uint32_t type )
{
    SDL_Event event = { 0 };
    event.key.type = type;
    event.key.windowID = window;
    event.key.keysym.sym = key;
    event.key.keysym.mod = mod;
    event.key.keysym.scancode = SDL_GetScancodeFromKey( key );
    CHECK( SDL_PushEvent( &event ) == 1 );
}

static void check_keyboard( board_data_t * board, uint32_t window )
{
    send_key( window, SDLK_a, KMOD_NONE, SDL_KEYDOWN );
    send_key( window, SDLK_a, KMOD_NONE, SDL_KEYUP );
    send_key( window, SDLK_LEFT, KMOD_NONE, SDL_KEYDOWN );
    send_key( window, SDLK_LEFT, KMOD_NONE, SDL_KEYUP );
    send_key( window, SDLK_b, KMOD_LCTRL, SDL_KEYDOWN );
    send_key( window, SDLK_b, KMOD_LCTRL, SDL_KEYUP );
    send_key( window, SDLK_1, KMOD_LSHIFT, SDL_KEYDOWN );
    send_key( window, SDLK_1, KMOD_LSHIFT, SDL_KEYUP );
    CHECK( emulator_platform_process() );

    const uint8_t expected[] = { 'A', 0x08, 0x02, '!' };
    for( size_t index = 0; index < SIZE_OF_ARRAY( expected ); index++ )
    {
        board->p_loop( 0 );
    }
    for( size_t index = 0; index < SIZE_OF_ARRAY( expected ); index++ )
    {
        CHECK( memory_read_io( 0xc000 ) == (expected[index] | 0x80) );
        CHECK( memory_read_io( 0xc000 ) == (expected[index] | 0x80) );
        memory_read_io( 0xc010 );
    }
    CHECK( memory_read_io( 0xc000 ) == '!' );
}

static void check_mouse( uint32_t window )
{
    emulator_mouse_set_enabled( TRUE );
    emulator_mouse_set_bounds( 0, 100, 0, 50 );
    emulator_mouse_set_position( 95, 5 );
    SDL_Event event = { 0 };
    event.motion.type = SDL_MOUSEMOTION;
    event.motion.windowID = window;
    event.motion.x = LCD_WIDTH - 1;
    event.motion.y = 0;
    event.motion.xrel = 20;
    event.motion.yrel = -20;
    event.motion.state = SDL_BUTTON_LMASK;
    CHECK( SDL_PushEvent( &event ) == 1 );
    CHECK( emulator_platform_process() );

    uint16_t x, y, pressure;
    CHECK( emulator_mouse_read( &x, &y, &pressure ) );
    CHECK( x == 100 && y == 0 && pressure > 0 );
    emulator_read_paddles( &x, &y );
    CHECK( x == 255 && y == 0 );

    event.window.type = SDL_WINDOWEVENT;
    event.window.event = SDL_WINDOWEVENT_FOCUS_LOST;
    event.window.windowID = window;
    CHECK( SDL_PushEvent( &event ) == 1 );
    CHECK( emulator_platform_process() );
    CHECK( emulator_mouse_read( &x, &y, &pressure ) && pressure == 0 );
}

static bool_t has_text_pixels( void )
{
    size_t pitch;
    const pixel_t * screen = emulator_framebuffer( &pitch );
    for( size_t y = LCD_TOP_MARGIN; y < LCD_TOP_MARGIN + SCREEN_HEIGHT * 3; y++ )
    {
        for( size_t x = LCD_LEFT_MARGIN; x < LCD_LEFT_MARGIN + SCREEN_WIDTH * 2; x++ )
        {
            if( (screen[y * pitch + x] & 0x00ffffffu) == 0x00ffffffu ) return TRUE;
        }
    }
    return FALSE;
}

int main( int argc, char ** argv )
{
    CHECK( argc == 2 );
    board_data_t * board = apl_emulator_init( argv[1] );
    CHECK( board != NULL && board->is_running );
    CHECK( board_disc_image_access( "rom/clock_fw.bin", Disc_Mode_Size, 0, NULL, 0 ) == 256 );
    check_clock();

    SDL_Event window_event;
    CHECK( SDL_PeepEvents( &window_event, 1, SDL_PEEKEVENT, SDL_WINDOWEVENT, SDL_WINDOWEVENT ) == 1 );
    uint32_t window = window_event.window.windowID;
    CHECK( SDL_GetWindowFromID( window ) != NULL );

    regsrec_t regs;
    cpu_get_regs( &regs );
    CHECK( regs.pc == ram_ctrl_read_16( 0xfffc ) && regs.pc >= 0xc000 );
    uint64_t timeout = system_timer_deadline_after_ms( 2000 );
    while( video_benchmark_read() < 3 && !system_timer_deadline_reached( timeout ) )
    {
        board_execute();
    }
    CHECK( video_benchmark_read() >= 3 && has_text_pixels() );

    check_keyboard( board, window );
    check_mouse( window );

    SDL_Event close = { .window = { .type = SDL_WINDOWEVENT, .windowID = window,
                                    .event = SDL_WINDOWEVENT_CLOSE } };
    CHECK( SDL_PushEvent( &close ) == 1 );
    CHECK( !emulator_platform_process() );
    emulator_platform_shutdown();
    CHECK( SDL_WasInit( SDL_INIT_VIDEO ) == 0 );
    return EXIT_SUCCESS;
}
