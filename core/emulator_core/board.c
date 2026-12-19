#include "datatypes.h"
#include "board.h"
#include "io_addr.h"
#include "cpu.h"
#include "system_timer.h"
#include "debug.h"

#include "paddles.h"
#include "keyboard.h"
#include "video.h"
#include "sw_switch.h"
#include "ram_ctrl.h"
#include "disc_drive.h"
#include "hard_drive.h"
#include "clock_card.h"
#include "mouse.h"
#include "mouse_spi.h"
#include "led_frame.h"
#include "printer.h"
#include "serial.h"

//////////////////////////////////////////////////////////////////////////////////////

static board_data_t * board;
static uint64_t benchmark_deadline_us;
static uint32_t cpu_benchmark;
static uint32_t video_benchmark;
static uint32_t video_update;
static bool_t show_benchmarks;

//////////////////////////////////////////////////////////////////////////////////////

uint32_t board_disc_image_access( const char * handler, uint8_t mode, uint32_t pos, uint8_t * buffer, uint32_t size )
{
    return board->p_disc_access( handler, mode, pos, buffer, size );
}

uint8_t board_loop( uint32_t cycle )
{
	if( system_timer_deadline_reached( benchmark_deadline_us ) )
	{
		benchmark_deadline_us = system_timer_deadline_after_ms( 1000 );

		#ifdef ENABLE_VIDEO
		video_benchmark = video_benchmark_read();
		video_update = video_rate_read();
		#else
		video_benchmark = 0;
		video_update = 0;
		#endif

		uint32_t cpu_usage = cpu_usage_read();
		cpu_benchmark = cpu_benchmark_read();

		if( show_benchmarks == TRUE )
		{
			//printf( "CPU = %d Hz (%d) - Video = %d hz (%d)\n", cpu_benchmark_read(), cpu_usage_read(), video_benchmark_read(), video_update );
			sprintf( debug_temp_string, "CPU = %d Hz (Host on %d%%) - Video = %d hz (%d)\r\n", cpu_benchmark, cpu_usage, video_benchmark, video_update );
			board->p_print( debug_temp_string );
		}

		cpu_benchmark_reset();

		#ifdef ENABLE_VIDEO
		video_benchmark_reset();
		#endif
	}

	return STATUS_NONE;
}

void board_print_benchmark( dump_hdl_t dump_hdl )
{
	//sprintf( debug_temp_string, "CPU = %d Hz (%d) - Video = %d hz (%d)\n", cpu_benchmark, cpu_usage, video_benchmark, video_update );
	//dump_hdl( debug_temp_string );

	if( show_benchmarks == FALSE )
	{
	    show_benchmarks = TRUE;
        cpu_benchmark_reset();
        #ifdef ENABLE_VIDEO
        video_benchmark_reset();
        video_rate_read();
        #endif
        benchmark_deadline_us = system_timer_deadline_after_ms( 1000 );
	}
	else
	{
	    show_benchmarks = FALSE;
        benchmark_deadline_us = SYSTEM_TIMER_DISARMED;
	}
}

bool_t board_startup( board_data_t * p_board )
{
	board = p_board;
	board->is_running = FALSE;

	// default loop handler
	board->p_loop = board_loop;

	// default values
	show_benchmarks = FALSE;
	benchmark_deadline_us = SYSTEM_TIMER_DISARMED;

	if( !system_timer_init() ) return FALSE;

    // initialize memory system
    memory_init( board );
    
    // initialize CPU
    cpu_init( board );

	// initialize devices installed in the board
	if( !ram_ctrl_init( board ) ) return FALSE;
	sw_switch_init( board );
	#ifdef ENABLE_VIDEO
	video_init( board );
    board->sw_switch[SW_VIDEOZOOM] = TRUE;
	#endif
	paddle_init( board );
	keyboard_init( board );
	disc_drive_init( board );
	hdd_drive_init( board );
	clock_card_init( board );
	//mouse_card_init( board );
	mouse_spi_init( board );
	printer_init( board );
	serial_init( board );

	// install peripherals
	disc_insert_drive( 6, Sector_Order_DSK );
	hdd_insert_drive( 7 );
	printer_insert( 1 );
	serial_insert( 2 );
	clock_card_insert( 4 );
	//mouse_card_insert( 5 );
	mouse_spi_insert( 5 );

	// start with turbo mode off
	cpu_turbo_mode( FALSE );

	board_reset();
	board->is_running = TRUE;
	return TRUE;
}

loop_hdl_t board_hook_loop( loop_hdl_t new_hook )
{
    loop_hdl_t ret = board->p_loop;
    board->p_loop = new_hook;
    return ret;
}

void board_reset( void )
{
	disc_drive_reset();
	cpu_reset();
	sw_switch_reset();
}

void board_execute( void )
{
	cpu_execute();
}
