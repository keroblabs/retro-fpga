#include "rtl_model_vga.h"
#include "system_timer.h"

////////////////////////////////////////////////////////////////////////////////////
// create the vga behaviour
////////////////////////////////////////////////////////////////////////////////////

enum
{
    VGA_STATE_IDLE,
    VGA_STATE_READY,
    VGA_STATE_VERTICAL_SYNC,
    VGA_STATE_HORIZONTAL_SYNC,
    VGA_STATE_LINE_SCAN
};

////////////////////////////////////////////////////////////////////////////////////

static uint8_t state;

static uint16_t vga_posx;
static uint16_t vga_posy;
static uint16_t vga_buffer[SDL_SCREEN_WIDTH * SDL_SCREEN_HEIGHT];

static vga_retrace_hdl_t vga_retrace_callback = NULL;

static uint32_t frame_time;

////////////////////////////////////////////////////////////////////////////////////

static void vga_retain_pixel(rtl_data_t * rtl_data)
{
    if (vga_posx < LCD_SCREEN_WIDTH && vga_posy < LCD_SCREEN_HEIGHT)
    {
        const uint32_t offset = (vga_posy * 2) * SDL_SCREEN_WIDTH + (vga_posx * 2);

        uint16_t pixel_out =    ((uint16_t)(rtl_data->p_model->vga_r) << 12) |
                                ((uint16_t)(rtl_data->p_model->vga_g) << 7) | 
                                ((uint16_t)(rtl_data->p_model->vga_b) << 1);


        vga_buffer[offset] =   pixel_out;
        vga_buffer[offset + 1] = pixel_out;
        vga_buffer[offset + SDL_SCREEN_WIDTH] = pixel_out;
        vga_buffer[offset + SDL_SCREEN_WIDTH + 1] = pixel_out;

        vga_posx++;
    }
}

static void vga_access_fsm(rtl_data_t * rtl_data)
{
    switch (state)
    {
        case VGA_STATE_IDLE:
            if (rtl_data->p_model->vga_vsync_n == 1)
            {
                state = VGA_STATE_READY;
            }
            break;

        case VGA_STATE_READY:
            if (rtl_data->p_model->vga_vsync_n == 0)
            {
                state = VGA_STATE_VERTICAL_SYNC;
            }
            break;

        case VGA_STATE_VERTICAL_SYNC:
            if (rtl_data->p_model->vga_vsync_n == 1)
            {
                if (vga_retrace_callback != NULL)
                {
                    vga_retrace_callback(rtl_data, vga_buffer);
                }

                state = VGA_STATE_HORIZONTAL_SYNC;
                vga_posx = 0;
                vga_posy = 0;
                frame_time = system_timer_get_ms();
            }
            break;

        case VGA_STATE_HORIZONTAL_SYNC:
            if ((rtl_data->p_model->vga_hsync_n == 1) && (rtl_data->p_model->vga_de == 1))
            {
                state = VGA_STATE_LINE_SCAN;
                vga_retain_pixel(rtl_data);
            }
            else if (rtl_data->p_model->vga_vsync_n == 0)
            {
                state = VGA_STATE_VERTICAL_SYNC;
                frame_time = system_timer_get_ms() - frame_time;
            }
            break;

        case VGA_STATE_LINE_SCAN:
            if (rtl_data->p_model->vga_de == 0)
            {
                state = VGA_STATE_HORIZONTAL_SYNC;
                vga_posx = 0;
                vga_posy++;
            }
            else
            {
                vga_retain_pixel(rtl_data);
            }
            break;
    }
}

void rtl_vga_bus_process(void * p_data)
{
    rtl_data_t * rtl_data = (rtl_data_t *)p_data;

    if (rtl_data->p_model->vga_pixel_ce)
    {
        vga_access_fsm(rtl_data);
    }
}

void rtl_vga_bus_init(rtl_data_t * rtl_data, uint32_t create_size)
{
    (void)rtl_data;
    (void)create_size;
    state = VGA_STATE_IDLE;
    vga_posx = 0;
    vga_posy = 0;
    memset(vga_buffer, 0x00, sizeof(vga_buffer));
}

void rtl_vga_bus_destroy(void)
{
}

void rtl_vga_bus_set_retrace_callback(vga_retrace_hdl_t callback)
{
    vga_retrace_callback = callback;
}

uint32_t rtl_vga_bus_get_frame_time(void)
{
    return frame_time;
}

