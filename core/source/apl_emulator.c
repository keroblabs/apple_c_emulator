//
//  apl_emulator.c
//  AppleEmulator
//
//  Created by Marcio Cherobim on 07/04/2014.
//  Copyright (c) 2014 Marcio Cherobim. All rights reserved.
//

#include "apl_emulator.h"
#include "disc_drive.h"
#include "emulator_platform.h"
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <sys/stat.h>
#include <unistd.h>

static board_data_t board_data;
static const char * image_directory;

static void print_handler( char * data )
{
    fputs( data, stdout );
}

static int open_floppy_for_update( const char * path, struct stat * info )
{
    int fd = open( path, O_RDWR | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK );
    if( fd < 0 ) return -1;

    if( fstat( fd, info ) == 0 )
    {
        if( S_ISREG( info->st_mode ) && info->st_nlink == 1 && (info->st_mode & 0222) &&
            info->st_size == FLOPPY_IMAGE_SIZE )
        {
            return fd;
        }
        errno = EACCES;
    }

    int error = errno;
    close( fd );
    errno = error;
    return -1;
}

static bool_t same_floppy( const char * path, const struct stat * before )
{
    struct stat after;
    if( lstat( path, &after ) != 0 ) return FALSE;
    return after.st_dev == before->st_dev && after.st_ino == before->st_ino &&
           after.st_size == before->st_size && after.st_ctim.tv_sec == before->st_ctim.tv_sec &&
           after.st_ctim.tv_nsec == before->st_ctim.tv_nsec;
}

static uint32_t write_floppy_sector( const char * path, uint32_t pos, const uint8_t * data, uint32_t size )
{
    if( size != FLOPPY_SECTOR_SIZE || pos % FLOPPY_SECTOR_SIZE != 0 ||
        pos > FLOPPY_IMAGE_SIZE - FLOPPY_SECTOR_SIZE || data == NULL )
    {
        fprintf( stderr, "Invalid floppy sector write to %s at offset %u\n", path, (unsigned)pos );
        return 0;
    }

    struct stat original;
    int fd = open_floppy_for_update( path, &original );
    if( fd < 0 )
    {
        perror( path );
        return 0;
    }

    FILE * source = fdopen( fd, "rb" );
    if( source == NULL )
    {
        perror( path );
        close( fd );
        return 0;
    }

    bool_t ready = FALSE;
    uint8_t * image = malloc( FLOPPY_IMAGE_SIZE );
    if( image == NULL ) perror( "Allocating a floppy image snapshot" );
    else if( fread( image, 1, FLOPPY_IMAGE_SIZE, source ) != FLOPPY_IMAGE_SIZE )
        fprintf( stderr, "Could not read the full floppy image: %s\n", path );
    else ready = TRUE;
    if( fclose( source ) != 0 )
    {
        perror( path );
        ready = FALSE;
    }

    char temporary[PATH_MAX];
    int length = snprintf( temporary, sizeof( temporary ), "%s.write-XXXXXX", path );
    if( ready && (length < 0 || (size_t)length >= sizeof( temporary )) )
    {
        fprintf( stderr, "Floppy image path is too long to save: %s\n", path );
        ready = FALSE;
    }

    if( ready )
    {
        memcpy( image + pos, data, size );
        fd = mkstemp( temporary );
        if( fd < 0 )
        {
            perror( temporary );
            ready = FALSE;
        }
        else
        {
            FILE * replacement = fdopen( fd, "wb" );
            if( replacement == NULL )
            {
                perror( temporary );
                close( fd );
                ready = FALSE;
            }
            else
            {
                ready = fwrite( image, 1, FLOPPY_IMAGE_SIZE, replacement ) == FLOPPY_IMAGE_SIZE &&
                        fflush( replacement ) == 0 && fchmod( fd, original.st_mode & 0777 ) == 0 &&
                        fsync( fd ) == 0;
                if( !ready ) perror( temporary );
                if( fclose( replacement ) != 0 )
                {
                    if( ready ) perror( temporary );
                    ready = FALSE;
                }
            }

            if( ready && !same_floppy( path, &original ) )
            {
                fprintf( stderr, "Floppy image changed during save: %s\n", path );
                ready = FALSE;
            }
            if( ready && rename( temporary, path ) != 0 )
            {
                perror( path );
                ready = FALSE;
            }
            if( !ready && unlink( temporary ) != 0 ) perror( temporary );
        }
    }
    free( image );
    return ready ? size : 0;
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
    if( mode == Disc_Mode_FloppyWritable )
    {
        struct stat info;
        int fd = open_floppy_for_update( path, &info );
        if( fd < 0 ) return FALSE;
        close( fd );
        return TRUE;
    }
    if( mode == Disc_Mode_WriteFloppySector ) return write_floppy_sector( path, pos, buffer, size );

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
