//
//  apl_emulator.c
//  AppleEmulator
//
//  Created by Marcio Cherobim on 07/04/2014.
//  Copyright (c) 2014 Marcio Cherobim. All rights reserved.
//

#include "apl_emulator.h"
#include "emulator_platform.h"
#include <errno.h>
#include <limits.h>

static board_data_t board_data;
static const char * image_directory;

static void print_handler( char * data )
{
    fputs( data, stdout );
}

static uint32_t disc_image_entry_point( const char * handler, uint8_t mode, uint32_t pos, uint8_t * buffer, uint32_t size )
{
    char path[PATH_MAX];
    int length = snprintf( path, sizeof( path ), "%s/%s", image_directory, handler );
    if( length < 0 || (size_t)length >= sizeof( path ) )
    {
        fprintf( stderr, "Emulator image path is too long: %s/%s\n", image_directory, handler );
        return 0;
    }

    if( mode == Disc_Mode_Remove )
    {
        int result = remove( path );
        if( result != 0 && errno != ENOENT ) perror( path );
        return (uint32_t)result;
    }

    FILE * file;
    switch( mode )
    {
        case Disc_Mode_Read:
        case Disc_Mode_Size:
            file = fopen( path, "rb" );
            break;
        case Disc_Mode_Append:
            file = fopen( path, "ab" );
            break;
        case Disc_Mode_Write:
            file = fopen( path, "r+b" );
            if( file == NULL && errno == ENOENT ) file = fopen( path, "wb" );
            break;
        default:
            fprintf( stderr, "Invalid access mode %u for %s\n", mode, path );
            return 0;
    }

    if( file == NULL )
    {
        /* Missing media and not-yet-built firmware are normal read/size results. */
        if( errno != ENOENT || (mode != Disc_Mode_Read && mode != Disc_Mode_Size) ) perror( path );
        return 0;
    }

    uint32_t result = 0;
    if( mode == Disc_Mode_Size )
    {
        if( fseeko( file, 0, SEEK_END ) != 0 ) perror( path );
        else
        {
            off_t end = ftello( file );
            if( end < 0 ) perror( path );
            else if( (uintmax_t)end > UINT32_MAX ) fprintf( stderr, "Image is too large: %s\n", path );
            else result = (uint32_t)end;
        }
    }
    else if( pos != 0 && mode != Disc_Mode_Append && fseeko( file, pos, SEEK_SET ) != 0 )
    {
        perror( path );
    }
    else if( mode == Disc_Mode_Read )
    {
        result = (uint32_t)fread( buffer, 1, size, file );
        if( ferror( file ) ) perror( path );
    }
    else
    {
        result = (uint32_t)fwrite( buffer, 1, size, file );
        if( result != size ) perror( path );
    }

    if( fclose( file ) != 0 )
    {
        perror( path );
        return 0;
    }
    return result;
}

board_data_t * apl_emulator_init( const char * images )
{
    if( images != NULL && images[0] == '\0' )
    {
        fputs( "The emulator image directory cannot be empty\n", stderr );
        return NULL;
    }

    image_directory = images != NULL ? images : APPLE_IMAGE_DIR;
    printf( "Using images from %s\n", image_directory );
    if( !emulator_platform_init( LCD_WIDTH, LCD_HEIGHT ) ) return NULL;

    memset( &board_data, 0, sizeof( board_data ) );
    board_data.p_print = print_handler;
    board_data.p_disc_access = disc_image_entry_point;

    if( !board_startup( &board_data ) )
    {
        emulator_platform_shutdown();
        return NULL;
    }
    return &board_data;
}
