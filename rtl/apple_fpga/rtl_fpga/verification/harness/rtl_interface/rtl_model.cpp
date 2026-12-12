#include "rtl_model_sdram.h"
#include "rtl_model_cpu.h"
#include "rtl_model_vga.h"


////////////////////////////////////////////////////////////////////////////////////
// definitions of the block under test
////////////////////////////////////////////////////////////////////////////////////

static void reset_pre_block_input(rtl_data_t * rtl_data)
{
    rtl_data->p_model->SW_TEXT          = TRUE;
    rtl_data->p_model->SW_MIXED         = FALSE;
    rtl_data->p_model->SW_PAGE2         = FALSE;
    rtl_data->p_model->SW_HIRES         = FALSE;

    rtl_data->p_model->SW_ALTCHAR       = FALSE;
    rtl_data->p_model->SW_80COL         = FALSE;
    rtl_data->p_model->dhires_enable    = FALSE;

    rtl_data->p_model->color_enable     = FALSE;
    rtl_data->p_model->mem_instance     = 0;
    rtl_data->p_model->cpu_sdram_n       = FALSE; // Standalone client: every CPU slot targets SDRAM.
}

static void reset_post_block_input(rtl_data_t * rtl_data)
{

}

static void clock_tick(rtl_data_t * rtl_data)
{
    rtl_data->p_model->clk          = TRUE;
    rtl_data->p_model->eval();

    rtl_data->p_model->clk          = FALSE;
    rtl_data->p_model->eval();

    rtl_data->clock_counter++;
}

static void reset_internal(rtl_data_t * rtl_data)
{
    int i;
    rtl_data->p_model->reset_n      = FALSE;

    cpu_bus_reset(rtl_data);
    rtl_sdram_bus_process(rtl_data);
    reset_pre_block_input(rtl_data);

    for (i = 0; i < 40; i++)
    {
        clock_tick(rtl_data);
    }

    rtl_data->p_model->reset_n      = TRUE;

    reset_post_block_input(rtl_data);
}

void rtl_destroy(void * p_rtl)
{
    rtl_data_t * rtl_data = (rtl_data_t *)p_rtl;

    cpu_bus_destroy(rtl_data);
    rtl_sdram_bus_destroy();
    rtl_vga_bus_destroy();
    rtl_data->p_model->final();
    delete rtl_data->p_model;
    free(rtl_data);
}

void rtl_reset(void * p_rtl)
{
    rtl_data_t * rtl_data = (rtl_data_t *)p_rtl;

    reset_internal(rtl_data);

    rtl_data->clock_counter = 1000;
}

uint32_t rtl_iterate(void * p_rtl)
{
    rtl_data_t * rtl_data = (rtl_data_t *)p_rtl;

    if (rtl_data->print_enabled) printf("%05d", rtl_data->clock_counter);

    // call all block processes
    rtl_vga_bus_process(rtl_data);
    rtl_sdram_bus_process(rtl_data);
    cpu_bus_process(rtl_data);

    if (rtl_data->print_enabled) printf("\n");

    clock_tick(rtl_data);

    return rtl_data->clock_counter - 1;
}

void rtl_iterate_clocks(void * p_rtl, uint32_t clocks)
{
    uint32_t clock_count;
    uint32_t clock_wakeup = 0;

    do
    {
        clock_count = rtl_iterate(p_rtl);

        if (clock_wakeup == 0) clock_wakeup = clock_count + clocks;
    }
    while (clock_count < clock_wakeup);    
}

void * rtl_init(bool_t print_enabled)
{
    rtl_data_t * rtl_data = (rtl_data_t *)malloc(sizeof(rtl_data_t));
    if (rtl_data != NULL)
    {
        rtl_data->clock_counter = 0;
        rtl_data->p_model = new model_test_t;

        rtl_data->print_enabled = print_enabled;

        // init all block processes
        rtl_vga_bus_init(rtl_data, 0);
        rtl_sdram_bus_init(rtl_data, 0x1000000);
        cpu_bus_init(rtl_data);
    }

    return rtl_data;
}
