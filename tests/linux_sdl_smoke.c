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

static regsrec_t call_mouse_rom( uint8_t entry, uint8_t a )
{
    const uint16_t guest = 0x2000;
    uint8_t program[] = {
        0x78,                       /* SEI */
        0xa9, a,                    /* LDA #argument */
        0xa2, 0xc5,                 /* LDX #slot ROM page */
        0xa0, 0x50,                 /* LDY #slot I/O offset */
        0x20, entry, 0xc5           /* JSR $C5xx */
    };
    memcpy( ram_get_dma_pointer( guest ), program, sizeof( program ) );
    uint8_t * reset_low = ram_ctrl_get_pointer( 0xfffc, TRUE );
    uint8_t * reset_high = ram_ctrl_get_pointer( 0xfffd, TRUE );
    uint8_t saved_low = *reset_low;
    uint8_t saved_high = *reset_high;
    *reset_low = guest & 0xff;
    *reset_high = guest >> 8;
    cpu_reset();
    *reset_low = saved_low;
    *reset_high = saved_high;
    cpu_turbo_mode( TRUE );

    regsrec_t regs;
    cpu_get_regs( &regs );
    uint16_t initial_sp = regs.sp;
    for( unsigned step = 0; step < 2000; step++ )
    {
        cpu_execute();
        cpu_get_regs( &regs );
        if( regs.pc == guest + sizeof( program ) ) break;
    }
    if( regs.pc != guest + sizeof( program ) || regs.sp != initial_sp )
    {
        fprintf( stderr, "Mouse ROM $C5%02X ended at PC=$%04X SP=$%04X (initial SP=$%04X)\n",
                 entry, regs.pc, regs.sp, initial_sp );
        exit( EXIT_FAILURE );
    }
    CHECK( regs.x == 0xc5 && regs.y == 0x50 );
    return regs;
}

static void check_mouse_card( board_data_t * board, uint32_t window )
{
    enum { XL = 0x047d, YL = 0x04fd, XH = 0x057d, YH = 0x05fd,
           STATUS = 0x077d, MODE = 0x07fd };
    memory_write_io( 0xc006, 0 );  /* Select external slot ROMs. */
    CHECK( ram_ctrl_read_8( 0xc5fb ) == 0xd6 );

    call_mouse_rom( ram_ctrl_read_8( 0xc519 ), 0 ); /* INITMOUSE */
    CHECK( !(call_mouse_rom( ram_ctrl_read_8( 0xc512 ), 1 ).ps & 1) );
    CHECK( ram_ctrl_read_8( MODE ) == 1 );

    ram_ctrl_write_8( XL, 0x2c );
    ram_ctrl_write_8( YL, 7 );
    ram_ctrl_write_8( XH, 1 );
    call_mouse_rom( ram_ctrl_read_8( 0xc516 ), 0 ); /* POSMOUSE */
    call_mouse_rom( ram_ctrl_read_8( 0xc514 ), 0 ); /* READMOUSE */
    CHECK( ram_ctrl_read_8( XL ) == 0x2c && ram_ctrl_read_8( XH ) == 1 );
    CHECK( ram_ctrl_read_8( YL ) == 7 && ram_ctrl_read_8( YH ) == 0 );

    SDL_Event motion = { .motion = { .type = SDL_MOUSEMOTION, .windowID = window,
                                     .xrel = 3, .yrel = 4, .state = SDL_BUTTON_LMASK } };
    CHECK( SDL_PushEvent( &motion ) == 1 );
    CHECK( emulator_platform_process() );
    board->p_loop( 0 );
    CHECK( call_mouse_rom( ram_ctrl_read_8( 0xc513 ), 0x42 ).ps & 1 );
    call_mouse_rom( ram_ctrl_read_8( 0xc514 ), 0 );
    CHECK( ram_ctrl_read_8( XL ) == 0x2f && ram_ctrl_read_8( YL ) == 11 );
    CHECK( ram_ctrl_read_8( STATUS ) == 0xa0 ); /* Moved, button down. */

    call_mouse_rom( ram_ctrl_read_8( 0xc512 ), 7 );
    SDL_Event release = { .button = { .type = SDL_MOUSEBUTTONUP, .windowID = window,
                                      .button = SDL_BUTTON_LEFT } };
    CHECK( SDL_PushEvent( &release ) == 1 );
    CHECK( emulator_platform_process() );
    board->p_loop( 0 );
    regsrec_t served = call_mouse_rom( ram_ctrl_read_8( 0xc513 ), 0x42 );
    CHECK( !(served.ps & 1) && served.a == 0x42 );
    CHECK( ram_ctrl_read_8( STATUS ) == 4 ); /* Button interrupt. */
    CHECK( call_mouse_rom( ram_ctrl_read_8( 0xc513 ), 0 ).ps & 1 );

    call_mouse_rom( ram_ctrl_read_8( 0xc512 ), 0 );
    send_key( window, SDLK_k, KMOD_NONE, SDL_KEYDOWN );
    send_key( window, SDLK_k, KMOD_NONE, SDL_KEYUP );
    CHECK( emulator_platform_process() );
    board->p_loop( 0 );
    CHECK( memory_read_io( 0xc000 ) == ('K' | 0x80) );
    CHECK( call_mouse_rom( 0x05, 0 ).a == ('K' | 0x80) ); /* BASIC IN with no mouse data. */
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

static void check_hires( void )
{
    enum { HIRES_COLUMNS = 40, ZOOMED_WIDTH = SCREEN_WIDTH * 2,
           COLUMN_WIDTH = ZOOMED_WIDTH / HIRES_COLUMNS };
    const pixel_t blue = APP_RGB( 64, 128, 255 );
    const pixel_t magenta = APP_RGB( 255, 0, 255 );

    memory_write_io( 0xc00c, 0 ); /* 40 columns */
    memory_write_io( 0xc050, 0 ); /* Graphics */
    memory_write_io( 0xc052, 0 ); /* Full screen */
    memory_write_io( 0xc054, 0 ); /* Page 1 */
    memory_write_io( 0xc057, 0 ); /* HIRES */

    uint8_t * row = ram_get_dma_pointer( 0x2000 );
    for( size_t column = 0; column < HIRES_COLUMNS; column += 2 )
    {
        row[column] = 0xd5;
        row[column + 1] = 0xaa;
    }
    video_advance( CPU_CLOCK_HZ / 10 );

    size_t pitch;
    const pixel_t * screen = emulator_framebuffer( &pitch );
    const pixel_t * pixels = screen + LCD_TOP_MARGIN * pitch + LCD_LEFT_MARGIN;
    for( size_t x = 0; x < ZOOMED_WIDTH; x++ )
    {
        if( pixels[x] != blue )
        {
            fprintf( stderr, "HIRES blue scanline: pixel %zu was %08x, expected %08x\n",
                     x, pixels[x], blue );
            exit( EXIT_FAILURE );
        }
    }

    /* Change each byte's color phase independently and light a dot at a byte boundary. */
    row[0] = 0x55;
    row[3] = 0x2a;
    row[5] = 0xab;
    video_advance( CPU_CLOCK_HZ / 10 );
    CHECK( pixels[0] == magenta && pixels[COLUMN_WIDTH] == blue );
    CHECK( pixels[2 * COLUMN_WIDTH] == blue && pixels[3 * COLUMN_WIDTH] == magenta );
    CHECK( pixels[5 * COLUMN_WIDTH] == APP_RGB( 255, 255, 255 ) );

    /* Adjacent lit pixels on an odd-even pair boundary (bits 1 and 2) must be white,
       and isolated lit pixels must not smear into neighboring black pixels. */
    const pixel_t black = APP_RGB( 32, 32, 32 );
    const pixel_t white = APP_RGB( 255, 255, 255 );
    const pixel_t green = APP_RGB( 0, 255, 0 );
    enum { HIRES_PIXEL_WIDTH = COLUMN_WIDTH / 7 };

    memset( row, 0x00, HIRES_COLUMNS );
    row[0] = 0x06; /* 0 1 1 0 0 0 0 -> [Black, White, White, Black, ...] */
    row[1] = 0x40; /* bit 6 (x = 13) lit across 2-byte pair boundary */
    row[2] = 0x01; /* bit 0 (x = 14) lit across 2-byte pair boundary -> both White */
    row[4] = 0x02; /* isolated odd pixel (bit 1) -> Green only at x = 29 */
    row[6] = 0x1b; /* 1 1 0 1 1 0 0 -> [White, White, Black, White, White] */
    video_advance( CPU_CLOCK_HZ / 10 );

    CHECK( pixels[0 * HIRES_PIXEL_WIDTH] == black );
    CHECK( pixels[1 * HIRES_PIXEL_WIDTH] == white );
    CHECK( pixels[2 * HIRES_PIXEL_WIDTH] == white );
    CHECK( pixels[3 * HIRES_PIXEL_WIDTH] == black );
    CHECK( pixels[13 * HIRES_PIXEL_WIDTH] == white );
    CHECK( pixels[14 * HIRES_PIXEL_WIDTH] == white );
    CHECK( pixels[28 * HIRES_PIXEL_WIDTH] == black );
    CHECK( pixels[29 * HIRES_PIXEL_WIDTH] == green );
    CHECK( pixels[30 * HIRES_PIXEL_WIDTH] == black );
    CHECK( pixels[42 * HIRES_PIXEL_WIDTH] == white );
    CHECK( pixels[43 * HIRES_PIXEL_WIDTH] == white );
    CHECK( pixels[44 * HIRES_PIXEL_WIDTH] == black );
    CHECK( pixels[45 * HIRES_PIXEL_WIDTH] == white );
    CHECK( pixels[46 * HIRES_PIXEL_WIDTH] == white );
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
    check_mouse_card( board, window );
    check_hires();

    SDL_Event close = { .window = { .type = SDL_WINDOWEVENT, .windowID = window,
                                    .event = SDL_WINDOWEVENT_CLOSE } };
    CHECK( SDL_PushEvent( &close ) == 1 );
    CHECK( !emulator_platform_process() );
    emulator_platform_shutdown();
    CHECK( SDL_WasInit( SDL_INIT_VIDEO ) == 0 );
    return EXIT_SUCCESS;
}
