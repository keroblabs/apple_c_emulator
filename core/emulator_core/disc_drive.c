#include "disc_drive.h"
#include "board.h"
#include "io_addr.h"
#include "cpu.h"
#include "ram_ctrl.h"
#include "led_frame.h"
#include "system_timer.h"

//////////////////////////////////////////////////////////////////////////////////////

#define DRIVES					            2
#define TRACK_BUFFER_SIZE                   ( FLOPPY_SECTORS_PER_TRACK * FLOPPY_SECTOR_SIZE )
#define NIBBLES_PER_SECTOR                  343
#define TRACK_LEAD_IN                       48
#define ADDRESS_FIELD_SIZE                  14
#define DATA_FIELD_OFFSET                   ( ADDRESS_FIELD_SIZE + 6 )
#define SECTOR_RECORD_SIZE                  ( DATA_FIELD_OFFSET + 3 + NIBBLES_PER_SECTOR + 3 + 27 )
#define NO_SECTOR                           UINT8_MAX

#define BIT_CYCLES                          4
#define BYTE_CYCLES                         ( 8 * BIT_CYCLES )
#define MAX_FIELD_BYTE_GAP                  ( 11 * BIT_CYCLES )
#define ADDRESS_WRITE_WINDOW                ( SECTOR_RECORD_SIZE * BYTE_CYCLES )

#define ADDVALUE(a) 						value = (value << 2) |        \
                            						(((a) & 0x01) << 1) | \
													(((a) & 0x02) >> 1)

#define CODE44A(a) 							((((a) >> 1) & 0x55) | 0xAA)
#define CODE44B(a) 							(((a) & 0x55) | 0xAA)

//////////////////////////////////////////////////////////////////////////////////////

//#define DEFAULT_DISC_IMAGE_S6D1             "disk_boot/boot_s6d1.dsk"
//#define DEFAULT_DISC_IMAGE_S6D2             "disk_boot/boot_s6d2.dsk"
//#define DEFAULT_DISC_IMAGE_S6D1             "inbox/GeoCalc v2.1 disk 1A.dsk"
//#define DEFAULT_DISC_IMAGE_S6D2             "inbox/GeoCalc v2.1 disk 1B.dsk"
#define DEFAULT_DISC_IMAGE_S6D1             "disks/prodos.dsk"
#define DEFAULT_DISC_IMAGE_S6D2             "inbox/GeoCalc v2.1 disk 1B.dsk"

//////////////////////////////////////////////////////////////////////////////////////

typedef struct _disc_info_t
{
	bool_t track_ready;

	uint8_t step_phase;
	uint8_t curr_phase;
	uint8_t sector_order;

    char curr_hdl[256];

	uint32_t curr_block;
	uint32_t data_offset;
	uint32_t block_size;
    uint8_t read_sector;
    uint32_t address_cycle;

    uint8_t track_buffer[TRACK_LEAD_IN + FLOPPY_SECTORS_PER_TRACK * SECTOR_RECORD_SIZE];

} disc_info_t;

//////////////////////////////////////////////////////////////////////////////////////

typedef enum
{
    WRITE_GAP,
    WRITE_ADDRESS,
    WRITE_DATA,
} write_field_t;

typedef struct
{
    bool_t enabled, latched, shifting, started, reported;
    uint8_t latch, shift_byte, sector;
    uint32_t shift_cycle, address_cycle, prologue;
    write_field_t field;
    size_t length;
    uint8_t record[NIBBLES_PER_SECTOR + 3];
} disc_write_t;

//////////////////////////////////////////////////////////////////////////////////////

const static uint8_t disk_drive_fw[4096] =
{
	0xA2,0x20,0xA0,0x00,0xA2,0x03,0x86,0x3C,0x8A,0x0A,0x24,0x3C,0xF0,0x10,0x05,0x3C,
	0x49,0xFF,0x29,0x7E,0xB0,0x08,0x4A,0xD0,0xFB,0x98,0x9D,0x56,0x03,0xC8,0xE8,0x10,
	0xE5,0x20,0x58,0xFF,0xBA,0xBD,0x00,0x01,0x0A,0x0A,0x0A,0x0A,0x85,0x2B,0xAA,0xBD,
	0x8E,0xC0,0xBD,0x8C,0xC0,0xBD,0x8A,0xC0,0xBD,0x89,0xC0,0xA0,0x50,0xBD,0x80,0xC0,
	0x98,0x29,0x03,0x0A,0x05,0x2B,0xAA,0xBD,0x81,0xC0,0xA9,0x56,0x20,0xA8,0xFC,0x88,
	0x10,0xEB,0x85,0x26,0x85,0x3D,0x85,0x41,0xA9,0x08,0x85,0x27,0x18,0x08,0xBD,0x8C,
	0xC0,0x10,0xFB,0x49,0xD5,0xD0,0xF7,0xBD,0x8C,0xC0,0x10,0xFB,0xC9,0xAA,0xD0,0xF3,
	0xEA,0xBD,0x8C,0xC0,0x10,0xFB,0xC9,0x96,0xF0,0x09,0x28,0x90,0xDF,0x49,0xAD,0xF0,
	0x25,0xD0,0xD9,0xA0,0x03,0x85,0x40,0xBD,0x8C,0xC0,0x10,0xFB,0x2A,0x85,0x3C,0xBD,
	0x8C,0xC0,0x10,0xFB,0x25,0x3C,0x88,0xD0,0xEC,0x28,0xC5,0x3D,0xD0,0xBE,0xA5,0x40,
	0xC5,0x41,0xD0,0xB8,0xB0,0xB7,0xA0,0x56,0x84,0x3C,0xBC,0x8C,0xC0,0x10,0xFB,0x59,
	0xD6,0x02,0xA4,0x3C,0x88,0x99,0x00,0x03,0xD0,0xEE,0x84,0x3C,0xBC,0x8C,0xC0,0x10,
	0xFB,0x59,0xD6,0x02,0xA4,0x3C,0x91,0x26,0xC8,0xD0,0xEF,0xBC,0x8C,0xC0,0x10,0xFB,
	0x59,0xD6,0x02,0xD0,0x87,0xA0,0x00,0xA2,0x56,0xCA,0x30,0xFB,0xB1,0x26,0x5E,0x00,
	0x03,0x2A,0x5E,0x00,0x03,0x2A,0x91,0x26,0xC8,0xD0,0xEE,0xE6,0x27,0xE6,0x3D,0xA5,
	0x3D,0xCD,0x00,0x08,0xA6,0x2B,0x90,0xDB,0x4C,0x01,0x08,0x00,0x00,0x00,0x00,0x00,
};

const static uint8_t diskbyte[ 0x40 ] = 
{ 
	0x96, 0x97, 0x9A, 0x9B, 0x9D, 0x9E, 0x9F, 0xA6,
	0xA7, 0xAB, 0xAC, 0xAD, 0xAE, 0xAF, 0xB2, 0xB3,
	0xB4, 0xB5, 0xB6, 0xB7, 0xB9, 0xBA, 0xBB, 0xBC,
	0xBD, 0xBE, 0xBF, 0xCB, 0xCD, 0xCE, 0xCF, 0xD3,
	0xD6, 0xD7, 0xD9, 0xDA, 0xDB, 0xDC, 0xDD, 0xDE,
	0xDF, 0xE5, 0xE6, 0xE7, 0xE9, 0xEA, 0xEB, 0xEC,
	0xED, 0xEE, 0xEF, 0xF2, 0xF3, 0xF4, 0xF5, 0xF6,
	0xF7, 0xF9, 0xFA, 0xFB, 0xFC, 0xFD, 0xFE, 0xFF
};

const static uint8_t sectornumber[][FLOPPY_SECTORS_PER_TRACK] =
{
	{	0x00, 0x08, 0x01, 0x09, 0x02, 0x0A, 0x03, 0x0B,
		0x04, 0x0C, 0x05, 0x0D, 0x06, 0x0E, 0x07, 0x0F },
		
	{	0x00, 0x07, 0x0E, 0x06, 0x0D, 0x05, 0x0C, 0x04,
		0x0B, 0x03, 0x0A, 0x02, 0x09, 0x01, 0x08, 0x0F },
};

//////////////////////////////////////////////////////////////////////////////////////

static uint8_t sixbitbyte[256];

static uint8_t curr_drive;
static disc_info_t disc_info[DRIVES];

static bool_t motor_on, q6_high, q7_high;
static disc_write_t writer;

static loop_hdl_t local_loop;
static co_proc_hdl_t local_co_proc;
static uint64_t disc_led_deadline_us;

static uint8_t nibble_buffer1[512];
static uint8_t nibble_buffer2[512];

//////////////////////////////////////////////////////////////////////////////////////

static void gen_sixbit_table( void )
{
	// GENERATE A TABLE FOR CONVERTING
	// DISK BYTES BACK INTO 6-BIT BYTES
	int loop = 0;

	memset( sixbitbyte, 0xff, sizeof( sixbitbyte ) );

	while (loop < 0x40) 
	{
		sixbitbyte[diskbyte[loop]] = loop << 2;
		loop++;
	}
}

static void encode_62( uint8_t * input_byte, uint8_t * output_nibble ) 
{
	// CONVERT THE 256 8-BIT BYTES INTO 342 6-BIT BYTES, WHICH WE STORE
	// STARTING AT 4K INTO THE WORK BUFFER.
	{
		uint8_t * sectorbase = input_byte;
		uint8_t * resultptr  = nibble_buffer1;
		uint8_t   offset     = 0xAC;

		while (offset != 0x02) 
		{
			uint8_t value = 0;

			ADDVALUE(*(sectorbase+offset));  offset -= 0x56;
			ADDVALUE(*(sectorbase+offset));  offset -= 0x56;
			ADDVALUE(*(sectorbase+offset));  offset -= 0x53;

			*(resultptr++) = value << 2;
		}

		*(resultptr-2) &= 0x3F;
		*(resultptr-1) &= 0x3F;

		offset = 0;

		do
		{
			*(resultptr++) = *(sectorbase+(offset++));
		} while (offset);
	}

	// EXCLUSIVE-OR THE ENTIRE DATA BLOCK WITH ITSELF OFFSET BY ONE BYTE,
	// CREATING A 343RD BYTE WHICH IS USED AS A CHECKSUM.  STORE THE NEW
	// BLOCK OF 343 BYTES STARTING AT 5K INTO THE WORK BUFFER.
	{
		uint8_t   savedval  = 0;
		uint8_t * sourceptr = nibble_buffer1;
		uint8_t * resultptr = nibble_buffer2;

		int    loop      = 342;

		while (loop--) 
		{
			*(resultptr++) = savedval ^ *sourceptr;
			savedval = *(sourceptr++);
		}

		*resultptr = savedval;
	}

	// USING A LOOKUP TABLE, CONVERT THE 6-BIT BYTES INTO DISK BYTES.  A VALID
	// DISK BYTE IS A BYTE THAT HAS THE HIGH BIT SET, AT LEAST TWO ADJACENT
	// BITS SET (EXCLUDING THE HIGH BIT), AND AT MOST ONE PAIR OF CONSECUTIVE
	// ZERO BITS.  THE CONVERTED BLOCK OF 343 BYTES IS STORED STARTING AT 4K
	// INTO THE WORK BUFFER.
	{
		uint8_t * sourceptr = nibble_buffer2;
		uint8_t * resultptr = output_nibble;
		int       loop      = 343;

		while (loop--)
		{
			*(resultptr++) = diskbyte[(*(sourceptr++)) >> 2];
		}
	}
}

static bool_t decode_62( const uint8_t * input_nibble, uint8_t * output_byte )
{
    uint8_t checksum = 0;
    for( size_t index = 0; index < NIBBLES_PER_SECTOR - 1; index++ )
    {
        uint8_t code = sixbitbyte[input_nibble[index]];
        if( code == 0xff ) return FALSE;
        checksum ^= code;
        nibble_buffer1[index] = checksum;
    }
    if( sixbitbyte[input_nibble[NIBBLES_PER_SECTOR - 1]] != checksum ) return FALSE;

	// CONVERT THE 342 6-BIT BYTES INTO 256 8-BIT BYTES
	{
		uint8_t * lowbitsptr = nibble_buffer1;
		uint8_t * sectorbase = &nibble_buffer1[0x56];
		uint8_t   offset     = 0xAC;

		while (offset != 0x02) 
		{
			if (offset >= 0xAC)
			{
				*(output_byte+offset) = (*(sectorbase+offset) & 0xFC)
									| (((*lowbitsptr) & 0x80) >> 7)
									| (((*lowbitsptr) & 0x40) >> 5);
			}

			offset -= 0x56;
			*(output_byte+offset) = (*(sectorbase+offset) & 0xFC)
								| (((*lowbitsptr) & 0x20) >> 5)
								| (((*lowbitsptr) & 0x10) >> 3);
			offset -= 0x56;
			*(output_byte+offset) = (*(sectorbase+offset) & 0xFC)
								| (((*lowbitsptr) & 0x08) >> 3)
								| (((*lowbitsptr) & 0x04) >> 1);
			offset -= 0x53;
			lowbitsptr++;
		}
	}
    return TRUE;
}

static uint32_t nibblize_track( uint8_t * input, uint8_t * output, uint8_t sector_order, uint32_t track )
{
	uint8_t * imageptr = output;
	uint32_t sector_index;
	uint8_t sector;
	int loop;

	sector = 0;
    
	// WRITE GAP ONE, WHICH CONTAINS 48 SELF-SYNC BYTES
	for( loop = 0; loop < TRACK_LEAD_IN; loop++ ) *(imageptr++) = 0xFF;

	while (sector < FLOPPY_SECTORS_PER_TRACK)
	{
		// WRITE THE ADDRESS FIELD, WHICH CONTAINS:
		//   - PROLOGUE (D5AA96)
		//   - VOLUME NUMBER ("4 AND 4" ENCODED)
		//   - TRACK NUMBER ("4 AND 4" ENCODED)
		//   - SECTOR NUMBER ("4 AND 4" ENCODED)
		//   - CHECKSUM ("4 AND 4" ENCODED)
		//   - EPILOGUE (DEAAEB)
		*(imageptr++) = 0xD5;
		*(imageptr++) = 0xAA;
		*(imageptr++) = 0x96;
		*(imageptr++) = 0xFF;
		*(imageptr++) = 0xFE;

		*(imageptr++) = CODE44A((uint8_t)track);
		*(imageptr++) = CODE44B((uint8_t)track);
		*(imageptr++) = CODE44A(sector);
		*(imageptr++) = CODE44B(sector);
		*(imageptr++) = CODE44A(0xFE ^ ((uint8_t)track) ^ sector);
		*(imageptr++) = CODE44B(0xFE ^ ((uint8_t)track) ^ sector);

		*(imageptr++) = 0xDE;
		*(imageptr++) = 0xAA;
		*(imageptr++) = 0xEB;

		// WRITE GAP TWO, WHICH CONTAINS SIX SELF-SYNC BYTES
		for (loop = 0; loop < 6; loop++) *(imageptr++) = 0xFF;

		// WRITE THE DATA FIELD, WHICH CONTAINS:
		//   - PROLOGUE (D5AAAD)
		//   - 343 6-BIT BYTES OF NIBBLIZED DATA, INCLUDING A 6-BIT CHECKSUM
		//   - EPILOGUE (DEAAEB)
		*(imageptr++) = 0xD5;
		*(imageptr++) = 0xAA;
		*(imageptr++) = 0xAD;

		sector_index = sectornumber[sector_order][sector] << 8;
		encode_62( &input[ sector_index ], imageptr );
		imageptr += NIBBLES_PER_SECTOR;

		*(imageptr++) = 0xDE;
		*(imageptr++) = 0xAA;
		*(imageptr++) = 0xEB;

		// WRITE GAP THREE, WHICH CONTAINS 27 SELF-SYNC BYTES
		for (loop = 0; loop < 27; loop++) *(imageptr++) = 0xFF;

		sector++;
	}

	return ( ( uint32_t )( imageptr - output ) );
}

static bool_t read_track( disc_info_t * drive )
{
    uint8_t data[TRACK_BUFFER_SIZE];
    if( board_disc_image_access( drive->curr_hdl, Disc_Mode_Read, drive->curr_block * TRACK_BUFFER_SIZE,
                                data, sizeof( data ) ) != sizeof( data ) ) return FALSE;

    drive->block_size = nibblize_track( data, drive->track_buffer, drive->sector_order, drive->curr_block );
    drive->data_offset = TRACK_LEAD_IN + 2;
    drive->track_ready = TRUE;
    return TRUE;
}

static uint8_t read_nibble( disc_info_t * drive, uint32_t now )
{
    if( !drive->track_ready && !read_track( drive ) ) return 0xff;

    /* Bind a data-only write to the generated address just read by RWTS. */
    uint32_t offset = drive->data_offset;
    if( offset >= TRACK_LEAD_IN )
    {
        uint32_t in_record = (offset - TRACK_LEAD_IN) % SECTOR_RECORD_SIZE;
        if( in_record == ADDRESS_FIELD_SIZE - 4 )
        {
            drive->read_sector = (offset - TRACK_LEAD_IN) / SECTOR_RECORD_SIZE;
            drive->address_cycle = now;
        }
        else if( in_record == DATA_FIELD_OFFSET + 2 )
        {
            drive->read_sector = NO_SECTOR;
        }
    }
    drive->data_offset = (offset + 1) % drive->block_size;
    return drive->track_buffer[offset];
}

static bool_t image_writable( const disc_info_t * drive )
{
    return board_disc_image_access( drive->curr_hdl, Disc_Mode_FloppyWritable, 0, NULL, 0 ) != 0;
}

static void discard_record( const char * reason )
{
    if( !writer.reported )
    {
        fprintf( stderr, "Disk II drive %u track %u: ignoring %s\n",
                 (unsigned)curr_drive + 1, (unsigned)disc_info[curr_drive].curr_block, reason );
        writer.reported = TRUE;
    }
    writer.field = WRITE_GAP;
    writer.prologue = 0;
    writer.sector = NO_SECTOR;
}

static void write_sector( disc_info_t * drive, uint8_t sector, const uint8_t * nibbles )
{
    uint8_t data[FLOPPY_SECTOR_SIZE];
    if( !decode_62( nibbles, data ) )
    {
        discard_record( "a data field with invalid GCR or checksum" );
        return;
    }

    uint32_t offset = drive->curr_block * TRACK_BUFFER_SIZE +
                      sectornumber[drive->sector_order][sector] * FLOPPY_SECTOR_SIZE;
    if( board_disc_image_access( drive->curr_hdl, Disc_Mode_WriteFloppySector, offset,
                                data, sizeof( data ) ) != sizeof( data ) )
    {
        fprintf( stderr, "Disk II: could not write %s track %u sector %u\n", drive->curr_hdl,
                 (unsigned)drive->curr_block, (unsigned)sector );
        return;
    }

    if( drive->track_ready )
    {
        uint32_t start = TRACK_LEAD_IN + sector * SECTOR_RECORD_SIZE + DATA_FIELD_OFFSET + 3;
        memcpy( drive->track_buffer + start, nibbles, NIBBLES_PER_SECTOR );
        drive->data_offset = start + NIBBLES_PER_SECTOR + 3;
    }
}

static bool_t valid_epilogue( const uint8_t * data )
{
    return data[0] == 0xde && data[1] == 0xaa && data[2] == 0xeb;
}

static uint8_t decode_address( const uint8_t * data, uint32_t track )
{
    uint8_t values[4];
    for( size_t index = 0; index < SIZE_OF_ARRAY( values ); index++ )
    {
        uint8_t hi = data[index * 2], lo = data[index * 2 + 1];
        if( (hi & 0xaa) != 0xaa || (lo & 0xaa) != 0xaa ) return NO_SECTOR;
        values[index] = (uint8_t)((((uint16_t)hi << 1) | 1) & lo);
    }
    if( values[1] != track || values[2] >= FLOPPY_SECTORS_PER_TRACK ||
        (values[0] ^ values[1] ^ values[2]) != values[3] || !valid_epilogue( data + 8 ) )
    {
        return NO_SECTOR;
    }
    return values[2];
}

static void write_nibble( uint8_t byte, uint32_t cycle )
{
    disc_info_t * drive = &disc_info[curr_drive];
    writer.prologue = ((writer.prologue << 8) | byte) & 0xffffffu;
    if( writer.prologue == 0xd5aa96u )
    {
        writer.field = WRITE_ADDRESS;
        writer.sector = NO_SECTOR;
        writer.length = 0;
        return;
    }
    if( writer.prologue == 0xd5aaadu )
    {
        if( writer.field != WRITE_GAP || writer.sector == NO_SECTOR ||
            cycle - writer.address_cycle >= ADDRESS_WRITE_WINDOW )
        {
            discard_record( "a data field without a matching address" );
            return;
        }
        writer.field = WRITE_DATA;
        writer.length = 0;
        return;
    }

    if( writer.field == WRITE_GAP ) return;
    writer.record[writer.length++] = byte;

    if( writer.field == WRITE_ADDRESS && writer.length == ADDRESS_FIELD_SIZE - 3 )
    {
        writer.sector = decode_address( writer.record, drive->curr_block );
        writer.address_cycle = cycle;
        writer.field = WRITE_GAP;
        if( writer.sector == NO_SECTOR ) discard_record( "an invalid address field" );
    }
    else if( writer.field == WRITE_DATA && writer.length == sizeof( writer.record ) )
    {
        if( valid_epilogue( writer.record + NIBBLES_PER_SECTOR ) )
            write_sector( drive, writer.sector, writer.record );
        else
            discard_record( "a data field with a bad epilogue" );
        writer.sector = NO_SECTOR;
        writer.field = WRITE_GAP;
    }
}

static void advance_write( uint32_t cycles )
{
    if( writer.shifting && cycles - writer.shift_cycle >= BYTE_CYCLES )
    {
        writer.shifting = FALSE;
        write_nibble( writer.shift_byte, writer.shift_cycle );
    }
}

static void shift_write_latch( uint32_t cycles )
{
    if( !writer.enabled || !writer.latched ) return;

    uint32_t elapsed = cycles - writer.shift_cycle;
    if( writer.started )
    {
        if( elapsed < BYTE_CYCLES || (elapsed > MAX_FIELD_BYTE_GAP && writer.field != WRITE_GAP) )
            discard_record( "a write field with invalid byte timing" );
        if( elapsed > MAX_FIELD_BYTE_GAP ) writer.prologue = 0;
    }
    writer.shift_byte = writer.latch;
    writer.shift_cycle = cycles;
    writer.latched = FALSE;
    writer.shifting = writer.started = TRUE;
}

static void finish_write( uint32_t cycles )
{
    advance_write( cycles );
    if( writer.field != WRITE_GAP ) discard_record( "an incomplete write field" );
    writer = (disc_write_t){ .sector = NO_SECTOR };
}

static uint8_t disc_local_loop( uint32_t cycles )
{
    advance_write( cycles );
    if( system_timer_deadline_reached( disc_led_deadline_us ) )
    {
        disc_led_deadline_us = SYSTEM_TIMER_DISARMED;
        led_show( LED_ID_DISC_D1, FALSE );
        led_show( LED_ID_DISC_D2, FALSE );
    }

    return local_loop( cycles );
}

static void set_disc_slot( uint8_t drive, uint8_t sector_order, const char * disc )
{
    disc_info_t * info = &disc_info[drive];
    memset( info, 0, sizeof( *info ) );
    info->sector_order = sector_order;
    info->read_sector = NO_SECTOR;
    strcpy( info->curr_hdl, disc );
}

static void step_head( disc_info_t * drive, uint8_t address, uint32_t now )
{
    uint8_t phase_bit = 1u << ((address >> 1) & 3u);
    if( address & 1 ) drive->step_phase |= phase_bit;
    else drive->step_phase &= (uint8_t)~phase_bit;

    int half_track = drive->curr_phase;
    if( drive->step_phase & (1u << (half_track & 3)) ) return;
    int forward = (drive->step_phase >> ((half_track + 1) & 3)) & 1;
    int backward = (drive->step_phase >> ((half_track + 3) & 3)) & 1;
    int next = MAX( 0, MIN( 79, half_track + forward - backward ) );
    if( next == half_track ) return;

    finish_write( now );
    drive->read_sector = NO_SECTOR;
    drive->curr_phase = (uint8_t)next;
    uint32_t next_track = MIN( FLOPPY_TRACKS - 1, next >> 1 );
    if( next_track != drive->curr_block ) drive->track_ready = FALSE;
    drive->curr_block = next_track;
}

static void drive_leds( void )
{
    led_show( LED_ID_DISC_D1, curr_drive == 0 );
    led_show( LED_ID_DISC_D2, curr_drive == 1 );
}

static uint8_t disk_access( uint8_t address, uint8_t data, bool_t is_write )
{
    disc_info_t * drive = &disc_info[curr_drive];
    uint32_t now = cpu_get_total_cycles();
    /* A guest can strobe several bytes between board-loop calls. */
    advance_write( now );

    uint8_t result = 0;
    switch( address & 0xf )
    {
        case 0x0: case 0x1: case 0x2: case 0x3:
        case 0x4: case 0x5: case 0x6: case 0x7:
            step_head( drive, address, now );
            result = address == 0xe0 ? 0xff : 0xa0;
            break;
        case 0x8:
            finish_write( now );
            drive->read_sector = NO_SECTOR;
            drive->track_ready = FALSE;
            motor_on = FALSE;
            disc_led_deadline_us = system_timer_deadline_after_ms( 500 );
            break;
        case 0x9:
            motor_on = TRUE;
            disc_led_deadline_us = SYSTEM_TIMER_DISARMED;
            drive_leds();
            break;
        case 0xa: case 0xb:
            if( curr_drive != (address & 1) )
            {
                finish_write( now );
                drive->read_sector = NO_SECTOR;
                curr_drive = address & 1;
            }
            drive_leds();
            break;
        case 0xc:   /* Q6 low: shift */
            q6_high = FALSE;
            if( q7_high ) shift_write_latch( now );
            else result = read_nibble( drive, now );
            break;
        case 0xd:   /* Q6 high: load or sense write protect */
            q6_high = TRUE;
            if( !is_write && !q7_high ) result = image_writable( drive ) ? 0 : 0xff;
            break;
        case 0xe:   /* Q7 low: read mode */
            if( q7_high ) finish_write( now );
            q7_high = FALSE;
            if( q6_high && !is_write ) result = image_writable( drive ) ? 0 : 0xff;
            break;
        case 0xf:   /* Q7 high: write mode */
            if( !q7_high )
            {
                writer.enabled = motor_on && image_writable( drive );
                /* Sector images retain addresses, not the physical splice or gaps. */
                writer.sector = drive->read_sector;
                writer.address_cycle = drive->address_cycle;
                drive->read_sector = NO_SECTOR;
            }
            q7_high = TRUE;
            result = 0xa0;
            break;
    }

    if( is_write && q6_high && q7_high && writer.enabled )
    {
        writer.latch = data;
        writer.latched = TRUE;
    }
    return result;
}

static uint8_t disk_io_read( uint8_t address, uint8_t data )
{
    return disk_access( address, data, FALSE );
}

static uint8_t disk_io_write( uint8_t address, uint8_t data )
{
    return disk_access( address, data, TRUE );
}

static void disc_drive_co_proc( uint16_t co_proc_addr )
{
    local_co_proc( co_proc_addr );
    
    if( ram_ctrl_read_8( co_proc_addr ) == CO_PROC_READ_DISC_SECTOR )
    {
        uint8_t track     = ram_ctrl_read_8( co_proc_addr + 2 );
        uint8_t sector    = ram_ctrl_read_8( co_proc_addr + 3 );
        uint8_t offset    = ram_ctrl_read_8( co_proc_addr + 4 );
        uint16_t addr_ram = ram_ctrl_read_16( co_proc_addr + 5 );
        
        //uint16_t address = 0xC080 + ( offset & 0xFE );  // discard bit 0, it indicates the disc
        disc_info_t * p_info = &disc_info[offset & 0x01];
        if( p_info == NULL ) return;
        
        //p_info->curr_hdl = string_get_char_buffer( ( offset & 0x01 ) ? p_info->disc1_data.full_path : p_info->disc0_data.full_path );

        uint8_t sector_temp_buffer[256];
        uint32_t file_pos;
        
        file_pos = track;
        file_pos = ( file_pos << 4 ) | sector;
        file_pos <<= 8;
        
        if( board_disc_image_access( p_info->curr_hdl, Disc_Mode_Read, file_pos, sector_temp_buffer, 256 ) < 256 )
        {
            return;
        }
        
        uint8_t * addr_ram_dma = ram_get_dma_pointer( addr_ram );
        memcpy( addr_ram_dma, sector_temp_buffer, 256 );
    }
}

void disc_read_raw_sector( uint8_t offset, uint8_t track, uint8_t sector, uint16_t addr_ram )
{
}

void disc_insert_drive( uint8_t slot, uint8_t sector_order )
{
	uint16_t counter;
	uint8_t page = ( 0x08 + slot ) << 4;

    if( sector_order >= SIZE_OF_ARRAY( sectornumber ) )
    {
        fprintf( stderr, "Disk II: unsupported sector order %u\n", (unsigned)sector_order );
        return;
    }
    
    set_disc_slot( 0, sector_order, DEFAULT_DISC_IMAGE_S6D1 );
    set_disc_slot( 1, sector_order, DEFAULT_DISC_IMAGE_S6D2 );

    led_show( LED_ID_DISC_D1, FALSE );
    led_show( LED_ID_DISC_D2, FALSE );

    ram_ctrl_insert_slot( slot, ( uint8_t * )disk_drive_fw );

    for( counter = 0; counter < 16; counter++ )
    {
        memory_io_set_handler( page + counter, disk_io_read, disk_io_write );
    }
}

void disc_drive_init( void * p_board )
{
	(void)p_board;

	gen_sixbit_table();

    curr_drive = 0;
	disc_led_deadline_us = SYSTEM_TIMER_DISARMED;

    local_loop = board_hook_loop( disc_local_loop );
    local_co_proc = cpu_hook_co_proc( disc_drive_co_proc );
}

void disc_drive_reset( void )
{
    finish_write( cpu_get_total_cycles() );
    q6_high = q7_high = motor_on = FALSE;
    for( size_t drive = 0; drive < DRIVES; drive++ )
    {
        disc_info[drive].read_sector = NO_SECTOR;
        disc_info[drive].track_ready = FALSE;
    }
    disc_led_deadline_us = SYSTEM_TIMER_DISARMED;
    led_show( LED_ID_DISC_D1, FALSE );
    led_show( LED_ID_DISC_D2, FALSE );
}
