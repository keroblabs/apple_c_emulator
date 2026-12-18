#include "cmd_brkpoint.h"
#include "cpu.h"
#include "emulator_platform.h"
#include "io_addr.h"
#include "ram_ctrl.h"
#include "video.h"
#include <errno.h>
#include <sys/socket.h>
#include <unistd.h>

#define CHECK(condition) do { \
    if( !(condition) ) { \
        fprintf( stderr, "%s:%d: %s failed\n", __FILE__, __LINE__, #condition ); \
        exit( EXIT_FAILURE ); \
    } \
} while( 0 )

enum { INSTRUCTIONS = 1000, ENTRY = 0x2000, NMI_ENTRY = 0x2100, IRQ_ENTRY = 0x2110 };
static uint8_t rom[ROM_SIZE];
static uint8_t expected_ram[(1 + TOTAL_RAM_MEMORY) * MEMORY_AUX_BANK];
static regsrec_t expected_regs[INSTRUCTIONS];
static uint32_t expected_cycles[INSTRUCTIONS];

static unsigned loop_calls, step_calls, io_reads, io_writes;
static uint8_t written_byte;
static bool_t irq_sent;
static board_data_t board;

static uint32_t disc_access( const char * path, uint8_t mode, uint32_t pos, uint8_t * data, uint32_t size )
{
    if( strcmp( path, "rom/APPLE2E.ROM" ) != 0 ) return 0;
    if( mode == Disc_Mode_Size ) return sizeof( rom );
    CHECK( mode == Disc_Mode_Read && pos <= sizeof( rom ) && size <= sizeof( rom ) - pos );
    memcpy( data, rom + pos, size );
    return size;
}

static void discard_log( char * text )
{
    (void)text;
}

static uint8_t tick( uint32_t cycles )
{
    global_memory_write( 0x39, (uint8_t)cycles );
    return ++loop_calls == 2 ? STATUS_NMI : STATUS_NONE;
}

static bool_t irq( void )
{
    if( irq_sent || cpu_get_total_cycles() < 500 ) return FALSE;
    irq_sent = TRUE;
    return TRUE;
}

static void reset_fixture( void )
{
    rom[ROM_SIZE - 6] = NMI_ENTRY & 0xff;
    rom[ROM_SIZE - 5] = NMI_ENTRY >> 8;
    rom[ROM_SIZE - 4] = ENTRY & 0xff;
    rom[ROM_SIZE - 3] = ENTRY >> 8;
    rom[ROM_SIZE - 2] = IRQ_ENTRY & 0xff;
    rom[ROM_SIZE - 1] = IRQ_ENTRY >> 8;
    board.p_disc_access = disc_access;
    board.p_print = discard_log;
    ram_reset();
    CHECK( board_startup( &board ) );
    board_hook_loop( tick );
    cpu_hook_irq( irq );
    loop_calls = step_calls = io_reads = io_writes = 0;
    irq_sent = FALSE;

    const uint8_t program[] = {
        0x58,                       /* CLI */
        0xa9, 0x7f, 0x18, 0x69, 0x01, /* LDA #$7F; CLC; ADC #1 */
        0x30, 0x02, 0xe6, 0x30,     /* BMI past error counter */
        0x70, 0x02, 0xe6, 0x31,     /* BVS past error counter */
        0x85, 0x32, 0x0a,           /* STA $32; ASL A */
        0xf0, 0x02, 0xe6, 0x33,     /* BEQ past error counter */
        0xb0, 0x02, 0xe6, 0x34,     /* BCS past error counter */
        0x08, 0x68, 0x85, 0x35,     /* PHP; PLA; STA $35 */
        0xe8, 0xc8, 0xe6, 0x36,     /* INX; INY; INC $36 */
        0xad, 0x19, 0xc0, 0x10, 0x02, 0xe6, 0x37, /* Count loops in VBL. */
        0x4c, 0x00, 0x20,           /* JMP $2000 */
    };
    const uint8_t nmi_handler[] = { 0xe6, 0x40, 0x40 }; /* INC $40; RTI */
    const uint8_t irq_handler[] = { 0xe6, 0x41, 0x40 };
    memcpy( ram_get_dma_pointer( ENTRY ), program, sizeof( program ) );
    memcpy( ram_get_dma_pointer( NMI_ENTRY ), nmi_handler, sizeof( nmi_handler ) );
    memcpy( ram_get_dma_pointer( IRQ_ENTRY ), irq_handler, sizeof( irq_handler ) );
    memset( ram_get_dma_pointer( 0x30 ), 0, 0x12 );
    video_advance( 15000 );          /* Start shortly before VBL in both runs. */
}

static void check_regs( regsrec_t expected )
{
    regsrec_t actual;
    cpu_get_regs( &actual );
    CHECK( actual.a == expected.a && actual.x == expected.x && actual.y == expected.y &&
           actual.ps == expected.ps && actual.pc == expected.pc && actual.sp == expected.sp &&
           actual.irq == expected.irq && actual.nmi == expected.nmi &&
           actual.wai == expected.wai && actual.stp == expected.stp );
}

static void on_step( uint16_t pc, void * context )
{
    (void)context;
    CHECK( step_calls < INSTRUCTIONS && pc == expected_regs[step_calls].pc );
    CHECK( cpu_get_execution_state() == CPU_EXEC_STOPPED );
    check_regs( expected_regs[step_calls] );
    CHECK( cpu_get_total_cycles() == expected_cycles[step_calls] );
    step_calls++;
}

static void check_stepping_equivalence( void )
{
    reset_fixture();
    for( size_t i = 0; i < INSTRUCTIONS; i++ )
    {
        while( cpu_execute() == 0 ) CHECK( cpu_get_execution_state() == CPU_EXEC_RUNNING );
        cpu_get_regs( &expected_regs[i] );
        expected_cycles[i] = cpu_get_total_cycles();
    }

    CHECK( global_memory_read( 0x30 ) == 0 && global_memory_read( 0x31 ) == 0 &&
           global_memory_read( 0x33 ) == 0 && global_memory_read( 0x34 ) == 0 );
    CHECK( global_memory_read( 0x40 ) == 1 && global_memory_read( 0x41 ) == 1 );
    CHECK( global_memory_read( 0x37 ) > 0 && global_memory_read( 0x37 ) < global_memory_read( 0x36 ) );
    CHECK( loop_calls == INSTRUCTIONS / 40 );
    for( size_t addr = 0; addr < sizeof( expected_ram ); addr++ )
        expected_ram[addr] = global_memory_read( addr );

    reset_fixture();
    step_hook_t hook;
    cpu_hook_step( &hook, on_step, NULL );
    cpu_pause();
    for( size_t i = 0; i < INSTRUCTIONS; i++ )
    {
        CHECK( cpu_request_step() && cpu_execute() > 0 && step_calls == i + 1 );
        if( i == INSTRUCTIONS / 2 )
        {
            const struct timespec delay = { .tv_nsec = 30000000 };
            CHECK( nanosleep( &delay, NULL ) == 0 );
            CHECK( cpu_execute() == 0 );
        }
    }

    CHECK( loop_calls == INSTRUCTIONS / 40 && step_calls == INSTRUCTIONS );
    for( size_t addr = 0; addr < sizeof( expected_ram ); addr++ )
    {
        if( global_memory_read( addr ) != expected_ram[addr] )
        {
            fprintf( stderr, "RAM differs at $%05zX after %u instructions\n", addr, (unsigned)INSTRUCTIONS );
            exit( EXIT_FAILURE );
        }
    }
}

static uint8_t counted_io( uint8_t address, uint8_t value )
{
    (void)address;
    (void)value;
    io_reads++;
    return 0x55;
}

static uint8_t record_io_write( uint8_t address, uint8_t value )
{
    (void)address;
    written_byte = value;
    io_writes++;
    return 0;
}

enum { REPLY_SIZE = 512 };

static void receive_reply( int fd, char * reply )
{
    size_t size = 0;
    for( ;; )
    {
        CHECK( size < REPLY_SIZE - 1 );
        ssize_t got = recv( fd, reply + size, REPLY_SIZE - size - 1, MSG_DONTWAIT );
        if( got < 0 && (errno == EAGAIN || errno == EWOULDBLOCK) ) break;
        CHECK( got > 0 );
        size += (size_t)got;
    }
    reply[size] = '\0';
    const char * prompt = strstr( reply, "\r\n/> " );
    CHECK( prompt != NULL && strcmp( prompt, "\r\n/> " ) == 0 );
}

static void send_command( int fd, const char * command )
{
    size_t len = strlen( command );
    CHECK( send( fd, command, len, 0 ) == (ssize_t)len );
    console_process();
}

static void query( int fd, const char * command, const char * expected )
{
    char reply[REPLY_SIZE];
    send_command( fd, command );
    receive_reply( fd, reply );
    CHECK( strstr( reply, expected ) != NULL );
}

static void query_exact( int fd, const char * command, const char * expected )
{
    char reply[REPLY_SIZE];
    send_command( fd, command );
    receive_reply( fd, reply );
    if( strcmp( reply, expected ) != 0 )
    {
        fprintf( stderr, "Unexpected reply to %s: %s\n", command, reply );
        exit( EXIT_FAILURE );
    }
}

static console_instance_t * open_console( int pair[2] )
{
    CHECK( socketpair( AF_UNIX, SOCK_STREAM, 0, pair ) == 0 );
    console_init();
    commands_add_breakpoint();
    console_instance_t * session = console_create_instance();
    CHECK( session != NULL );
    session->socket_accepted = pair[1];
    session->command_mode = TRUE;
    console_add_instance( session );
    return session;
}

static void check_pause_and_memory_commands( void )
{
    reset_fixture();
    int pair[2];
    console_instance_t * session = open_console( pair );

    query( pair[0], "status\r", "Status: running PC=$2000 cycles=0" );
    query( pair[0], "step\r", "Error: CPU is not stopped" );
    regsrec_t before;
    cpu_get_regs( &before );
    query( pair[0], "pause\r", "PC=2000" );
    query( pair[0], "pause\r", "PC=2000" );
    query( pair[0], "status\r", "Status: stopped PC=$2000 cycles=0" );

    for( uint8_t i = 0; i < 32; i++ ) global_memory_write( 0x0305 + i, i );
    query_exact( pair[0], "dump $305 16\r",
                 "\r\n$0305:                00 01 02 03 04 05 06 07 08 09 0A\r\n"
                 "$0310: 0B 0C 0D 0E 0F\r\n\r\n/> " );
    query_exact( pair[0], "dump $305 32\r",
                 "\r\n$0305:                00 01 02 03 04 05 06 07 08 09 0A\r\n"
                 "$0310: 0B 0C 0D 0E 0F 10 11 12 13 14 15 16 17 18 19 1A\r\n"
                 "$0320: 1B 1C 1D 1E 1F\r\n\r\n/> " );
    query( pair[0], "dump $FFFF 2\r", "Usage: dump" );

    static uint8_t slot1[4096] = { [0] = 0x11, [0x800] = 0x81, [0xfff] = 0xea };
    static uint8_t slot2[4096] = { [0] = 0x22 };
    ram_ctrl_insert_slot( 1, slot1 );
    ram_ctrl_insert_slot( 2, slot2 );
    CHECK( ram_ctrl_read_8( 0xc100 ) == 0x11 && ram_get_slot_index() == 1 );
    query( pair[0], "dump $C200 1\r", "$C200: 22" );
    query( pair[0], "disasm $CFFF 1\r", "$CFFF: EA" );
    query( pair[0], "dump $C800 1\r", "$C800: 81" );
    CHECK( ram_get_slot_index() == 1 );
    query( pair[0], "peek $C200\r", "$C200: 22" );
    CHECK( ram_get_slot_index() == 2 );
    query( pair[0], "peek $CFFF\r", "$CFFF: EA" );
    CHECK( ram_get_slot_index() == 0 );

    memory_io_set_handler( 0x00, counted_io, record_io_write );
    global_memory_write( 0xbfff, 0xad ); /* LDA absolute with operands in MMIO. */
    query( pair[0], "disasm $BFFF 1\r", "$BFFF: AD ?? ??" );
    query( pair[0], "disasm $C000 1\r", "$C000: ??" );
    query_exact( pair[0], "dump $BFFF 3\r",
                 "\r\n$BFFF:                                              AD\r\n$C000: ?? ??\r\n\r\n/> " );
    query( pair[0], "peek $C000 1\r", "Usage: peek" );
    CHECK( io_reads == 0 );
    query_exact( pair[0], "peek $C000\r", "\r\n$C000: 55\r\n\r\n/> " );
    query( pair[0], "poke $C000 $100\r", "Usage: poke" );
    CHECK( io_writes == 0 );
    query_exact( pair[0], "poke $C000 $A5\r", "\r\n$C000 <- $A5\r\n\r\n/> " );
    CHECK( io_reads == 1 && io_writes == 1 && written_byte == 0xa5 );

    global_memory_write( 0x0200, 0x43 );
    global_memory_write( MEMORY_AUX_BANK + 0x0200, 0x87 );
    board.sw_switch[SW_RAMRD] = TRUE;
    query( pair[0], "poke $C005 $00\r", "$C005 <- $00" );
    query( pair[0], "poke $0200 $3F\r", "$0200 <- $3F" );
    query( pair[0], "peek $0200\r", "$0200: 3F" );
    CHECK( global_memory_read( 0x0200 ) == 0x43 && global_memory_read( MEMORY_AUX_BANK + 0x0200 ) == 0x3f );
    query( pair[0], "poke $C004 $00\r", "$C004 <- $00" );
    board.sw_switch[SW_RAMRD] = FALSE;

    uint8_t before_rom, after_rom;
    CHECK( ram_ctrl_peek_8( 0xc600, &before_rom ) );
    query( pair[0], "poke $C600 $00\r", "Error: $C600 is read-only" );
    CHECK( ram_ctrl_peek_8( 0xc600, &after_rom ) && after_rom == before_rom );
    query( pair[0], "poke $D000 $FF\r", "Error: $D000 is read-only" );

    query( pair[0], "status\r", "Status: stopped PC=$2000 cycles=0" );
    CHECK( cpu_execute() == 0 && loop_calls == 0 );
    check_regs( before );

    send_command( pair[0], "next\r" );
    CHECK( cpu_get_execution_state() == CPU_EXEC_STEPPING && cpu_execute() > 0 );
    char reply[REPLY_SIZE];
    receive_reply( pair[0], reply );
    CHECK( strstr( reply, "PC=2001" ) != NULL );
    query( pair[0], "status\r", "Status: stopped PC=$2001 cycles=2" );

    console_terminate_instance( session );
    CHECK( console_get_debugger() == NULL );
    close( pair[0] );
}

static void run_without_trap( unsigned instructions )
{
    for( unsigned i = 0; i < instructions; i++ )
    {
        CHECK( cpu_execute() > 0 && cpu_get_execution_state() == CPU_EXEC_RUNNING );
    }
}

static void expect_trap( int fd, const char * message, uint16_t next_pc )
{
    CHECK( cpu_execute() > 0 && cpu_get_execution_state() == CPU_EXEC_STOPPED );
    char reply[REPLY_SIZE];
    receive_reply( fd, reply );
    CHECK( strstr( reply, message ) != NULL );
    regsrec_t regs;
    cpu_get_regs( &regs );
    CHECK( regs.pc == next_pc && cpu_execute() == 0 );
}

static void check_trap_commands( void )
{
    reset_fixture();
    const uint8_t program[] = {
        0xa9, 0x11,        /* $2000: LDA #$11 */
        0x8d, 0x00, 0x04,  /* $2002: STA $0400 */
        0xad, 0x00, 0x04,  /* $2005: LDA $0400 */
        0xad, 0x00, 0xc0,  /* $2008: LDA $C000 */
        0x8d, 0x01, 0xc0,  /* $200B: STA $C001 */
        0xd0, 0xf0,        /* $200E: BNE $2000 */
    };
    memcpy( ram_get_dma_pointer( ENTRY ), program, sizeof( program ) );
    memory_io_set_handler( 0x00, counted_io, NULL );
    memory_io_set_handler( 0x01, counted_io, record_io_write );

    int pair[2];
    console_instance_t * session = open_console( pair );
    int fd = pair[0];
    query( fd, "trap state\r", "Trap state: on" );
    query_exact( fd, "trap list\r", "\r\n\r\n/> " );
    query( fd, "trap write $10000 $01\r", "Usage: trap" );
    query( fd, "trap read $C000 $100\r", "Usage: trap" );

    query( fd, "trap read $2000\r", "Trap set: read $2000" );
    query( fd, "trap read $2001 $11\r", "Trap set: read $2001 = $11" );
    query( fd, "trap read $2003\r", "Trap set: read $2003" );
    query( fd, "trap read $2004\r", "Trap set: read $2004" );
    query( fd, "trap read $200F\r", "Trap set: read $200F" );
    query( fd, "trap read $0400 $12\r", "Trap set: read $0400 = $12" );
    query( fd, "trap read $C000 $54\r", "Trap set: read $C000 = $54" );
    query( fd, "trap write $C001 $54\r", "Trap set: write $C001 = $54" );
    run_without_trap( 6 );
    CHECK( io_reads == 1 && io_writes == 1 && written_byte == 0x55 );

    query( fd, "trap read $0400 $11\r", "Trap set: read $0400 = $11" );
    query( fd, "trap read $C000 $55\r", "Trap set: read $C000 = $55" );
    query( fd, "trap write $C001 $55\r", "Trap set: write $C001 = $55" );
    query_exact( fd, "peek $C000\r", "\r\n$C000: 55\r\n\r\n/> " );
    query_exact( fd, "poke $C001 $55\r", "\r\n$C001 <- $55\r\n\r\n/> " );
    run_without_trap( 2 );
    expect_trap( fd, "Trap hit: read $0400 = $11 at PC=$2005", 0x2008 );

    query_exact( fd, "cont\r", "\r\n\r\n/> " );
    expect_trap( fd, "Trap hit: read $C000 = $55 at PC=$2008", 0x200b );
    CHECK( io_reads == 3 );
    query_exact( fd, "cont\r", "\r\n\r\n/> " );
    expect_trap( fd, "Trap hit: write $C001 = $55 at PC=$200B", 0x200e );
    CHECK( io_writes == 3 && written_byte == 0x55 );

    query( fd, "trap clear $C000\r", "Trap cleared: $C000" );
    query( fd, "trap clear $C001\r", "Trap cleared: $C001" );
    query( fd, "trap write $0400\r", "Trap set: write $0400" );
    query( fd, "trap state off\r", "Trap state: off" );
    query_exact( fd, "trap list\r",
                 "\r\nread $2000\r\nread $2001 = $11\r\nread $2003\r\nread $2004\r\n"
                 "read $200F\r\nwrite $0400\r\n\r\n/> " );
    query_exact( fd, "cont\r", "\r\n\r\n/> " );
    run_without_trap( 6 );
    query( fd, "trap state on\r", "Trap state: on" );
    run_without_trap( 2 );
    expect_trap( fd, "Trap hit: write $0400 = $11 at PC=$2002", 0x2005 );
    query_exact( fd, "cont\r", "\r\n\r\n/> " );
    run_without_trap( 1 ); /* The previous read rule at $0400 was replaced. */

    cpu_reset();
    for( unsigned i = 0; i < 16; i++ )
    {
        char command[32];
        snprintf( command, sizeof( command ), "trap %s $%04X\r", i % 2 ? "read" : "write", i );
        query( fd, command, "Trap set:" );
    }
    query( fd, "trap read $0010\r", "Error: trap table is full (16 addresses)" );
    query( fd, "trap read $0000\r", "Trap set: read $0000" );
    query( fd, "trap clear $0000\r", "Trap cleared: $0000" );
    query( fd, "trap write $0010\r", "Trap set: write $0010" );

    cpu_reset();
    const uint8_t indirect_jump[] = { 0x6c, 0x00, 0xc0 }; /* JMP ($C000) */
    memcpy( ram_get_dma_pointer( ENTRY ), indirect_jump, sizeof( indirect_jump ) );
    io_reads = 0;
    query( fd, "trap read $C001 $55\r", "Trap set: read $C001 = $55" );
    expect_trap( fd, "Trap hit: read $C001 = $55 at PC=$2000", 0x5555 );
    CHECK( io_reads == 2 );

    console_terminate_instance( session );
    close( fd );
}

static bool_t trace_irq( void )
{
    return TRUE;
}

static void check_trace_commands( void )
{
    reset_fixture();
    const uint8_t program[] = {
        0xa9, 0x2a,        /* LDA #$2A (2 cycles) */
        0x85, 0x10,        /* STA $10 (3 cycles) */
        0xe8,              /* INX (2 cycles) */
        0x4c, 0x00, 0x20,  /* JMP $2000 (3 cycles) */
    };
    memcpy( ram_get_dma_pointer( ENTRY ), program, sizeof( program ) );

    int pair[2];
    console_instance_t * session = open_console( pair );
    int fd = pair[0];
    char reply[REPLY_SIZE];

    query( fd, "trace cycles 0\r", "Usage: trace" );
    query( fd, "trace run 4294967296\r", "Usage: trace" );
    query_exact( fd, "trace cycles 5\r", "\r\n\r\n/> " );
    query( fd, "trace run 100\r", "Error: trace already running" );
    CHECK( cpu_execute() == 2 && cpu_get_execution_state() == CPU_EXEC_RUNNING );
    CHECK( cpu_execute() == 3 && cpu_get_execution_state() == CPU_EXEC_STOPPED );
    receive_reply( fd, reply );
    const char * lda = strstr( reply, "$2000: A9 2A" );
    const char * sta = strstr( reply, "$2002: 85 10" );
    CHECK( lda != NULL && sta != NULL && lda < sta && strstr( reply, "$2004:" ) == NULL );
    CHECK( strstr( reply, "Trace complete: 5 cycles (requested 5)" ) != NULL );
    CHECK( strstr( reply, "PC=2004" ) != NULL && global_memory_read( 0x10 ) == 0x2a );
    CHECK( cpu_execute() == 0 );

    query_exact( fd, "trace run 1\r", "\r\n\r\n/> " );
    CHECK( cpu_execute() == 2 && cpu_get_execution_state() == CPU_EXEC_STOPPED );
    receive_reply( fd, reply );
    CHECK( strstr( reply, "Trace complete: 2 cycles (requested 1)" ) != NULL );
    CHECK( strstr( reply, "X=01" ) != NULL && strstr( reply, "PC=2005" ) != NULL );
    CHECK( strstr( reply, "\n $" ) == NULL );

    query( fd, "trap write $0010 $2A\r", "Trap set:" );
    query_exact( fd, "trace run 100\r", "\r\n\r\n/> " );
    run_without_trap( 2 );
    CHECK( cpu_execute() == 3 && cpu_get_execution_state() == CPU_EXEC_STOPPED );
    receive_reply( fd, reply );
    CHECK( strstr( reply, "Trap hit: write $0010 = $2A" ) != NULL );
    CHECK( strstr( reply, "Trace interrupted: 8 cycles (requested 100)" ) != NULL );
    CHECK( strstr( reply, "\n $" ) == NULL );

    cpu_reset();
    const uint8_t jump_to_self[] = { 0x4c, 0x00, 0x20 };
    memcpy( ram_get_dma_pointer( ENTRY ), jump_to_self, sizeof( jump_to_self ) );
    query( fd, "brk add $2000\r", "New breakpoint 0: $2000" );
    query_exact( fd, "cont\r", "\r\n\r\n/> " );
    CHECK( cpu_execute() == 0 && cpu_get_execution_state() == CPU_EXEC_STOPPED );
    receive_reply( fd, reply );
    CHECK( strstr( reply, "PC=2000" ) != NULL );

    query_exact( fd, "trace cycles 64\r", "\r\n\r\n/> " );
    CHECK( cpu_execute() == 3 && cpu_get_execution_state() == CPU_EXEC_RUNNING );
    CHECK( cpu_execute() == 0 && cpu_get_execution_state() == CPU_EXEC_STOPPED );
    receive_reply( fd, reply );
    CHECK( strstr( reply, "$2000: 4C 00 20" ) != NULL );
    CHECK( strstr( reply, "Trace interrupted: 3 cycles (requested 64)" ) != NULL );
    CHECK( strstr( reply, "PC=2000" ) != NULL );

    cpu_reset();
    global_memory_write( ENTRY, 0x58 ); /* CLI allows the IRQ at this boundary. */
    cpu_hook_irq( trace_irq );
    query_exact( fd, "trace run 8\r", "\r\n\r\n/> " );
    CHECK( cpu_execute() == 9 && cpu_get_execution_state() == CPU_EXEC_STOPPED );
    receive_reply( fd, reply );
    CHECK( strstr( reply, "Trace complete: 9 cycles (requested 8)" ) != NULL );
    CHECK( strstr( reply, "PC=2110" ) != NULL && strstr( reply, "\n $" ) == NULL );

    console_terminate_instance( session );
    close( fd );
}

static void check_write_timeout( void )
{
    int pair[2], buffer_size = 2048;
    CHECK( socketpair( AF_UNIX, SOCK_STREAM, 0, pair ) == 0 );
    CHECK( setsockopt( pair[1], SOL_SOCKET, SO_SNDBUF, &buffer_size, sizeof( buffer_size ) ) == 0 );

    console_init();
    console_instance_t * session = console_create_instance();
    CHECK( session != NULL );
    session->socket_accepted = pair[1];
    console_add_instance( session );
    console_select_debugger( session );

    char filler[512];
    memset( filler, 'x', sizeof( filler ) );
    size_t filled = 0;
    for( ;; )
    {
        ssize_t count = send( pair[1], filler, sizeof( filler ), MSG_DONTWAIT );
        if( count < 0 && (errno == EAGAIN || errno == EWOULDBLOCK) ) break;
        CHECK( count > 0 );
        filled += (size_t)count;
    }
    CHECK( filled > 0 );
    CHECK( console_command_printk( pair[1], "reply\r\n" ) == -1 );
    CHECK( session->write_failed && session->to_terminate );

    size_t drained = 0;
    while( drained < filled )
    {
        ssize_t count = recv( pair[0], filler, sizeof( filler ), MSG_DONTWAIT );
        CHECK( count > 0 );
        drained += (size_t)count;
    }
    CHECK( drained == filled );
    console_set_command_mode( session );
    console_process();
    CHECK( console_get_debugger() == NULL );
    CHECK( recv( pair[0], filler, sizeof( filler ), MSG_DONTWAIT ) == 0 );
    close( pair[0] );
}

int main( void )
{
    CHECK( emulator_platform_init( LCD_WIDTH, LCD_HEIGHT ) );
    check_stepping_equivalence();
    check_pause_and_memory_commands();
    check_trap_commands();
    check_trace_commands();
    check_write_timeout();
    emulator_platform_shutdown();
    return EXIT_SUCCESS;
}
