#include "board.h"
#include "io_addr.h"
#include "cpu.h"
#include "ram_ctrl.h"
#include "video.h"
#include "mouse_spi.h"
#include "emulator_platform.h"

#ifdef ENABLE_EMBEDDED_ASM
#include "embedded.h"
#endif

//////////////////////////////////////////////////////////////////////////////////////

#define MODEON                      1
#define MODEIRQMOVE                 2
#define MODEIRQBUTTON               4
#define MODEIRQVBL                  8

#define IRQMOVE                     2
#define IRQBUTTON                   4
#define IRQVBL                      8
#define IRQXYMOVE                   32
#define IRQBUTTON0PREV              64
#define IRQBUTTON0                  128

#define COMMAND_CLAMP               1
#define COMMAND_INIT                2
#define COMMAND_SERVE               3
#define COMMAND_READ                4
#define COMMAND_CLEAR               5
#define COMMAND_POS                 6
#define COMMAND_HOME                7
#define COMMAND_SET                 8
#define COMMAND_COUT                9
#define COMMAND_CIN                 10

#define STATE_IDLE                  0
#define STATE_PARAMS                2
#define STATE_RESPONSE              3

#define SEND_DELAY_COUNT            10
#define RECEIVE_DELAY_COUNT         20

//////////////////////////////////////////////////////////////////////////////////////

//////////////////////////////////////////////////////////////////////////////////////

#define MOUSE_FW_BINARY		"rom/mouse_fw.bin"
#define MOUSE_FW_SOURCE		"fw/mouse_driver/mouse_src_spi.asm"

//////////////////////////////////////////////////////////////////////////////////////

static uint8_t mouse_fw[4096];
#ifdef ENABLE_EMBEDDED_ASM
static const char * mouse_source_list[2] =
{
	MOUSE_FW_SOURCE,
	NULL
};

#endif

//////////////////////////////////////////////////////////////////////////////////////

static uint16_t mouse_read_x;
static uint16_t mouse_read_y;
static bool_t   mouse_last_button;
static bool_t   mouse_button;

static bool_t   reg_send_full;
static bool_t   reg_receive_full;

static uint8_t    reg_send_delay;
static uint8_t    reg_receive_delay;

static bool_t     mouse_status_moved;
static uint8_t    mouse_irq_status;

static uint8_t  mouse_mode;

static uint16_t mouse_min_x;
static uint16_t mouse_min_y;
static uint16_t mouse_max_x;
static uint16_t mouse_max_y;

static char       mouse_basic_str[25];
static uint8_t    mouse_cin_index;

static loop_hdl_t local_loop;
static vbl_hdl_t  local_vbl;
static interrupt_hdl_t local_irq;

#ifdef ENABLE_EMBEDDED_ASM
static board_data_t * board;
#endif

static uint8_t  mouse_fsm_state;
static uint8_t  mouse_fsm_command;
static uint8_t  mouse_fsm_size_in;
static uint8_t  mouse_fsm_size_out;
static uint8_t  mouse_fsm_counter;
static uint8_t  mouse_fsm_buffer_in[8];
static uint8_t  mouse_fsm_buffer_out[8];

//////////////////////////////////////////////////////////////////////////////////////

static void mouse_set_position( uint16_t x, uint16_t y )
{
    mouse_read_x = x < mouse_min_x ? mouse_min_x : x > mouse_max_x ? mouse_max_x : x;
    mouse_read_y = y < mouse_min_y ? mouse_min_y : y > mouse_max_y ? mouse_max_y : y;
    emulator_mouse_set_position( mouse_read_x, mouse_read_y );
}

static void mouse_reset( void )
{
    mouse_mode = 0;
    mouse_irq_status = 0;
    mouse_status_moved = FALSE;
    mouse_button = FALSE;
    mouse_last_button = FALSE;
    mouse_cin_index = 0xFF;

    mouse_min_x = 0;
    mouse_min_y = 0;
    mouse_max_x = 1023;
    mouse_max_y = 1023;
    emulator_mouse_set_enabled( FALSE );
    emulator_mouse_set_bounds( mouse_min_x, mouse_max_x, mouse_min_y, mouse_max_y );
    mouse_set_position( 0, 0 );
}

static void mouse_io_mcu_command_len( uint8_t command )
{
    switch( command )
    {
        case COMMAND_SET:   mouse_fsm_size_in = 1; break;
        case COMMAND_POS:   mouse_fsm_size_in = 4; break;
        case COMMAND_CLAMP: mouse_fsm_size_in = 5; break;
        case COMMAND_COUT:  mouse_fsm_size_in = 1; break;
        default:            mouse_fsm_size_in = 0; break;
    }
}

static void mouse_io_mcu_execute( uint8_t command )
{
    uint16_t t1;
    uint16_t t2;
    uint8_t status;

    mouse_fsm_size_out = 0;

    switch( command )
    {
        case COMMAND_INIT:
            mouse_reset();
            break;

        case COMMAND_CIN:
            mouse_fsm_buffer_out[0] = 0;
            mouse_fsm_size_out = 1;
            if( mouse_cin_index != 0xFF )
            {
                mouse_fsm_buffer_out[0] = mouse_basic_str[ mouse_cin_index++ ];
                if( mouse_fsm_buffer_out[0] == 0 )
                {
                    mouse_cin_index = 0xFF;
                }
            }
            break;

        case COMMAND_COUT:
            mouse_fsm_buffer_in[0] &= MODEON;
            /* BASIC output uses the low bit to turn the mouse on or off. */
            /* fall through */
        case COMMAND_SET:
            mouse_mode = mouse_fsm_buffer_in[0] & (MODEON | MODEIRQMOVE | MODEIRQBUTTON | MODEIRQVBL);
            if( mouse_mode == 0 )
            {
                mouse_reset();
                break;
            }
            mouse_irq_status &= mouse_mode & (MODEIRQMOVE | MODEIRQBUTTON | MODEIRQVBL);
            mouse_cin_index = 0xFF;
            emulator_mouse_set_enabled( (mouse_mode & MODEON) != 0 );
            if( !(mouse_mode & MODEON) )
            {
                mouse_button = FALSE;
                mouse_last_button = FALSE;
            }
            break;

        case COMMAND_SERVE:
            mouse_fsm_buffer_out[0] = mouse_irq_status;
            mouse_fsm_size_out = 1;
            mouse_irq_status = 0;
            break;

        case COMMAND_READ:
            mouse_fsm_buffer_out[0] = mouse_read_x & 0x0FF;
            mouse_fsm_buffer_out[1] = mouse_read_y & 0x0FF;
            mouse_fsm_buffer_out[2] = mouse_read_x >> 8;
            mouse_fsm_buffer_out[3] = mouse_read_y >> 8;

            status = mouse_irq_status;
            status |= mouse_status_moved ? IRQXYMOVE : 0;
            mouse_status_moved = FALSE;

            status |= ( mouse_button == 1 )      ? IRQBUTTON0     : 0;
            status |= ( mouse_last_button == 1 ) ? IRQBUTTON0PREV : 0;

            mouse_last_button = mouse_button;

            mouse_fsm_buffer_out[4] = status;
            mouse_fsm_size_out = 5;
            break;

        case COMMAND_CLEAR:
            mouse_set_position( 0, 0 );
            mouse_status_moved = FALSE;
            break;

        case COMMAND_POS:
            t1 = (mouse_fsm_buffer_in[2] << 8) | mouse_fsm_buffer_in[0];
            t2 = (mouse_fsm_buffer_in[3] << 8) | mouse_fsm_buffer_in[1];
            mouse_set_position( t1, t2 );

            mouse_fsm_buffer_out[0] = mouse_read_x & 0x0FF;
            mouse_fsm_buffer_out[1] = mouse_read_y & 0x0FF;
            mouse_fsm_buffer_out[2] = mouse_read_x >> 8;
            mouse_fsm_buffer_out[3] = mouse_read_y >> 8;
            mouse_fsm_size_out = 4;
            break;

        case COMMAND_CLAMP:
            t1 = mouse_fsm_buffer_in[2];
            t1 = ( t1 << 8 ) + mouse_fsm_buffer_in[0];

            t2 = mouse_fsm_buffer_in[3];
            t2 = ( t2 << 8 ) + mouse_fsm_buffer_in[1];

            if( mouse_fsm_buffer_in[4] == 0 )
            {
                // clampxmouse
                mouse_min_x  = (t1 > t2) ? t2 : t1;
                mouse_max_x = (t1 > t2) ? t1 : t2;
            }
            else
            {
                // clampymouse
                mouse_min_y  = (t1 > t2) ? t2 : t1;
                mouse_max_y = (t1 > t2) ? t1 : t2;
            }

            emulator_mouse_set_bounds( mouse_min_x, mouse_max_x, mouse_min_y, mouse_max_y );
            mouse_set_position( mouse_read_x, mouse_read_y );
            break;

        case COMMAND_HOME:
            mouse_set_position( mouse_min_x, mouse_min_y );
            break;
    }
}

static uint8_t mouse_io_mcu_controller_rd( void )
{
    uint8_t ret = 0;

    if( mouse_fsm_state == STATE_RESPONSE )
    {
        ret = mouse_fsm_buffer_out[ mouse_fsm_counter++ ];
        if( mouse_fsm_counter >= mouse_fsm_size_out )
        {
            mouse_fsm_state = STATE_IDLE;
            reg_receive_full = FALSE;
        }
    }

    return ret;
}

static void mouse_io_mcu_controller_wr( uint8_t data )
{
    switch( mouse_fsm_state )
    {
        case STATE_IDLE:
            mouse_fsm_command = data;
            mouse_io_mcu_command_len( mouse_fsm_command );

            if( mouse_fsm_size_in > 0 )
            {
                mouse_fsm_state   = STATE_PARAMS;
                mouse_fsm_counter = 0;
            }
            else
            {
                mouse_io_mcu_execute( mouse_fsm_command );

                if( mouse_fsm_size_out > 0 )
                {
                    mouse_fsm_state = STATE_RESPONSE;
                    mouse_fsm_counter = 0;
                }
            }
            break;

        case STATE_PARAMS:
            mouse_fsm_buffer_in[ mouse_fsm_counter++ ] = data;
            if( mouse_fsm_counter >= mouse_fsm_size_in )
            {
                mouse_io_mcu_execute( mouse_fsm_command );

                if( mouse_fsm_size_out > 0 )
                {
                    mouse_fsm_state = STATE_RESPONSE;
                    mouse_fsm_counter = 0;
                }
                else
                {
                    mouse_fsm_state = STATE_IDLE;
                }
            }
            break;
    }
}

static uint8_t mouse_control_port( uint8_t address, uint8_t data )
{
    (void)address;
    (void)data;
    uint8_t ret = 0;

    if( reg_send_delay > 0 )
    {
        reg_send_delay--;

        if( reg_send_delay == 0 )
        {
            reg_send_full = FALSE;
        }
    }

    if( ( reg_receive_delay > 0 ) && ( reg_send_delay == 0 ) )
    {
        reg_receive_delay--;
    }

    ret |= ( reg_send_full                                  ) ? 0x80 : 0x00;
    ret |= ( reg_receive_full && ( reg_receive_delay == 0 ) ) ? 0x40 : 0x00;

    return ret;
}

static uint8_t mouse_data_read( uint8_t address, uint8_t data )
{
    (void)address;
    (void)data;
    return mouse_io_mcu_controller_rd();
}

static uint8_t mouse_data_write( uint8_t address, uint8_t data )
{
    (void)address;
    reg_send_full = TRUE;
    reg_send_delay = SEND_DELAY_COUNT;

    mouse_io_mcu_controller_wr( data );

    if( mouse_fsm_state == STATE_RESPONSE )
    {
        reg_receive_delay = RECEIVE_DELAY_COUNT;
        reg_receive_full = TRUE;
    }

    return 0;
}

static void mouse_vbl( void )
{
    local_vbl();

    if( mouse_mode & MODEIRQVBL )
    {
        mouse_irq_status |= IRQVBL;
    }
}

static bool_t mouse_irq_hook( void )
{
    bool_t irq = local_irq();
    return mouse_irq_status != 0 || irq;
}

static uint8_t mouse_loop( uint32_t cycles )
{
    uint8_t status = local_loop( cycles );
    uint16_t x, y, pressure;

    if( (mouse_mode & MODEON) && emulator_mouse_read( &x, &y, &pressure ) )
    {
        bool_t button = pressure > 0;
        if( button != mouse_button && (mouse_mode & MODEIRQBUTTON) )
        {
            mouse_irq_status |= IRQBUTTON;
        }
        if( x != mouse_read_x || y != mouse_read_y )
        {
            mouse_status_moved = TRUE;
            if( mouse_mode & MODEIRQMOVE )
            {
                mouse_irq_status |= IRQMOVE;
            }
        }
        mouse_read_x = x;
        mouse_read_y = y;
        mouse_button = button;

        if( mouse_cin_index == 0xFF )
        {
            snprintf( mouse_basic_str, sizeof( mouse_basic_str ), "%u,%u,+%u\r",
                      (unsigned)x, (unsigned)y, (unsigned)button );
            mouse_cin_index = 0;
        }
    }

    return status;
}

void mouse_spi_insert( uint8_t slot )
{
    uint8_t page = (0x08 + slot) << 4;

    #ifdef ENABLE_EMBEDDED_ASM
    if( assembler( mouse_source_list, 1, MOUSE_FW_BINARY, board ) != Asm_NoError )
    {
        return;
    }
    #endif

    memset( mouse_fw, 0x55, sizeof( mouse_fw ) );
    if( board_disc_image_access( MOUSE_FW_BINARY, Disc_Mode_Read, 0, mouse_fw,
                                 sizeof( mouse_fw ) ) <= 0x800 )
    {
        fputs( "Could not load the SPI mouse slot and expansion ROM\n", stderr );
        return;
    }

    ram_ctrl_insert_slot( slot, mouse_fw );
    local_irq = cpu_hook_irq( mouse_irq_hook );
    memory_io_set_handler( page + 0x06, mouse_data_read, mouse_data_write );
    memory_io_set_handler( page + 0x07, mouse_control_port, NULL );
}

void mouse_spi_init( void * p_board )
{
    #ifdef ENABLE_EMBEDDED_ASM
    board = p_board;
    #else
    (void)p_board;
    #endif

    mouse_reset();

    reg_send_full = FALSE;
    reg_receive_full = FALSE;
    reg_send_delay = 0;
    reg_receive_delay = 0;
    mouse_fsm_state = STATE_IDLE;

    local_loop = board_hook_loop( mouse_loop );
    local_vbl = video_hook_vlb( mouse_vbl );
}
