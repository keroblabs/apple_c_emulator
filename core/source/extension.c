//
//  extension.c
//  instruments_simulator
//
//  Created by Marcio Cherobim on 02/06/2017.
//  Copyright © 2017 Marcio Cherobim. All rights reserved.
//

#include "extension.h"
#include "video.h"

//////////////////////////////////////////////////////////////////////////////////////

//////////////////////////////////////////////////////////////////////////////////////

void graphics_button_show( const button_data_t * button, const char * caption, pixel_t colour0, pixel_t colour1 )
{
    size_t pitch;
    pixel_t * screen = emulator_framebuffer( &pitch );
    pixel_t * box = screen + button->posy * pitch + button->posx;
    for( size_t y = 0; y < button->height; y++ )
    {
        for( size_t x = 0; x < button->width; x++ ) box[y * pitch + x] = colour1;
    }

    size_t text_width = strlen( caption ) * 8;
    if( text_width < button->width && 8 < button->height )
    {
        pixel_t * text = box + (button->height - 8) / 2 * pitch + (button->width - text_width) / 2;
        for( size_t index = 0; caption[index] != '\0'; index++ )
        {
            for( uint8_t row = 0; row < 8; row++ )
            {
                uint8_t bits = video_glyph_row( (uint8_t)caption[index], row );
                for( uint8_t column = 0; column < 7; column++ )
                {
                    if( bits & (1u << column) ) text[row * pitch + index * 8 + column] = colour0;
                }
            }
        }
    }
}

void graphics_button_update( form_data_t * form )
{
    uint32_t counter;
    
    ( *form->curr_id ) = NULL;
    
    for( counter = 0; counter < 255; counter++ )
    {
        if( form->button_data[counter].id_button == NEG_U32 ) break;
        
        form->on_display( &form->button_data[counter] );
    }
}

void graphics_button_handler( form_data_t * form, uint16_t posx, uint16_t posy, uint16_t posz )
{
    uint32_t counter;
    bool_t clicked;
    void * prev_id;
    
    //( *form->state ) = FALSE;
    clicked = FALSE;
    
    for( counter = 0; counter < 255; counter++ )
    {
        if( form->button_data[counter].id_button == NEG_U32 ) break;
        
        if( ( posx >= form->button_data[counter].posx ) &&
           ( posx < ( form->button_data[counter].posx + form->button_data[counter].width ) ) &&
           ( posy >= form->button_data[counter].posy ) &&
           ( posy < ( form->button_data[counter].posy + form->button_data[counter].height ) ) )
        {
            if( ( posz > 0 ) && ( ( (*form->curr_id) == NULL ) ||
                                 ( (*form->curr_id)->id_button != form->button_data[counter].id_button ) ) )
            {
                *form->curr_id = &form->button_data[counter];
                form->on_down( *form->curr_id );
                form->on_display( *form->curr_id );
                clicked = TRUE;
            }
        }
        else if( ( *form->curr_id != NULL ) && ( clicked == FALSE ) )
        {
            form->on_up( *form->curr_id );
            form->on_click( *form->curr_id );
            prev_id = *form->curr_id;
            *form->curr_id = NULL;
            form->on_display( prev_id );
        }
    }
}

