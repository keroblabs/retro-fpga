#include "sdl_main.h"
#include "timer.h"
#include "rtl_model.h"
#include "rtl_model_vga.h"
#include "rtl_model_cpu.h"

#include <SDL2/SDL.h>
#include "sdl_lib_export.h"
#include "sdl_main.h"
#include "sdl_window.h"
#include "sdl_input.h"

////////////////////////////////////////////////////////////////////////

////////////////////////////////////////////////////////////////////////

static uint32_t window_id;
static uint16_t *lcd_buffer = NULL;

////////////////////////////////////////////////////////////////////////

void vga_retrace(void * p_rtl, uint16_t * buffer)
{
    (void)p_rtl;
    (void)buffer;

    if (lcd_buffer != NULL)
    {
        memcpy(lcd_buffer, buffer, SDL_SCREEN_WIDTH * SDL_SCREEN_HEIGHT * sizeof(uint16_t));
    }
}

int main(void)
{
    timer_data_t timer_data;
    cpu_bus_t cpu_bus;

    timer_Init();

    timer_Start(&timer_data, 1000);
    //graphics_init();
    //graphics_init_auto_vsync();

	sdl_init();
    window_id = sdl_create_window("Apple FPGA", SDL_SCREEN_WIDTH, SDL_SCREEN_HEIGHT);
    lcd_buffer = (uint16_t *)sdl_get_buffer( window_id );

    void * p_rtl = rtl_init(FALSE);

    rtl_vga_bus_set_retrace_callback(vga_retrace);

    rtl_reset(p_rtl);

    cpu_bus.addr = 0x0400;
    cpu_bus.data = 0xB1;
    cpu_bus.rw   = FALSE;
    cpu_bus.m1   = FALSE;
    cpu_bus_request((rtl_data_t *)p_rtl, &cpu_bus);
    
    while (sdl_is_running())
    {
        sdl_event_loop();
        rtl_iterate(p_rtl);

        if (timer_Check(&timer_data))
        {
            timer_Reload(&timer_data);
            printf("Frame time: %d ms\n", rtl_vga_bus_get_frame_time());
        }
    }

	sdl_destroy_window( window_id );
    return 0;
}
