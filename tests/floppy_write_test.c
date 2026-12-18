#include "apl_emulator.h"
#include "cpu.h"
#include "disc_drive.h"
#include "emulator_platform.h"
#include "io_addr.h"
#include "ram_ctrl.h"
#include <sys/stat.h>
#include <unistd.h>

#define CHECK(condition) do { \
    if( !(condition) ) { \
        fprintf( stderr, "%s:%d: %s failed\n", __FILE__, __LINE__, #condition ); \
        exit( EXIT_FAILURE ); \
    } \
} while( 0 )

enum
{
    CODE = 0x2000, MOTOR_OFF = 0xc0e8, MOTOR_ON = 0xc0e9, DRIVE_1 = 0xc0ea, DRIVE_2 = 0xc0eb,
    SHIFT = 0xc0ec, LOAD = 0xc0ed, READ_MODE = 0xc0ee, WRITE_MODE = 0xc0ef
};

static char fixture[] = "floppy-test-XXXXXX";
static const char drive_one[] = "disks/prodos.dsk";
static const char drive_two[] = "inbox/GeoCalc v2.1 disk 1B.dsk";
static uint8_t expected[FLOPPY_IMAGE_SIZE];
static uint16_t pc;

static void fixture_path( char * path, size_t capacity, const char * relative )
{
    int length = snprintf( path, capacity, "%s/%s", fixture, relative );
    CHECK( length >= 0 && (size_t)length < capacity );
}

static void cleanup( void )
{
    const char * files[] = { drive_one, drive_two, "rom/APPLE2E.ROM", "rom/clock_fw.bin",
                            "rom/hdd_fw.bin", "rom/mouse_fw.bin", "rom/printer_fw.bin", "fw" };
    const char * dirs[] = { "rom", "disks", "inbox" };
    char path[128];
    for( size_t i = 0; i < SIZE_OF_ARRAY( files ); i++ )
    {
        fixture_path( path, sizeof( path ), files[i] );
        unlink( path );
    }
    for( size_t i = 0; i < SIZE_OF_ARRAY( dirs ); i++ )
    {
        fixture_path( path, sizeof( path ), dirs[i] );
        rmdir( path );
    }
    rmdir( fixture );
}

static void make_file( const char * relative, const uint8_t * data, size_t size )
{
    char path[128];
    fixture_path( path, sizeof( path ), relative );
    FILE * file = fopen( path, "wb" );
    CHECK( file != NULL && fwrite( data, 1, size, file ) == size && fclose( file ) == 0 );
}

static void check_image( const char * relative, size_t size )
{
    char path[128];
    fixture_path( path, sizeof( path ), relative );
    FILE * file = fopen( path, "rb" );
    CHECK( file != NULL );
    uint8_t chunk[FLOPPY_SECTOR_SIZE];
    for( size_t pos = 0; pos < size; pos += sizeof( chunk ) )
    {
        size_t count = MIN( sizeof( chunk ), size - pos );
        if( fread( chunk, 1, count, file ) != count || memcmp( chunk, expected + pos, count ) != 0 )
        {
            fprintf( stderr, "%s differs from expected at sector offset %zu\n", path, pos );
            exit( EXIT_FAILURE );
        }
    }
    CHECK( fgetc( file ) == EOF && !ferror( file ) && fclose( file ) == 0 );
}

static void make_record( const uint8_t * sector, uint8_t * record )
{
    const uint8_t gcr[] = {
        0x96, 0x97, 0x9a, 0x9b, 0x9d, 0x9e, 0x9f, 0xa6, 0xa7, 0xab, 0xac, 0xad, 0xae, 0xaf, 0xb2, 0xb3,
        0xb4, 0xb5, 0xb6, 0xb7, 0xb9, 0xba, 0xbb, 0xbc, 0xbd, 0xbe, 0xbf, 0xcb, 0xcd, 0xce, 0xcf, 0xd3,
        0xd6, 0xd7, 0xd9, 0xda, 0xdb, 0xdc, 0xdd, 0xde, 0xdf, 0xe5, 0xe6, 0xe7, 0xe9, 0xea, 0xeb, 0xec,
        0xed, 0xee, 0xef, 0xf2, 0xf3, 0xf4, 0xf5, 0xf6, 0xf7, 0xf9, 0xfa, 0xfb, 0xfc, 0xfd, 0xfe, 0xff
    };
    uint8_t group[342] = { 0 };
    for( size_t i = 0; i < FLOPPY_SECTOR_SIZE; i++ )
    {
        unsigned low = ((sector[i] & 1u) << 1) | ((sector[i] & 2u) >> 1);
        group[i % 86] |= low << (2 * (i / 86));
        group[86 + i] = sector[i] >> 2;
    }
    *record++ = 0xd5;
    *record++ = 0xaa;
    *record++ = 0xad;
    uint8_t previous = 0;
    for( size_t i = 0; i < SIZE_OF_ARRAY( group ); i++ )
    {
        *record++ = gcr[previous ^ group[i]];
        previous = group[i];
    }
    *record++ = gcr[previous];
    *record++ = 0xde;
    *record++ = 0xaa;
    *record = 0xeb;
}

static void find_address( uint8_t track, uint8_t sector )
{
    uint32_t prologue = 0;
    for( unsigned i = 0; i < 8192; i++ )
    {
        prologue = ((prologue << 8) | memory_read_io( SHIFT )) & 0xffffffu;
        if( prologue != 0xd5aa96u ) continue;

        uint8_t address[4];
        for( size_t j = 0; j < SIZE_OF_ARRAY( address ); j++ )
        {
            uint8_t hi = memory_read_io( SHIFT );
            address[j] = (uint8_t)((((uint16_t)hi << 1) | 1) & memory_read_io( SHIFT ));
        }
        CHECK( address[1] == track );
        CHECK( memory_read_io( SHIFT ) == 0xde );
        CHECK( memory_read_io( SHIFT ) == 0xaa );
        if( address[2] == sector ) return;
    }
    CHECK( FALSE );
}

static void emit( uint8_t value )
{
    *ram_get_dma_pointer( pc++ ) = value;
}

static void access_io( uint8_t opcode, uint16_t address )
{
    emit( opcode );
    emit( (uint8_t)address );
    emit( address >> 8 );
}

static void emit_record( const uint8_t * bytes, size_t size )
{
    for( size_t i = 0; i < size; i++ )
    {
        emit( 0xa9 );                  /* LDA #byte */
        emit( bytes[i] );
        access_io( 0x59, 0x7fff );    /* EOR $7FFF,Y: ProDOS relies on the page-cross cycle. */
        emit( 0x24 );                 /* BIT $00 */
        emit( 0x00 );
        access_io( 0x8d, LOAD );      /* STA Q6H */
        access_io( 0x2c, SHIFT );     /* BIT Q6L */
        for( unsigned j = 0; j < 7; j++ ) emit( 0xea );
    }
}

static void guest_write( const uint8_t * bytes, size_t size, uint8_t index, uint16_t finish )
{
    *ram_get_dma_pointer( 0x7fff ) = 0;
    *ram_get_dma_pointer( 0x8000 ) = 0;
    pc = CODE;
    emit( 0xa0 );                     /* LDY #index */
    emit( index );
    access_io( 0x2c, WRITE_MODE );
    emit_record( bytes, size );
    for( unsigned i = 0; i < 16; i++ ) emit( 0xea );
    access_io( 0x2c, finish );
    cpu_turbo_mode( TRUE );
    regsrec_t regs;
    for( unsigned i = 0; i < 10000; i++ )
    {
        cpu_get_regs( &regs );
        if( regs.pc == pc ) return;
        board_execute();
    }
    CHECK( FALSE );
}

static void select_drive( uint16_t drive )
{
    board_reset();
    memory_read_io( drive );
    memory_read_io( MOTOR_ON );
    memory_read_io( READ_MODE );
}

int main( int argc, char ** argv )
{
    CHECK( argc == 2 && mkdtemp( fixture ) != NULL );
    CHECK( atexit( cleanup ) == 0 );
    char path[128];
    const char * dirs[] = { "disks", "inbox", "rom" };
    for( size_t i = 0; i < SIZE_OF_ARRAY( dirs ); i++ )
    {
        fixture_path( path, sizeof( path ), dirs[i] );
        CHECK( mkdir( path, 0700 ) == 0 );
    }
    fixture_path( path, sizeof( path ), "fw" );
    CHECK( symlink( argv[1], path ) == 0 );

    uint8_t rom[ROM_SIZE] = { 0 };
    rom[ROM_SIZE - 4] = CODE & 0xff;
    rom[ROM_SIZE - 3] = CODE >> 8;
    make_file( "rom/APPLE2E.ROM", rom, sizeof( rom ) );
    for( size_t i = 0; i < sizeof( expected ); i++ ) expected[i] = (i * 13 + i / 263) & 0xff;
    make_file( drive_one, expected, sizeof( expected ) );
    make_file( drive_two, expected, sizeof( expected ) );
    CHECK( apl_emulator_init( fixture ) != NULL );

    uint8_t sector[FLOPPY_SECTOR_SIZE], record[349];
    for( size_t i = 0; i < sizeof( sector ); i++ ) sector[i] = (i * 73 + i / 7) & 0xff;
    make_record( sector, record );

    select_drive( DRIVE_1 );
    for( unsigned phase = 1; phase <= 4; phase++ )
    {
        memory_read_io( 0xc0e1 + 2 * (phase & 3) );
        memory_read_io( 0xc0e0 + 2 * ((phase - 1) & 3) );
    }
    find_address( 2, 3 );
    guest_write( record, sizeof( record ), 1, READ_MODE ); /* 32 cycles between strobes */
    check_image( drive_two, sizeof( expected ) );
    memcpy( expected + (2 * FLOPPY_SECTORS_PER_TRACK + 6) * FLOPPY_SECTOR_SIZE, sector, sizeof( sector ) );
    check_image( drive_one, sizeof( expected ) );

    select_drive( DRIVE_1 );
    find_address( 2, 8 );
    guest_write( record, sizeof( record ), 0, READ_MODE ); /* 31 cycles without the page crossing */
    check_image( drive_one, sizeof( expected ) );

    select_drive( DRIVE_1 );
    find_address( 2, 8 );
    guest_write( record, 200, 1, DRIVE_2 );
    check_image( drive_one, sizeof( expected ) );

    select_drive( DRIVE_1 );
    find_address( 2, 8 );
    size_t checksum = sizeof( record ) - 4;
    record[checksum] = record[checksum] == 0x96 ? 0x97 : 0x96;
    guest_write( record, sizeof( record ), 1, MOTOR_OFF );
    check_image( drive_one, sizeof( expected ) );

    fixture_path( path, sizeof( path ), drive_one );
    CHECK( chmod( path, 0400 ) == 0 );
    select_drive( DRIVE_1 );
    CHECK( memory_read_io( LOAD ) & 0x80 );
    find_address( 2, 8 );
    make_record( sector, record );
    guest_write( record, sizeof( record ), 1, READ_MODE );
    check_image( drive_one, sizeof( expected ) );

    make_file( drive_two, expected, sizeof( expected ) - 1 );
    select_drive( DRIVE_2 );
    CHECK( memory_read_io( LOAD ) & 0x80 );
    find_address( 0, 3 );
    guest_write( record, sizeof( record ), 1, READ_MODE );
    check_image( drive_two, sizeof( expected ) - 1 );

    disc_drive_reset();
    emulator_platform_shutdown();
    return EXIT_SUCCESS;
}
