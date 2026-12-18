//
//  main.c
//  AppleEmulator
//
//  Created by Marcio Cherobim on 07/04/2014.
//  Copyright (c) 2014 Marcio Cherobim. All rights reserved.
//

#include "emulator_platform.h"
#include "system_timer.h"
#include "socket_dma.h"
#include "apl_emulator.h"
#include "disc_drive.h"
#include "commands.h"
#include "cmd_default.h"
#include "cmd_brkpoint.h"

int main( int argc, char ** argv )
{
    const char * images = NULL;
    bool_t network = FALSE;
    for( int index = 1; index < argc; index++ )
    {
        if( strcmp( argv[index], "--images" ) == 0 && index + 1 < argc )
        {
            images = argv[++index];
        }
        else if( strcmp( argv[index], "--network" ) == 0 )
        {
            network = TRUE;
        }
        else
        {
            bool_t help = strcmp( argv[index], "--help" ) == 0;
            fprintf( help ? stdout : stderr, "Usage: %s [--images DIRECTORY] [--network]\n", argv[0] );
            return help ? EXIT_SUCCESS : EXIT_FAILURE;
        }
    }

    board_data_t * board = apl_emulator_init( images );
    if( board == NULL ) return EXIT_FAILURE;

    if( network )
    {
        console_init();
        commands_add_default();
        commands_add_breakpoint();
        if( console_listen_telnet( 2555 ) == NULL || !socket_dma_init() )
        {
            fputs( "Could not start the local debugger and DMA listeners\n", stderr );
            emulator_platform_shutdown();
            return EXIT_FAILURE;
        }
    }

    uint64_t host_poll_us = 0;
    while( board->is_running )
    {
        if( system_timer_deadline_reached( host_poll_us ) )
        {
            if( !emulator_platform_process() ) break;
            if( network )
            {
                console_process();
                socket_dma_process();
            }
            host_poll_us = system_timer_deadline_after_ms( 1 );
        }
        board_execute();
    }

    disc_drive_reset();
    emulator_platform_shutdown();
    return EXIT_SUCCESS;
}

