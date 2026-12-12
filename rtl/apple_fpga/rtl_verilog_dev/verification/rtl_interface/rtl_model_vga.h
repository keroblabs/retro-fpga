#ifndef model_apple_vga_memory_vga_internal_hpp
#define model_apple_vga_memory_vga_internal_hpp

////////////////////////////////////////////////////////////////////////////////////

#include "rtl_model.h"

#ifdef __cplusplus
extern "C" {
#endif

////////////////////////////////////////////////////////////////////////////////////

#define SDL_SCREEN_WIDTH		_USE_SCREEN_WIDTH
#define SDL_SCREEN_HEIGHT		_USE_SCREEN_HEIGHT

#define LCD_SCREEN_WIDTH		(SDL_SCREEN_WIDTH / PIXEL_X_SCALE)
#define LCD_SCREEN_HEIGHT		(SDL_SCREEN_HEIGHT / PIXEL_Y_SCALE)

#define PIXEL_X_SCALE		    2
#define PIXEL_Y_SCALE		    2

////////////////////////////////////////////////////////////////////////////////////

typedef void (*vga_retrace_hdl_t)(void * p_rtl, uint16_t * buffer);

////////////////////////////////////////////////////////////////////////////////////

// Call once after each master-clock rising-edge eval; vga_pixel_ce marks
// the settled RGB/sync/DE sample. Falling-edge calls are ignored.
void rtl_vga_bus_process(void * p_data);

void rtl_vga_bus_init(rtl_data_t * rtl_data, uint32_t create_size);

void rtl_vga_bus_destroy(void);

void rtl_vga_bus_set_retrace_callback(vga_retrace_hdl_t callback);

uint32_t rtl_vga_bus_get_frame_time(void);

////////////////////////////////////////////////////////////////////////////////////

#ifdef __cplusplus
}
#endif

#endif /* model_apple_vga_memory_vga_internal_hpp */
