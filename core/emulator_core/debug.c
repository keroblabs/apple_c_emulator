#include "board.h"
#include "debug.h"
#include "sw_switch.h"
#include "debug.h"
#include "cpu.h"
#include "ram_ctrl.h"
#include "video.h"
#include "led_frame.h"

////////////////////////////////////////////////////////////////////////////////////

#define TRACE_DATA_MAX		8192
#define BREAK_DATA_MAX		32

#define  ADDR_IMPLIED		  0
#define  ADDR_INVALID1        1
#define  ADDR_INVALID2        2
#define  ADDR_INVALID3        3
#define  ADDR_IMM        4
#define  ADDR_ABS        5
#define  ADDR_ZPG        6
#define  ADDR_ABSX       7
#define  ADDR_ABSY       8
#define  ADDR_ZPGX       9
#define  ADDR_ZPGY       10
#define  ADDR_REL        11
#define  ADDR_INDX       12
#define  ADDR_ABSIINDX   13
#define  ADDR_INDY       14
#define  ADDR_IZPG       15
#define  ADDR_IABS       16

////////////////////////////////////////////////////////////////////////////////////

typedef struct _trace_entry_t
{
	uint16_t pc;
	uint8_t data[4];

} trace_entry_t;

typedef struct _addrrec
{
    const char format[12];
    uint8_t   bytes;
    bool_t add_comment;
    uint8_t show_reg;
} addrrec_t;

////////////////////////////////////////////////////////////////////////////////////

#ifdef TEXT
#undef TEXT
#endif

#define TEXT(a) a

#define SHOW_REG_NONE       0
#define SHOW_REG_ACC        1
#define SHOW_REG_X          2
#define SHOW_REG_Y          3

////////////////////////////////////////////////////////////////////////////////////

char debug_temp_string[256];

//////////////////////////////////////////////////////////////////////////////////////

#include "instr_disasm.h"
#include "instr_code.h"

//////////////////////////////////////////////////////////////////////////////////////

static const addrrec_t addressmode[] = { {TEXT("        ") ,1, FALSE, SHOW_REG_NONE },    // (implied)
								 {TEXT("        ")		,1, FALSE, SHOW_REG_NONE },        // INVALID1
								 {TEXT("        ")		,2, FALSE, SHOW_REG_NONE },        // INVALID2
								 {TEXT("        ")		,3, FALSE, SHOW_REG_NONE },        // INVALID3
								 {TEXT("#$%02X    ")	,2, FALSE, SHOW_REG_NONE },        // ADDR_IMM
								 {TEXT("$%04X   ")		,3, TRUE , SHOW_REG_NONE },        // ADDR_ABS
								 {TEXT("$%02X     ")	,2, TRUE , SHOW_REG_NONE },        // ADDR_ZPG
								 {TEXT("$%04X,X ")		,3, TRUE , SHOW_REG_X    },        // ADDR_ABSX
								 {TEXT("$%04X,Y ")		,3, TRUE , SHOW_REG_Y    },        // ADDR_ABSY
								 {TEXT("$%02X,X   ")	,2, TRUE , SHOW_REG_X    },        // ADDR_ZPGX
								 {TEXT("$%02X,Y   ")	,2, TRUE , SHOW_REG_Y    },        // ADDR_ZPGY
								 {TEXT("$%04X   ")		,2, TRUE , SHOW_REG_NONE },        // ADDR_REL
								 {TEXT("($%02X,X)  ")	,2, TRUE , SHOW_REG_X    },        // ADDR_INDX
								 {TEXT("($%04X,X) ")	,3, TRUE , SHOW_REG_X    },        // ADDR_ABSIINDX
								 {TEXT("($%02X),Y ")	,2, TRUE , SHOW_REG_Y    },        // ADDR_INDY
								 {TEXT("($%02X)    ")	,2, TRUE , SHOW_REG_NONE },        // ADDR_IZPG
								 {TEXT("($%04X) ")		,3, TRUE , SHOW_REG_NONE }         // ADDR_IABS
 };

////////////////////////////////////////////////////////////////////////////////////

static bool_t disasm_comment_address( uint8_t mode, uint16_t pc, uint8_t byte1, uint16_t word,
                                      const regsrec_t * regs, uint16_t * address )
{
    switch( mode )
    {
        case ADDR_ABS: *address = word; break;
        case ADDR_ABSX: *address = (uint16_t)(word + regs->x); break;
        case ADDR_ABSY: *address = (uint16_t)(word + regs->y); break;
        case ADDR_ZPG: *address = byte1; break;
        case ADDR_ZPGX: *address = (uint8_t)(byte1 + regs->x); break;
        case ADDR_ZPGY: *address = (uint8_t)(byte1 + regs->y); break;
        case ADDR_REL: *address = (uint16_t)(pc + 2 + (int8_t)byte1); break;
        case ADDR_INDX: return ram_ctrl_peek_16( (uint8_t)(byte1 + regs->x), address );
        case ADDR_ABSIINDX: return ram_ctrl_peek_16( (uint16_t)(word + regs->x), address );
        case ADDR_IABS: return ram_ctrl_peek_16( word, address );
        case ADDR_INDY:
            if( !ram_ctrl_peek_16( byte1, address ) ) return FALSE;
            *address = (uint16_t)(*address + regs->y);
            break;
        case ADDR_IZPG:
        {
            uint8_t lo, hi;
            if( !ram_ctrl_peek_8( byte1, &lo ) || !ram_ctrl_peek_8( (uint8_t)(byte1 + 1), &hi ) )
                return FALSE;
            *address = (uint16_t)(lo | ((uint16_t)hi << 8));
            break;
        }
        default: return FALSE;
    }

    return TRUE;
}

uint8_t disasm_instruction( dump_hdl_t dump_hdl, uint16_t curr_pc, uint8_t comment_mode )
{
    uint8_t opcode;
    if( !ram_ctrl_peek_8( curr_pc, &opcode ) )
    {
        snprintf( debug_temp_string, sizeof( debug_temp_string ), " $%04X: ?? ; memory unavailable", curr_pc );
        dump_hdl( debug_temp_string );
        return 1;
    }

    uint8_t addr_id = ADDR_IMPLIED;
    char str_opcode[5];
    INSTR_DECODE( opcode );

    uint8_t addr = addr_id;
    uint8_t bytes = addressmode[addr].bytes;
    uint8_t byte1 = 0, byte2 = 0;
    bool_t have_byte1 = bytes < 2 || ram_ctrl_peek_8( (uint16_t)(curr_pc + 1), &byte1 );
    bool_t have_byte2 = bytes < 3 || ram_ctrl_peek_8( (uint16_t)(curr_pc + 2), &byte2 );
    if( !have_byte1 || !have_byte2 )
    {
        char first[3] = "??", second[4] = "";
        if( have_byte1 ) snprintf( first, sizeof( first ), "%02X", byte1 );
        if( bytes == 3 )
        {
            if( have_byte2 ) snprintf( second, sizeof( second ), " %02X", byte2 );
            else strcpy( second, " ??" );
        }
        snprintf( debug_temp_string, sizeof( debug_temp_string ), " $%04X: %02X %s%s  %s ; operand unavailable",
                  curr_pc, opcode, first, second, str_opcode );
        dump_hdl( debug_temp_string );
        return bytes;
    }

    char addr_str[20];
    char asm_code[20];
    char comment_str[80] = "";
    char reg_str[80];
    uint16_t word = (uint16_t)(byte1 | ((uint16_t)byte2 << 8));
    uint16_t comment_addr;
    regsrec_t regs;
    cpu_get_regs( &regs );

    if( addressmode[addr].add_comment &&
        disasm_comment_address( addr, curr_pc, byte1, word, &regs, &comment_addr ) )
    {
        strcpy( reg_str, "" );
        sprintf( comment_str, "%s <- 0x%04X", str_opcode, comment_addr );
        
        uint8_t show_reg = addressmode[addr].show_reg;
        
        if( show_reg == SHOW_REG_NONE )
        {
            if( !strcmp( str_opcode, "LDA" ) || !strcmp( str_opcode, "STA" ) ) show_reg = SHOW_REG_ACC;
            if( !strcmp( str_opcode, "AND" ) || !strcmp( str_opcode, "ORA" ) || !strcmp( str_opcode, "CMP" ) || !strcmp( str_opcode, "SUB" ) ) show_reg = SHOW_REG_ACC;
            if( !strcmp( str_opcode, "SBC" ) || !strcmp( str_opcode, "EOR" ) || !strcmp( str_opcode, "ADC" ) || !strcmp( str_opcode, "TAX" ) ) show_reg = SHOW_REG_ACC;

            if( !strcmp( str_opcode, "LDX" ) || !strcmp( str_opcode, "STX" ) || !strcmp( str_opcode, "INX" ) ||
                !strcmp( str_opcode, "DEX" ) || !strcmp( str_opcode, "TXA" ) ) show_reg = SHOW_REG_X;
            
            if( !strcmp( str_opcode, "LDY" ) || !strcmp( str_opcode, "STY" ) || !strcmp( str_opcode, "INY" ) || !strcmp( str_opcode, "DEY" ) ) show_reg = SHOW_REG_Y;
        }

        if( show_reg == SHOW_REG_ACC ) sprintf( reg_str, " (ACC = 0x%02x)", regs.a );
        else if( show_reg == SHOW_REG_X ) sprintf( reg_str, " (REG.X = 0x%02x)", regs.x );
        else if( show_reg == SHOW_REG_Y ) sprintf( reg_str, " (REG.Y = 0x%02x)", regs.y );

        if( ( !strcmp( str_opcode, "LDA" ) || !strcmp( str_opcode, "STA" ) ||
              !strcmp( str_opcode, "AND" ) || !strcmp( str_opcode, "ORA" ) || !strcmp( str_opcode, "CMP" ) || !strcmp( str_opcode, "SUB" ) ||
              !strcmp( str_opcode, "SBC" ) || !strcmp( str_opcode, "EOR" ) || !strcmp( str_opcode, "ADC" ) )
            && ( show_reg != SHOW_REG_NONE ) )
        {
            char reg_str2[80];
            sprintf( reg_str2, " (ACC = 0x%02x)", regs.a );
            strcat( reg_str, reg_str2 );
        }

        
        if( strlen( reg_str ) > 2 ) strcat( comment_str, reg_str );
    }
    else if( addressmode[addr].add_comment )
    {
        snprintf( comment_str, sizeof( comment_str ), "%s <- unavailable", str_opcode );
    }

	switch( bytes )
	{
		case 1:
			sprintf( asm_code, "$%04X: %02X      ", curr_pc, opcode );
			snprintf( addr_str, sizeof( addr_str ), "%s", addressmode[addr].format );
			break;

		case 2:
			sprintf( asm_code, "$%04X: %02X %02X   ", curr_pc, opcode, byte1 );

			if( addr == ADDR_REL )
			{
				uint16_t target_addr = (uint16_t)(curr_pc + bytes + (int8_t)byte1);
				sprintf( addr_str, addressmode[addr].format, target_addr );
			}
			else
			{
				sprintf( addr_str, addressmode[addr].format, byte1 );
			}
			break;

		case 3:
			sprintf( asm_code, "$%04X: %02X %02X %02X", curr_pc, opcode, byte1, byte2 );

			sprintf( addr_str, addressmode[addr].format, word );
			break;
	}
    
    if( comment_mode == DISASM_NONE )
    {
    	sprintf( debug_temp_string, " %s %s %s", asm_code, str_opcode, addr_str );
    }
    else if( comment_mode == DISASM_COMMENT )
    {
    	sprintf( debug_temp_string, " %s %s %s ; %s", asm_code, str_opcode, addr_str, comment_str );
    }
    else if( comment_mode == DISASM_REGISTERS )
    {
        char regs_str[ 60 ];
        sprintf( regs_str, "A=0x%02x X=0x%02x Y=0x%02x SP=0x%02x PS=0x%02x PC=0x%04x", regs.a, regs.x, regs.y, regs.sp, regs.ps, regs.pc );
    	sprintf( debug_temp_string, " %s %s %s ; %s", asm_code, str_opcode, addr_str, regs_str );
    }

	dump_hdl( debug_temp_string );

	return bytes;
}

