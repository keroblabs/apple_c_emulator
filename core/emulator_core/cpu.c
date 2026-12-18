#include "cpu.h"
#include "system_timer.h"
#include "debug.h"
#include "ram_ctrl.h"
#include "led_frame.h"
#include "video.h"
#include "paddles.h"

//////////////////////////////////////////////////////////////////////////////////////

#define  AF_SIGN                        0x80
#define  AF_OVERFLOW                    0x40
#define  AF_RESERVED                    0x20
#define  AF_BREAK                       0x10
#define  AF_DECIMAL                     0x08
#define  AF_INTERRUPT                   0x04
#define  AF_ZERO                        0x02
#define  AF_CARRY                       0x01

#define DEFAULT_CPU_CYCLE_PERIOD		100
#define CPU_LOOP_COUNT					40

#define IRQ_STATE_NONE                  0
#define IRQ_STATE_PENDING               1
#define IRQ_STATE_SERVING               2

#ifdef TIMA_LINUX
#define CPY_CYCLE_MS                    10
#elif defined __MACH__
#define CPY_CYCLE_MS                    10
#else
#define CPY_CYCLE_MS                    0
#endif

//////////////////////////////////////////////////////////////////////////////////////

static board_data_t * board;
static uint64_t cpu_deadline_us;
static uint32_t cpu_cycle_counter;
static bool_t cpu_throttled;
static cpu_execution_state_t execution_state;
static bool_t turbo_mode;
static uint32_t loop_cnt;
static uint16_t prev_pc;
static uint32_t total_of_cycles = 0;
static uint32_t benchmark_cycles = 0;
static uint32_t cpu_max_cycles;
static uint64_t start_halt_us;
static uint32_t cpu_usage;
static bool_t enable_trace = FALSE;
static cpu_trace_result_t cycle_trace;
static dump_hdl_t cycle_trace_output;
static bool_t cycle_trace_skip_breakpoint;
static uint32_t cpu_cycle_ms;

static step_hook_t * step_hook_list;
static co_proc_hdl_t p_co_proc;
static interrupt_hdl_t p_irq;

static uint16_t addr;
static bool_t flagc;
static bool_t flagn;
static bool_t flagv;
static bool_t flagz;
static uint16_t temp;
static uint16_t val;
static uint32_t cycles;
static bool_t indexed_page_crossed;
static bool_t operand_is_fetch;
static uint16_t brkpoint_list[CPU_MAX_BRKPOINT];
static regsrec_t regs;

static cpu_trap_t traps[CPU_MAX_TRAPS];
static size_t trap_count;
static bool_t traps_enabled = TRUE;
static bool_t trap_pending;
static cpu_trap_hit_t trap_hit;

//////////////////////////////////////////////////////////////////////////////////////

static size_t cpu_trap_index( uint16_t address )
{
    for( size_t i = 0; i < trap_count; i++ )
    {
        if( traps[i].address == address ) return i;
    }
    return trap_count;
}

static INLINE void cpu_check_trap( cpu_trap_access_t access, uint16_t address, uint8_t value )
{
    if( trap_count == 0 || !traps_enabled || trap_pending ) return;

    size_t index = cpu_trap_index( address );
    if( index == trap_count || traps[index].access != access ||
        (traps[index].match_value && traps[index].value != value) )
        return;

    trap_hit.address = address;
    trap_hit.value = value;
    trap_hit.access = access;
    trap_pending = TRUE;
}

static INLINE uint8_t cpu_fetch_8(uint16_t addr)
{
    return ram_ctrl_read_8( addr );
}

static INLINE uint16_t cpu_fetch_16( uint16_t addr )
{
    return ram_ctrl_read_16( addr );
}

static INLINE uint8_t cpu_read_8(uint16_t addr)
{
    uint8_t data = ram_ctrl_read_8( addr );
    cpu_check_trap( CPU_TRAP_READ, addr, data );
    return data;
}

static INLINE uint16_t cpu_read_16(uint16_t addr)
{
    uint8_t lo = cpu_read_8( addr );
    uint8_t hi = cpu_read_8( (uint16_t)(addr + 1) );
    return (uint16_t)(lo | ((uint16_t)hi << 8));
}

static INLINE void cpu_write_8(uint16_t addr, uint8_t data)
{
    ram_ctrl_write_8( addr, data );
    cpu_check_trap( CPU_TRAP_WRITE, addr, data );
}

static INLINE uint16_t cpu_indexed_address( uint16_t base, uint8_t index )
{
    uint16_t address = base + index;
    indexed_page_crossed = (base ^ address) >= 0x100u;
    return address;
}

static INLINE uint8_t cpu_read_effective_8( void )
{
    return operand_is_fetch ? cpu_fetch_8( addr ) : cpu_read_8( addr );
}

static INLINE uint8_t cpu_read_operand( void )
{
    cycles += indexed_page_crossed;
    return cpu_read_effective_8();
}

//////////////////////////////////////////////////////////////////////////////////////

#include "instr_defs.h"
#include "instr_code.h"

//////////////////////////////////////////////////////////////////////////////////////

void cpu_set_breakpoint( uint8_t index, uint16_t brk_addr )
{
    if( index < CPU_MAX_BRKPOINT ) brkpoint_list[index] = brk_addr;
}
uint16_t cpu_get_breakpoint( uint8_t index )
{
    if( index < CPU_MAX_BRKPOINT ) return brkpoint_list[index];
    return 0;
}

bool_t cpu_traps_enabled( void )
{
    return traps_enabled;
}

void cpu_traps_enable( bool_t enabled )
{
    traps_enabled = enabled;
}

bool_t cpu_trap_set( uint16_t address, cpu_trap_access_t access, const uint8_t * expected_value )
{
    size_t index = cpu_trap_index( address );
    if( index == trap_count )
    {
        if( trap_count == CPU_MAX_TRAPS ) return FALSE;
        trap_count++;
    }
    traps[index] = (cpu_trap_t){
        .address = address,
        .value = expected_value != NULL ? *expected_value : 0,
        .match_value = expected_value != NULL,
        .access = access,
    };
    return TRUE;
}

bool_t cpu_trap_clear( uint16_t address )
{
    size_t index = cpu_trap_index( address );
    if( index == trap_count ) return FALSE;

    traps[index] = traps[--trap_count];
    return TRUE;
}

bool_t cpu_trap_get( size_t index, cpu_trap_t * rule )
{
    if( index >= trap_count ) return FALSE;
    *rule = traps[index];
    return TRUE;
}

bool_t cpu_trap_get_hit( cpu_trap_hit_t * hit )
{
    if( !trap_pending || execution_state != CPU_EXEC_STOPPED ) return FALSE;

    *hit = trap_hit;
    return TRUE;
}

static bool_t is_brk_point( uint16_t pc_addr )
{
    for( int i = 0; i < CPU_MAX_BRKPOINT; i++ )
    {
        if( brkpoint_list[i] == pc_addr ) return TRUE;
    }
    
    return FALSE;
}

static INLINE void cpu_loop( void )
{
	uint8_t status = board->p_loop( total_of_cycles );

	switch( status )
	{
		case STATUS_IRQ:
			regs.irq = 0;
			break;

		case STATUS_NMI:
			regs.nmi = 0;
			break;
	}
}

static void cpu_default_co_proc( uint16_t co_proc_addr )
{
    switch( cpu_fetch_8( co_proc_addr ) )
    {
        case CO_PROC_SET_BRKPOINT:
            cpu_set_breakpoint( cpu_fetch_8( co_proc_addr + 2 ), cpu_fetch_16( co_proc_addr + 3 ) );
            break;

        case CO_PROC_ENABLE_TRACE:
            enable_trace = TRUE;
            break;
    }
}

static void cpu_exec_step( uint16_t pc_addr )
{
    step_hook_t * p_hook = step_hook_list;
    while( p_hook != NULL )
    {
        p_hook->hdl( pc_addr, p_hook->p_data );
        p_hook = p_hook->p_next;
    }
}

static bool_t cpu_default_irq( void )
{
    return FALSE;
}

static void cpu_advance_cycles( uint32_t elapsed )
{
    total_of_cycles += elapsed;
    benchmark_cycles += elapsed;
    if( !turbo_mode ) cpu_cycle_counter += elapsed;
    if( cycle_trace.requested_cycles != 0 ) cycle_trace.elapsed_cycles += elapsed;

    #ifdef ENABLE_VIDEO
    video_advance( elapsed );
    #endif
}

uint32_t cpu_execute( void )
{
    if( execution_state == CPU_EXEC_STOPPED ) return 0;
    trap_pending = FALSE;

    if( execution_state == CPU_EXEC_RUNNING )
    {
        if( !cycle_trace_skip_breakpoint && is_brk_point( regs.pc ) )
        {
            execution_state = CPU_EXEC_STOPPED;
            cpu_exec_step( regs.pc );
            return 0;
        }

        if( cpu_cycle_counter >= cpu_max_cycles )
        {
            if( !system_timer_deadline_reached( cpu_deadline_us ) )
            {
                if( !cpu_throttled )
                {
                    cpu_throttled = TRUE;
                    cpu_usage = (uint32_t)((system_timer_get_us() - start_halt_us) * 100u / (cpu_cycle_ms * 1000u));
                }
                return 0;
            }

            cpu_deadline_us = system_timer_deadline_after_ms( cpu_cycle_ms );
            cpu_cycle_counter = 0;
            cpu_throttled = FALSE;
            start_halt_us = system_timer_get_us();
        }
    }

    /* A throttled call must not consume the first-instruction exception. */
    cycle_trace_skip_breakpoint = FALSE;
    if( cycle_trace_output != NULL )
        disasm_instruction( cycle_trace_output, regs.pc, DISASM_REGISTERS );

    cycles = 0;
    AF_TO_EF;

    uint8_t opcode = cpu_fetch_8( regs.pc );
    addr = 0;
    indexed_page_crossed = FALSE;
    operand_is_fetch = FALSE;
    uint16_t disasm_pc = prev_pc = regs.pc++;

    INSTR_DECODE( opcode )

    if( enable_trace && cycle_trace.requested_cycles == 0 )
    {
        disasm_instruction( board->p_print, disasm_pc, DISASM_REGISTERS );
        board->p_print( "\n" );
    }

    uint32_t instruction_cycles = cycles;
    cpu_advance_cycles( instruction_cycles );

    if( --loop_cnt == 0 )
    {
        loop_cnt = CPU_LOOP_COUNT;
        cpu_loop();
    }

    paddle_loop( total_of_cycles );

    if( !regs.stp )
    {
        if( !regs.nmi )
        {
            if( regs.wai )
            {
                regs.pc++;
                regs.wai = 0;
            }
            NMI;
            regs.nmi = 1;
        }

        if( ( ( regs.irq == IRQ_STATE_NONE ) && p_irq() ) ||
            ( ( regs.irq == IRQ_STATE_PENDING ) && !(regs.ps & AF_INTERRUPT) ) )
        {
            if( regs.wai )
            {
                regs.pc++;
                regs.wai = 0;
            }

            regs.irq = IRQ_STATE_PENDING;
            if( !(regs.ps & AF_INTERRUPT) )
            {
                IRQ;
                regs.irq = IRQ_STATE_SERVING;
            }
        }
    }

    cpu_advance_cycles( cycles - instruction_cycles );
    EF_TO_AF;

    if( trap_pending || execution_state == CPU_EXEC_STEPPING ||
        (cycle_trace.requested_cycles != 0 && cycle_trace.elapsed_cycles >= cycle_trace.requested_cycles) )
    {
        if( trap_pending ) trap_hit.instruction_pc = disasm_pc;
        execution_state = CPU_EXEC_STOPPED;
        cpu_exec_step( regs.pc );
    }

    return cycles;
}

void cpu_dump_regs( dump_hdl_t dump_hdl )
{
	// A=00 X=00 Y=00 SP=0000 PS=00 PC=0000
	sprintf( debug_temp_string, "  A=%02X X=%02X Y=%02X SP=%04X PS=%02X PC=%04X", regs.a, regs.x, regs.y, regs.sp, regs.ps, regs.pc );
	dump_hdl( debug_temp_string );
}

void cpu_benchmark_reset( void )
{
	benchmark_cycles = 0;
}

void cpu_turbo_mode( bool_t state )
{
	turbo_mode = state;
	led_show( LED_ID_TURBO, state );
}

bool_t cpu_get_turbo_mode( void )
{
	return turbo_mode;
}

cpu_execution_state_t cpu_get_execution_state( void )
{
    return execution_state;
}

void cpu_pause( void )
{
    execution_state = CPU_EXEC_STOPPED;
}

static void cpu_trace_clear( void )
{
    cycle_trace = (cpu_trace_result_t){ 0 };
    cycle_trace_output = NULL;
    cycle_trace_skip_breakpoint = FALSE;
}

bool_t cpu_request_step( void )
{
    if( execution_state != CPU_EXEC_STOPPED ) return FALSE;
    cpu_trace_clear();
    execution_state = CPU_EXEC_STEPPING;
    return TRUE;
}

void cpu_continue( void )
{
    cpu_trace_clear();
    execution_state = CPU_EXEC_RUNNING;
}

bool_t cpu_trace_start( uint32_t count, dump_hdl_t output )
{
    if( count == 0 || (execution_state == CPU_EXEC_RUNNING && cycle_trace.requested_cycles != 0) )
        return FALSE;

    cycle_trace = (cpu_trace_result_t){ .requested_cycles = count };
    cycle_trace_output = output;
    cycle_trace_skip_breakpoint = execution_state == CPU_EXEC_STOPPED;
    execution_state = CPU_EXEC_RUNNING;
    return TRUE;
}

bool_t cpu_trace_get_result( cpu_trace_result_t * result )
{
    if( execution_state != CPU_EXEC_STOPPED || cycle_trace.requested_cycles == 0 ) return FALSE;

    *result = cycle_trace;
    return TRUE;
}

uint16_t cpu_get_pc( void )
{
    return prev_pc;
}

uint32_t cpu_get_total_cycles( void )
{
    return total_of_cycles;
}

uint32_t cpu_benchmark_read( void )
{
	return benchmark_cycles;
}

uint32_t cpu_usage_read( void )
{
	return cpu_usage;
}

void cpu_boost( void )
{
    cpu_cycle_counter = 0;
}

void cpu_hook_step( step_hook_t * hook_data, cpu_halt_step_t new_hook, void * p_data )
{
    hook_data->hdl = new_hook;
    hook_data->p_data = p_data;
    
    hook_data->p_next = step_hook_list;
    step_hook_list = hook_data;
}

interrupt_hdl_t cpu_hook_irq( interrupt_hdl_t new_hook )
{
    interrupt_hdl_t ret = p_irq;
    p_irq = new_hook;
    return ret;
}

co_proc_hdl_t cpu_hook_co_proc( co_proc_hdl_t new_hook )
{
    co_proc_hdl_t ret = p_co_proc;
    p_co_proc = new_hook;
    return ret;
}

void cpu_get_regs( regsrec_t * p_regs )
{
    memcpy( p_regs, &regs, sizeof( regs ) );
}

void cpu_set_acu( uint8_t acu )
{
    regs.a = acu;
}

void cpu_set_regx( uint8_t regx )
{
    regs.x = regx;
}

void cpu_set_regy( uint8_t regy )
{
    regs.y = regy;
}

uint32_t cpu_get_run_period( void )
{
    return cpu_cycle_ms;
}

void cpu_reset( void )
{
    cpu_trace_clear();

	regs.a  = 0;
	regs.x  = 0;
	regs.y  = 0;
	regs.ps = 0x30;                       // set unused bit 5 to 1 and BRK=1
	regs.pc = cpu_fetch_16(0xFFFC);
	regs.sp = 0x01FF;

	regs.irq   = IRQ_STATE_NONE;
	regs.nmi   = 1;
	regs.wai   = 0;
	regs.stp   = 0;
    
    memset( brkpoint_list, 0x00, sizeof( brkpoint_list ) );
    trap_count = 0;
    trap_pending = FALSE;
    traps_enabled = TRUE;

	prev_pc = regs.pc;

	total_of_cycles = 0;
	loop_cnt = CPU_LOOP_COUNT;

	if( cpu_cycle_ms == 0 )
	{
		cpu_cycle_ms = DEFAULT_CPU_CYCLE_PERIOD;
	}

	cpu_deadline_us = system_timer_deadline_after_ms( cpu_cycle_ms );
	start_halt_us = system_timer_get_us();
	cpu_throttled = FALSE;
	execution_state = CPU_EXEC_RUNNING;
	turbo_mode = FALSE;
	cpu_max_cycles = ( ( CPU_CLOCK_HZ + 1000 ) / ( 900 / cpu_cycle_ms ) );
	cpu_cycle_counter = 0;

	regs.ps = (regs.ps | AF_INTERRUPT) & ~AF_DECIMAL;
	regs.sp = 0x0100 | ((regs.sp - 3) & 0xFF);
}

void cpu_init( void * board_data )
{
    board = (board_data_t * )board_data;
    p_irq = cpu_default_irq;
    p_co_proc = cpu_default_co_proc;
    
    step_hook_list = NULL;
    cpu_cycle_ms   = CPY_CYCLE_MS;
}
