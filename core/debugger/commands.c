#include "socket_library.h"
#include "system_timer.h"

#ifdef USE_MULTITHREAD
#include "t_threads.h"
#endif

#include "commands.h"

////////////////////////////////////////////////////////////////////

#define CONSOLE_STACK_SIZE              1024
#define SOCKET_LISTEN_TIME_INTERVAL     1024
#define CONSOLE_OUTPUT_SIZE             1024
#define CONSOLE_WRITE_TIMEOUT_MS        50

////////////////////////////////////////////////////////////////////

#ifdef USE_MULTITHREAD
static uint8_t console_stack[ CONSOLE_STACK_SIZE ];
static thread_data_t co_console;
#endif

static console_instance_t * instance_list;
static console_instance_t * debugger_instance;
static command_data_t * command_list;

////////////////////////////////////////////////////////////////////

void console_set_command_mode ( console_instance_t * p_instance )
{
	p_instance->command_mode = TRUE;
	console_command_printk( p_instance->socket_accepted, "\r\n%s> ", p_instance->cmd_curr_dir );
}

void console_select_debugger( console_instance_t * p_instance )
{
    debugger_instance = p_instance;
}

console_instance_t * console_get_debugger( void )
{
    return debugger_instance;
}

void console_execute_command( console_instance_t * p_instance )
{
	static char cmd_caption[128];
	char * cmd_param;
	command_data_t * p_command;

	if( p_instance->command_buffer[0] != 0 )
	{
		cmd_param = NULL;

		strcpy( cmd_caption, p_instance->command_buffer );
		cmd_param = strchr( cmd_caption, ' ' );
		if( cmd_param != NULL ) 
		{
			*cmd_param = 0;
			cmd_param++;
		}

		//CONSOLE_PRINTK( "\r\n" );
        // #define GET_FONT_SECTION(i)                         ( font_data_t * )system_List_Get_Item(FONT_SECTION_ID,i)
        
        p_command = command_list;
        while( p_command != NULL )
		{
			if( !strcmp( p_command->name, cmd_caption ) )
			{
				p_command->handler( p_instance, cmd_param );
			}
            
            p_command = p_command->p_next;
		}

		p_instance->command_pointer = 0;
		p_instance->command_buffer[0] = 0;
	}

	if( p_instance->command_mode == TRUE )
	{
		console_command_printk( p_instance->socket_accepted, "\r\n%s> ", p_instance->cmd_curr_dir );
	}
}

int console_echo_handler( console_instance_t * p_instance, char * input )
{
	int socket = p_instance->socket_accepted;

	if( input != NULL )
	{
		if( !strcmp( input, "on" ) )
		{
			p_instance->echo_mode = TRUE;
		}
		else if( !strcmp( input, "off" ) )
		{
			p_instance->echo_mode = FALSE;
		}
	}

	console_command_printk( socket, "Echo %s\r\n", p_instance->echo_mode ? "ON" : "OFF" );

	return 0;
}

void console_list_command( console_instance_t * p_instance )
{
	//char * cmd_param;
	command_data_t * p_command;

    p_command = command_list;
    while( p_command != NULL )
	{
		console_command_printk( p_instance->socket_accepted, "%s\r\n", p_command->name );
        p_command = p_command->p_next;
	}
}

void console_local_process( console_instance_t * p_instance )
{
	uint8_t rx_byte;

#ifdef USE_MULTITHREAD
    while( 1 )
    {
        thread_wait( device_is_rx_pending(dev_tty) > 0 );
#else
    if( socket_read_data(p_instance->socket_accepted, NULL, 0 ) > 0 )
    {
#endif
        // receive data
        
		while( !p_instance->write_failed && socket_read_data( p_instance->socket_accepted, (uint8_t *)&rx_byte, 1 ) > 0 )
		{
			if( p_instance->command_mode == FALSE )
			{
				if( rx_byte == 0x1B )
				{
					//p_instance->command_mode = TRUE;
					//console_command_printk( p_instance->dev_console_tty, "\r\n\r\n%s> ", p_instance->cmd_curr_dir );
					console_set_command_mode( p_instance );
				}
                
				p_instance->carriage_returned = FALSE;
            }
            else
            {
                if( ( rx_byte == 13 ) || ( rx_byte == 10 ) )
                {
					if( p_instance->carriage_returned == FALSE )
					{
						if( console_command_printk( p_instance->socket_accepted, "\r\n" ) < 0 ) return;
						if( p_instance->command_overflow )
						{
							p_instance->command_pointer = 0;
							p_instance->command_overflow = FALSE;
						}
						p_instance->command_buffer[p_instance->command_pointer] = 0;
						console_execute_command( p_instance );
						p_instance->carriage_returned = TRUE;
					}
					else
					{
						p_instance->carriage_returned = FALSE;
						if( p_instance->command_overflow ) continue;
					}
                }
                else
                {
					p_instance->carriage_returned = FALSE;

                    if( ( rx_byte == 127 ) || ( rx_byte == 8 ) )
                    {
                        if( p_instance->command_pointer )
                        {
                            p_instance->command_buffer[p_instance->command_pointer] = 0;
                            p_instance->command_pointer--;
                            rx_byte = 8;
                        }
                    }
                    else if( p_instance->command_pointer < sizeof( p_instance->command_buffer ) - 1 )
                    {
                        p_instance->command_buffer[p_instance->command_pointer++] = rx_byte;
                    }
                    else
                    {
                        p_instance->command_overflow = TRUE;
                        console_command_printk( p_instance->socket_accepted, "\r\nCommand too long; discarded\r\n" );
                        continue;
                    }
                    
					if( ( p_instance->command_mode == TRUE ) && ( p_instance->echo_mode == TRUE ) )
					{
						console_command_printk( p_instance->socket_accepted, "%c", rx_byte );
					}
                }
            }
        }
    }
}

static int format_output( char * output, const char * fmt, va_list args )
{
    int length = vsnprintf( output, CONSOLE_OUTPUT_SIZE, fmt, args );
    if( length < 0 )
    {
        fputs( "Could not format debugger output\n", stderr );
        return length;
    }
    if( length >= CONSOLE_OUTPUT_SIZE )
    {
        fputs( "Debugger output truncated\n", stderr );
        return CONSOLE_OUTPUT_SIZE - 1;
    }
    return length;
}

static int console_write( console_instance_t * p_instance, const char * output, int length )
{
    if( p_instance->write_failed ) return -1;

    int sent = socket_write_all( p_instance->socket_accepted, (const uint8_t *)output,
                                 (uint32_t)length, CONSOLE_WRITE_TIMEOUT_MS );
    if( sent < 0 )
    {
        perror( "Writing debugger output; disconnecting client" );
        p_instance->write_failed = TRUE;
        p_instance->to_terminate = TRUE;
    }
    return sent;
}

static int console_broadcast( const char * output, int length, bool_t only_outside_command_mode )
{
    if( length < 0 ) return length;

    int result = length;
    for( console_instance_t * p = instance_list; p != NULL; p = p->p_next )
    {
        if( p->telnet_port == 0 && (!only_outside_command_mode || !p->command_mode) &&
            console_write( p, output, length ) < 0 )
        {
            result = -1;
        }
    }
    return result;
}

int console_command_printk( int socket, const char *fmt, ... )
{
	char output[CONSOLE_OUTPUT_SIZE];
	va_list args;	
	int printed_len;
    
	/* Emit the output into the temporary buffer */ 
	va_start(args, fmt);	
	printed_len = format_output( output, fmt, args );
	va_end(args);	

    if( printed_len < 0 ) return printed_len;
    for( console_instance_t * p = instance_list; p != NULL; p = p->p_next )
    {
        if( p->telnet_port == 0 && p->socket_accepted == socket )
            return console_write( p, output, printed_len );
    }
    fputs( "Cannot write debugger output to an unattached connection\n", stderr );
    return -1;
}

int console_printk( const char *fmt, ... )
{
	char output[CONSOLE_OUTPUT_SIZE];
	va_list args;	
	int printed_len;
    
	/* Emit the output into the temporary buffer */ 
	va_start(args, fmt);	
	printed_len = format_output( output, fmt, args );
	va_end(args);	

	return console_broadcast( output, printed_len, FALSE );
}

int console_flaged_printk( const char *fmt, ... )
{
	char output[CONSOLE_OUTPUT_SIZE];
	va_list args;	
	int printed_len;

	/* Emit the output into the temporary buffer */ 
	va_start(args, fmt);	
	printed_len = format_output( output, fmt, args );
	va_end(args);	

	return console_broadcast( output, printed_len, TRUE );
}

void console_process( void )
{
	console_instance_t * p_instance = instance_list;

	while( p_instance != NULL )
	{
		if( p_instance->telnet_port != 0 )
		{
			console_accept_telnet( p_instance );
		}
		else
		{
			console_local_process( p_instance );
		}

		p_instance = p_instance->p_next;
	}
    
    // clear up
    p_instance = instance_list;
    while( p_instance != NULL )
    {
        if( p_instance->to_terminate == TRUE )
        {
            console_terminate_instance( p_instance );
            break;
        }

        p_instance = p_instance->p_next;
    }
}

console_instance_t * console_create_instance( void )
{
	console_instance_t * p_instance;

	p_instance = calloc( 1, sizeof( *p_instance ) );
	if( p_instance == NULL )
	{
		perror( "Allocating a debugger connection" );
		return NULL;
	}

	p_instance->command_mode = FALSE;
	p_instance->carriage_returned = FALSE;

	strcpy( p_instance->cmd_curr_dir, "/" );

	p_instance->command_pointer = 0;
    p_instance->command_buffer[0] = 0;

	return p_instance;
}

console_instance_t * console_accept_telnet( console_instance_t * p_instance )
{
	uint32_t socket_accept;
	console_instance_t * new_instance;
    
    if( !system_timer_deadline_reached( p_instance->listen_deadline_us ) ) return NULL;
    p_instance->listen_deadline_us = system_timer_deadline_after_ms( SOCKET_LISTEN_TIME_INTERVAL );

	socket_accept = socket_accept_port( p_instance->socket_listen );
	if( socket_accept != SOCKET_FAIL_LISTEN && socket_accept != SOCKET_NOT_READY )
	{
		new_instance = console_create_instance();
		if( new_instance == NULL )
		{
			socket_close_port( socket_accept );
			return NULL;
		}

		new_instance->socket_accepted = socket_accept;

		// by default telnet is echo OFF
		new_instance->echo_mode = FALSE;

		// by default telnet starts in command mode
		console_add_instance( new_instance );
		console_set_command_mode( new_instance );
		return new_instance;
	}

	return NULL;
}
    
void console_terminate_instance( console_instance_t * p_instance )
{
    console_instance_t * search_instance = instance_list;
    console_instance_t * prev_instance = NULL;
    
    while( search_instance != NULL )
    {
        if( search_instance == p_instance )
        {
            if( prev_instance != NULL ) prev_instance->p_next = p_instance->p_next;
            else instance_list = p_instance->p_next;
            
            if( debugger_instance == p_instance ) debugger_instance = NULL;
            socket_close_port( p_instance->socket_accepted );
            free( p_instance );
            break;
        }
        
        prev_instance = search_instance;
        search_instance = search_instance->p_next;
    }
}

console_instance_t * console_listen_telnet( uint16_t telnet_port )
{
	uint32_t socket_listen;
	console_instance_t * p_instance;

	socket_listen = socket_listen_local_port( telnet_port );
	if( socket_listen != SOCKET_FAIL_LISTEN )
	{
		p_instance = console_create_instance();
		if( p_instance == NULL )
		{
			socket_close_port( socket_listen );
			return NULL;
		}

		p_instance->socket_listen = socket_listen;
		p_instance->telnet_port = telnet_port;
        
        p_instance->listen_deadline_us = system_timer_deadline_after_ms( SOCKET_LISTEN_TIME_INTERVAL );

		console_add_instance( p_instance );
		return p_instance;
	}

	return NULL;
}

void console_add_instance( console_instance_t * p_instance )
{
    p_instance->p_next = instance_list;
    instance_list = p_instance;
}

void console_add_command( command_data_t * p_command )
{
    p_command->p_next = command_list;
    command_list = p_command;
}

void console_init( void )
{
    instance_list = NULL;
    debugger_instance = NULL;
    command_list = NULL;
}
