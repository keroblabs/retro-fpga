#include "rtl_model_cpu.h"
#include "pipe.h"

////////////////////////////////////////////////////////////////////////////////////
// create the cpu behaviour
////////////////////////////////////////////////////////////////////////////////////

enum
{
    CPU_STATE_PHASE_0,
    CPU_STATE_PHASE_1,
    CPU_STATE_WAIT_DONE
};

////////////////////////////////////////////////////////////////////////////////////

static uint8_t state;
static pipe_data_t cpu_req_pipe;
static pipe_data_t cpu_resp_pipe;
static cpu_bus_t *pending_bus;

////////////////////////////////////////////////////////////////////////////////////

static void cpu_idle_bus(rtl_data_t *rtl_data)
{
    rtl_data->p_model->cpu_addr = 0;
    rtl_data->p_model->cpu_wdata = 0;
    rtl_data->p_model->cpu_rw = TRUE;
    rtl_data->p_model->cpu_m1 = FALSE;
    //rtl_data->p_model->cpu_sdram_n = FALSE;
}

static void cpu_access_fsm(rtl_data_t * rtl_data)
{
    // cpu_clk runs during SDRAM initialization, while the MMU CPU phase is
    // disabled. Leave requests queued until the wrapper enables CPU traffic.
    if (!rtl_data->p_model->reset_n || !rtl_data->p_model->cpu_ready)
    {
        cpu_idle_bus(rtl_data);
        return;
    }

    switch (state)
    {
        case CPU_STATE_PHASE_0:
            if (rtl_data->p_model->cpu_clk == 0)
            {
                // Present every input in the video half-cycle, before the MMU
                // captures the next rising CPU phase. No fixed delay is needed.
                pending_bus = (cpu_bus_t *)pipe_read(&cpu_req_pipe, NULL);
                if (pending_bus != NULL)
                {
                    rtl_data->p_model->cpu_addr = pending_bus->addr;
                    rtl_data->p_model->cpu_wdata = pending_bus->data;
                    rtl_data->p_model->cpu_rw = pending_bus->rw;
                    rtl_data->p_model->cpu_m1 = pending_bus->m1;
                }
                else cpu_idle_bus(rtl_data);
                state = CPU_STATE_PHASE_1;
            }
            break;

        case CPU_STATE_PHASE_1:
            if (rtl_data->p_model->cpu_clk == 1)
                state = CPU_STATE_WAIT_DONE;
            break;

        case CPU_STATE_WAIT_DONE:
            // Cache hits, misses and refresh waits have different latencies.
            // The wrapper supplies completion for writes as well as reads.
            if (rtl_data->p_model->cpu_done)
            {
                if (pending_bus != NULL)
                {
                    if (pending_bus->rw)
                    {
                        if (!rtl_data->p_model->cpu_rdata_valid) break;
                        pending_bus->data = rtl_data->p_model->cpu_rdata;
                    }
                    pipe_write(&cpu_resp_pipe, (uint8_t *)pending_bus, sizeof(cpu_bus_t));
                    pending_bus = NULL;
                    if (rtl_data->print_enabled) printf(" CPU request completed\n");
                }
                cpu_idle_bus(rtl_data);
                state = CPU_STATE_PHASE_0;
            }
            break;
    }
}

void cpu_bus_process(void * p_data)
{
    cpu_access_fsm((rtl_data_t *)p_data);
}

void cpu_bus_init(rtl_data_t * rtl_data)
{
    pipe_init(&cpu_req_pipe, "cpu_req_pipe", sizeof(cpu_bus_t));
    pipe_init(&cpu_resp_pipe, "cpu_resp_pipe", sizeof(cpu_bus_t));

    pending_bus = NULL;
    cpu_bus_reset(rtl_data);
}

void cpu_bus_reset(rtl_data_t *rtl_data)
{
    cpu_bus_destroy(rtl_data);
    state = CPU_STATE_PHASE_0;
    cpu_idle_bus(rtl_data);
}

void cpu_bus_request(rtl_data_t * rtl_data, cpu_bus_t * bus_req)
{
    (void)rtl_data;
    // Callers may reuse a stack request immediately after enqueueing it.
    pipe_send_buffer(&cpu_req_pipe, (uint8_t *)bus_req, sizeof(cpu_bus_t));
}

bool_t cpu_bus_request_done(rtl_data_t * rtl_data)
{
    (void)rtl_data;
    return !pipe_is_empty(&cpu_resp_pipe);
}

cpu_bus_t * cpu_bus_response(rtl_data_t * rtl_data)
{
    (void)rtl_data;
    uint16_t size = 0;
    return (cpu_bus_t *)pipe_read(&cpu_resp_pipe, &size);
}

void cpu_bus_destroy(rtl_data_t * rtl_data)
{
    (void)rtl_data;
    // release any pending bus request
    if (pending_bus != NULL)
    {
        pipe_release_buffer((uint8_t *)pending_bus);
        pending_bus = NULL;
    }
    uint8_t *queued;
    while ((queued = pipe_read(&cpu_req_pipe, NULL)) != NULL) pipe_release_buffer(queued);
    while ((queued = pipe_read(&cpu_resp_pipe, NULL)) != NULL) pipe_release_buffer(queued);
}

