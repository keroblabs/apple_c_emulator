#include "cmd_brkpoint.h"
#include "cpu.h"
#include "debug.h"
#include "ram_ctrl.h"
#include "keyboard.h"
#include "sw_switch.h"
#include <ctype.h>
#include <inttypes.h>

///////////////////////////////////////////////////////////////

static void cmd_brk_handler( console_instance_t * p_instance, char * input );
static void cmd_trap_handler( console_instance_t * p_instance, char * input );
static void cmd_step_handler( console_instance_t * p_instance, char * input );
static void cmd_cont_handler( console_instance_t * p_instance, char * input );
static void cmd_trace_handler( console_instance_t * p_instance, char * input );
static void cmd_pause_handler( console_instance_t * p_instance, char * input );
static void cmd_status_handler( console_instance_t * p_instance, char * input );
static void cmd_dump_handler( console_instance_t * p_instance, char * input );
static void cmd_disasm_handler( console_instance_t * p_instance, char * input );
static void cmd_peek_handler( console_instance_t * p_instance, char * input );
static void cmd_poke_handler( console_instance_t * p_instance, char * input );
static void cmd_zpg16_handler( console_instance_t * p_instance, char * input );
static void cmd_spoof_handler( console_instance_t * p_instance, char * input );
static void cmd_sw_switch_dump_handler( console_instance_t * p_instance, char * input );

///////////////////////////////////////////////////////////////

static command_data_t command_brk =    { "brk",    NULL, cmd_brk_handler  };
static command_data_t command_trap =   { "trap",   NULL, cmd_trap_handler };
static command_data_t command_step =   { "step",   NULL, cmd_step_handler };
static command_data_t command_next =   { "next",   NULL, cmd_step_handler };
static command_data_t command_cont =   { "cont",   NULL, cmd_cont_handler };
static command_data_t command_trace =  { "trace",  NULL, cmd_trace_handler };
static command_data_t command_pause =  { "pause",  NULL, cmd_pause_handler };
static command_data_t command_status = { "status", NULL, cmd_status_handler };
static command_data_t command_dump =   { "dump",   NULL, cmd_dump_handler };
static command_data_t command_disasm = { "disasm", NULL, cmd_disasm_handler };
static command_data_t command_peek =   { "peek",   NULL, cmd_peek_handler };
static command_data_t command_poke =   { "poke",   NULL, cmd_poke_handler };
static command_data_t command_zpg16 =  { "zpg16",  NULL, cmd_zpg16_handler };
static command_data_t command_spoof =  { "spoof",  NULL, cmd_spoof_handler };
static command_data_t command_softsw = { "softsw", NULL, cmd_sw_switch_dump_handler };

///////////////////////////////////////////////////////////////

static step_hook_t local_step;

///////////////////////////////////////////////////////////////

static void cmd_print_line( char * line )
{
    console_printk( "%s\r\n", line );
}

static void print_stop( uint16_t pc_addr, const cpu_trace_result_t * trace )
{
    if( trace != NULL )
        console_printk( "Trace %s: %" PRIu64 " cycles (requested %" PRIu32 ")\r\n",
                        trace->elapsed_cycles >= trace->requested_cycles ? "complete" : "interrupted",
                        trace->elapsed_cycles, trace->requested_cycles );
    else
        disasm_instruction( cmd_print_line, pc_addr, DISASM_COMMENT );
    cpu_dump_regs( cmd_print_line );
}

static void cmd_brk_cpu_step( uint16_t pc_addr, void * p_data )
{
    console_instance_t * debugger = console_get_debugger();
    if( debugger == NULL ) return;

    cpu_trace_result_t trace;
    bool_t traced = cpu_trace_get_result( &trace );
    cpu_trap_hit_t hit;
    if( cpu_trap_get_hit( &hit ) )
    {
        console_printk( "Trap hit: %s $%04X = $%02X at PC=$%04X\r\n",
                        hit.access == CPU_TRAP_READ ? "read" : "write",
                        (unsigned)hit.address, (unsigned)hit.value, (unsigned)hit.instruction_pc );

        if( !traced ) disasm_instruction( cmd_print_line, hit.instruction_pc, DISASM_COMMENT );
    }
    print_stop( pc_addr, traced ? &trace : NULL );
    console_set_command_mode( debugger );
}

static void cmd_step_handler( console_instance_t * p_instance, char * input )
{
    if( !cpu_request_step() )
    {
        console_command_printk( p_instance->socket_accepted, "Error: CPU is not stopped\r\n" );
        return;
    }

    console_select_debugger( p_instance );
    p_instance->command_mode = FALSE;
}

static void cmd_cont_handler( console_instance_t * p_instance, char * input )
{
    console_select_debugger( p_instance );
    cpu_continue();
}

static void cmd_pause_handler( console_instance_t * p_instance, char * input )
{
    console_select_debugger( p_instance );
    bool_t was_running = cpu_get_execution_state() != CPU_EXEC_STOPPED;
    cpu_pause();

    regsrec_t regs;
    cpu_get_regs( &regs );
    cpu_trace_result_t trace;
    print_stop( regs.pc, was_running && cpu_trace_get_result( &trace ) ? &trace : NULL );
}

static void cmd_status_handler( console_instance_t * p_instance, char * input )
{
    static const char * const states[] = {
        [CPU_EXEC_RUNNING] = "running",
        [CPU_EXEC_STOPPED] = "stopped",
        [CPU_EXEC_STEPPING] = "stepping",
    };
    regsrec_t regs;
    cpu_get_regs( &regs );
    console_command_printk( p_instance->socket_accepted, "Status: %s PC=$%04X cycles=%" PRIu32 "\r\n",
                            states[cpu_get_execution_state()], (unsigned)regs.pc, cpu_get_total_cycles() );
}

static void cmd_sw_switch_dump_handler( console_instance_t * p_instance, char * input )
{
    sw_switch_dump( cmd_print_line );
}

static void cmd_zpg16_handler( console_instance_t * p_instance, char * input )
{
    if( input == NULL ) return;
    uint32_t zpg_addr;
    uint32_t out_addr;
    
    if( !strcmp( input, "help" ) )
    {
        console_command_printk( p_instance->socket_accepted, "zpg16 ind $addr\n" );
        console_command_printk( p_instance->socket_accepted, "zpg16 $addr\n" );
    }
    else if( ( strlen( input ) > 1 ) && !strncmp( input, "$", 1 ) )
    {
        sscanf( &input[1], "%x", &zpg_addr );
        out_addr = global_memory_read( ( zpg_addr & 0xFF ) + 1 );
        out_addr = ( out_addr << 8 ) | global_memory_read( ( zpg_addr & 0xFF ) );
        console_command_printk( p_instance->socket_accepted, "zpg16 = $%04x\n", out_addr );
    }
    else if( ( strlen( input ) > 5 ) && !strncmp( input, "ind $", 5 ) )
    {
        sscanf( &input[5], "%x", &zpg_addr );
        out_addr = global_memory_read( ( zpg_addr & 0xFF ) + 1 );
        out_addr = ( out_addr << 8 ) | global_memory_read( ( zpg_addr & 0xFF ) );
        console_command_printk( p_instance->socket_accepted, "zpg16 (ind) = $%02x\n", global_memory_read( out_addr ) );
    }
}

static const char * parse_hex( const char * input, uint32_t max, uint32_t * value )
{
    if( input == NULL || *input != '$' || !isxdigit( (unsigned char)input[1] ) ) return NULL;
    char * end;
    unsigned long number = strtoul( input + 1, &end, 16 );
    if( number > max ) return NULL;
    *value = (uint32_t)number;
    return end;
}

static bool_t parse_count( const char * input, uint32_t max, uint32_t * count )
{
    if( input == NULL || !isdigit( (unsigned char)*input ) ) return FALSE;
    char * end;
    unsigned long long value = strtoull( input, &end, 10 );
    if( *end != '\0' || value == 0 || value > max ) return FALSE;
    *count = (uint32_t)value;
    return TRUE;
}

static void cmd_trace_handler( console_instance_t * p_instance, char * input )
{
    const char * count_arg = NULL;
    dump_hdl_t output = NULL;
    if( input != NULL && strncmp( input, "cycles ", 7 ) == 0 )
    {
        count_arg = input + 7;
        output = cmd_print_line;
    }
    else if( input != NULL && strncmp( input, "run ", 4 ) == 0 )
    {
        count_arg = input + 4;
    }

    uint32_t count;
    if( !parse_count( count_arg, UINT32_MAX, &count ) )
        console_command_printk( p_instance->socket_accepted, "Usage: trace cycles <count> | trace run <count>\r\n" );
    else if( !cpu_trace_start( count, output ) )
        console_command_printk( p_instance->socket_accepted, "Error: trace already running\r\n" );
    else
        console_select_debugger( p_instance );
}

static void print_trap_usage( console_instance_t * p_instance )
{
    console_command_printk( p_instance->socket_accepted, "Usage: trap state [on|off]\r\n"
                            "       trap list\r\n"
                            "       trap read $addr [$value]\r\n"
                            "       trap write $addr [$value]\r\n"
                            "       trap clear $addr\r\n" );
}

static void print_trap_rule( console_instance_t * p_instance, const char * prefix, const cpu_trap_t * rule )
{
    const char * access_name = rule->access == CPU_TRAP_READ ? "read" : "write";
    if( rule->match_value )
        console_command_printk( p_instance->socket_accepted, "%s%s $%04X = $%02X\r\n",
                                prefix, access_name, (unsigned)rule->address, (unsigned)rule->value );
    else
        console_command_printk( p_instance->socket_accepted, "%s%s $%04X\r\n",
                                prefix, access_name, (unsigned)rule->address );
}

static void cmd_trap_handler( console_instance_t * p_instance, char * input )
{
    if( input == NULL )
    {
        print_trap_usage( p_instance );
        return;
    }

    if( strcmp( input, "list" ) == 0 )
    {
        cpu_trap_t rule;
        for( size_t i = 0; cpu_trap_get( i, &rule ); i++ )
            print_trap_rule( p_instance, "", &rule );
        return;
    }

    if( strcmp( input, "state" ) == 0 || strcmp( input, "state on" ) == 0 || strcmp( input, "state off" ) == 0 )
    {
        if( input[5] != '\0' )
        {
            bool_t enabled = strcmp( input, "state on" ) == 0;
            cpu_traps_enable( enabled );
            if( enabled ) console_select_debugger( p_instance );
        }
        console_command_printk( p_instance->socket_accepted, "Trap state: %s\r\n", cpu_traps_enabled() ? "on" : "off" );
        return;
    }

    uint32_t address;
    if( strncmp( input, "clear ", 6 ) == 0 )
    {
        const char * end = parse_hex( input + 6, UINT16_MAX, &address );
        if( end == NULL || *end != '\0' )
            print_trap_usage( p_instance );
        else if( cpu_trap_clear( (uint16_t)address ) )
            console_command_printk( p_instance->socket_accepted, "Trap cleared: $%04X\r\n", (unsigned)address );
        else
            console_command_printk( p_instance->socket_accepted, "Error: no trap set at $%04X\r\n", (unsigned)address );
        return;
    }

    cpu_trap_access_t access;
    const char * address_arg;
    if( strncmp( input, "read ", 5 ) == 0 )
    {
        access = CPU_TRAP_READ;
        address_arg = input + 5;
    }
    else if( strncmp( input, "write ", 6 ) == 0 )
    {
        access = CPU_TRAP_WRITE;
        address_arg = input + 6;
    }
    else
    {
        print_trap_usage( p_instance );
        return;
    }

    uint32_t value = 0;
    const char * end = parse_hex( address_arg, UINT16_MAX, &address );
    bool_t has_value = end != NULL && *end == ' ';
    if( has_value ) end = parse_hex( end + 1, UINT8_MAX, &value );
    if( end == NULL || *end != '\0' )
    {
        print_trap_usage( p_instance );
        return;
    }

    const cpu_trap_t rule = {
        .address = (uint16_t)address,
        .value = (uint8_t)value,
        .match_value = has_value,
        .access = access,
    };
    if( !cpu_trap_set( rule.address, rule.access, rule.match_value ? &rule.value : NULL ) )
    {
        console_command_printk( p_instance->socket_accepted, "Error: trap table is full (%u addresses)\r\n",
                                (unsigned)CPU_MAX_TRAPS );
        return;
    }

    console_select_debugger( p_instance );
    print_trap_rule( p_instance, "Trap set: ", &rule );
}

static bool_t parse_memory_range( const char * input, uint32_t * addr, uint32_t * count )
{
    const char * count_arg = parse_hex( input, UINT16_MAX, addr );
    return count_arg != NULL && *count_arg == ' ' && parse_count( count_arg + 1, 0x10000u, count );
}

static void cmd_dump_handler( console_instance_t * p_instance, char * input )
{
    uint32_t addr, count;
    if( !parse_memory_range( input, &addr, &count ) || count > 256 || count > 0x10000u - addr )
    {
        console_command_printk( p_instance->socket_accepted, "Usage: dump $addr count (1-256 bytes, no wrap)\r\n" );
        return;
    }

    const uint32_t end = addr + count;
    while( addr < end )
    {
        const unsigned column = addr % 16;
        const uint32_t row_end = MIN( end, addr + 16 - column );
        char line[7 + 16 * 3];
        size_t used = (size_t)snprintf( line, sizeof( line ), "$%04X:%*s", (unsigned)addr, (int)(column * 3), "" );
        for( ; addr < row_end; addr++ )
        {
            uint8_t byte;
            if( ram_ctrl_peek_8( (uint16_t)addr, &byte ) )
                used += (size_t)snprintf( line + used, sizeof( line ) - used, " %02X", (unsigned)byte );
            else
                used += (size_t)snprintf( line + used, sizeof( line ) - used, " ??" );
        }
        console_command_printk( p_instance->socket_accepted, "%s\r\n", line );
    }
}

static void cmd_disasm_handler( console_instance_t * p_instance, char * input )
{
    uint32_t addr, count;
    if( !parse_memory_range( input, &addr, &count ) )
    {
        console_command_printk( p_instance->socket_accepted, "Usage: disasm $addr count\r\n" );
        return;
    }
    for( ; addr <= UINT16_MAX && count != 0; count-- )
    {
        addr += disasm_instruction( cmd_print_line, (uint16_t)addr, DISASM_COMMENT );
    }
}

static void cmd_spoof_handler( console_instance_t * p_instance, char * input )
{
    uint32_t key_value;
    const char * end = parse_hex( input, UINT8_MAX, &key_value );
    if( end == NULL || *end != '\0' )
    {
        console_command_printk( p_instance->socket_accepted, "Usage: spoof $key\r\n" );
        return;
    }

    if( !keyboard_spoof_key( (uint8_t)key_value ) )
    {
        console_command_printk( p_instance->socket_accepted, "Error: keyboard buffer is full\r\n" );
    }
}

static void cmd_peek_handler( console_instance_t * p_instance, char * input )
{
    uint32_t addr;
    const char * end = parse_hex( input, UINT16_MAX, &addr );
    if( end == NULL || *end != '\0' )
    {
        console_command_printk( p_instance->socket_accepted, "Usage: peek $addr\r\n" );
        return;
    }

    uint8_t byte = ram_ctrl_read_8( (uint16_t)addr );
    console_command_printk( p_instance->socket_accepted, "$%04X: %02X\r\n", (unsigned)addr, (unsigned)byte );
}

static void cmd_poke_handler( console_instance_t * p_instance, char * input )
{
    uint32_t addr, byte;
    const char * end = parse_hex( input, UINT16_MAX, &addr );
    if( end != NULL && *end == ' ' ) end = parse_hex( end + 1, UINT8_MAX, &byte );
    else end = NULL;
    if( end == NULL || *end != '\0' )
    {
        console_command_printk( p_instance->socket_accepted, "Usage: poke $addr $value\r\n" );
        return;
    }

    if( !ram_ctrl_write_8( (uint16_t)addr, (uint8_t)byte ) )
    {
        console_command_printk( p_instance->socket_accepted, "Error: $%04X is read-only\r\n", (unsigned)addr );
        return;
    }
    console_command_printk( p_instance->socket_accepted, "$%04X <- $%02X\r\n", (unsigned)addr, (unsigned)byte );
}

static void cmd_brk_handler( console_instance_t * p_instance, char * input )
{
    if( input == NULL ) return;
    
    if( !strcmp( input, "help" ) )
    {
        console_command_printk( p_instance->socket_accepted, "brk add $addr\n" );
        console_command_printk( p_instance->socket_accepted, "brk del index\n" );
        console_command_printk( p_instance->socket_accepted, "brk list\n" );
    }
    else if( !strcmp( input, "list" ) )
    {
        for( int i = 0; i < CPU_MAX_BRKPOINT; i++ )
        {
            uint16_t brk_addr = cpu_get_breakpoint( i );
            if( brk_addr != 0 ) console_command_printk( p_instance->socket_accepted, "%d: $%04X\n", i, brk_addr );
        }
    }
    else if( ( strlen( input ) > 4 ) && !strncmp( input, "del ", 4 ) )
    {
        uint8_t index = input[4] - '0';
        if( index < CPU_MAX_BRKPOINT ) cpu_set_breakpoint( index, 0x0000 );
        console_select_debugger( p_instance );
    }
    else if( ( strlen( input ) > 5 ) && !strncmp( input, "add $", 5 ) )
    {
        uint32_t brk_addr = 0;
        sscanf( &input[5], "%x", &brk_addr );
        
        for( int i = 0; i < CPU_MAX_BRKPOINT; i++ )
        {
            if( cpu_get_breakpoint( i ) == 0x0000 )
            {
                cpu_set_breakpoint( i, ( uint16_t )( brk_addr & 0xFFFF ) );
                console_command_printk( p_instance->socket_accepted, "New breakpoint %d: $%04X\n", i, brk_addr );
                console_select_debugger( p_instance );
                break;
            }
        }
    }
}

void commands_add_breakpoint( void )
{
    cpu_hook_step( &local_step, cmd_brk_cpu_step, NULL );
    console_add_command( &command_brk );
    console_add_command( &command_trap );
    console_add_command( &command_step );
    console_add_command( &command_cont );
    console_add_command( &command_trace );
    console_add_command( &command_next );
    console_add_command( &command_pause );
    console_add_command( &command_status );
    console_add_command( &command_dump );
    console_add_command( &command_disasm );
    console_add_command( &command_peek );
    console_add_command( &command_poke );
    console_add_command( &command_zpg16 );
    console_add_command( &command_spoof );
    console_add_command( &command_softsw );
}
