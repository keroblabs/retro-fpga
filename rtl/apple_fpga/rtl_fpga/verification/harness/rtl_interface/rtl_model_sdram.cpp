#include "rtl_model_sdram.h"
#include <cassert>

// Functional pin model for sdram_block: BL=1, CAS 2/3, single byte writes.
// rtl_iterate calls this before the next rising edge, so the registered SDRAM
// command is sampled here one controller cycle after its launch.
static uint32_t *ram_memory = NULL;
static uint32_t memory_size;
static uint16_t active_row[4];
static bool_t bank_open[4];
static uint8_t cas_latency;
static uint8_t read_wait;
static uint32_t read_word;

static void sdram_bus_reset(rtl_data_t *rtl_data)
{
    memset(active_row, 0, sizeof(active_row));
    memset(bank_open, 0, sizeof(bank_open));
    cas_latency = 2;
    read_wait = 0;
    read_word = 0;
    rtl_data->p_model->SD_data = 0;
}

void rtl_sdram_bus_process(void *p_data)
{
    auto *rtl_data = (rtl_data_t *)p_data;
    auto *model = rtl_data->p_model;
    if (!model->reset_n)
    {
        sdram_bus_reset(rtl_data);
        return;
    }
    if (ram_memory == NULL || !model->SD_cke) return;

    // Publish one word after the programmed CAS latency. Retain it through
    // the controller's following capture edge; never advance to a second beat.
    if (read_wait != 0 && --read_wait == 0) model->SD_data = read_word;
    if (model->SD_cs) return;

    const uint8_t command = (model->SD_ras << 2) | (model->SD_cas << 1) | model->SD_we;
    const uint8_t bank = model->SD_ba;
    switch (command)
    {
        case 3: // ACTIVE
            active_row[bank] = model->SD_addr & 0x7ff;
            bank_open[bank] = TRUE;
            break;

        case 4: // WRITE: data and DQM are sampled with the command, without CAS delay.
        case 5: // READ
        {
            assert(bank_open[bank]);
            // Reconstruct the controller's packed 16 MiB client word index:
            // bank=byte[23:22], row=byte[21:11], column=byte[10:2].
            const uint32_t address = (uint32_t(bank) << 20) |
                (uint32_t(active_row[bank]) << 9) | (model->SD_addr & 0x1ff);
            if (address >= memory_size)
            {
                fprintf(stderr, "SDRAM model address 0x%06x exceeds allocated memory\n", address << 2);
                abort();
            }
            if (command == 5)
            {
                read_word = ram_memory[address];
                read_wait = cas_latency;
            }
            else
            {
                const uint32_t write_data = model->SD_data__out;
                for (unsigned lane = 0; lane < 4; ++lane)
                {
                    if (!(model->SD_dqm & (1u << lane)))
                    {
                        const uint32_t mask = 0xffu << (lane * 8);
                        ram_memory[address] = (ram_memory[address] & ~mask) | (write_data & mask);
                    }
                }
            }
            if (rtl_data->print_enabled)
                printf(" SDRAM %s 0x%06x = 0x%08x", command == 5 ? "RD" : "WR",
                       address << 2, ram_memory[address]);
            break;
        }

        case 2: // PRECHARGE (A10 selects all banks)
            if (model->SD_addr & 0x400) memset(bank_open, 0, sizeof(bank_open));
            else bank_open[bank] = FALSE;
            break;

        case 0: // LOAD MODE REGISTER
            assert((model->SD_addr & 7) == 0); // Controller uses burst length 1.
            cas_latency = (model->SD_addr >> 4) & 7;
            assert(cas_latency == 2 || cas_latency == 3);
            break;

        default: // NOP, refresh and burst terminate do not change stored data.
            break;
    }
    // SD_data__en is a Verilator output describing FPGA drive, not a RAM input.
}

void rtl_sdram_bus_init(rtl_data_t *rtl_data, uint32_t create_size)
{
    memory_size = create_size >> 2;
    ram_memory = (uint32_t *)malloc(memory_size * sizeof(uint32_t));
    if (ram_memory != NULL)
    {
        memset(ram_memory, 0xA0, memory_size * sizeof(uint32_t));

        //ram_memory[0x800 >> 2] = 0xB200B100; // MAIN: '1', '2'
        //ram_memory[0x804 >> 2] = 0xB400B300; // MAIN: '3', '4'
    }
    sdram_bus_reset(rtl_data);
}

void rtl_sdram_bus_destroy(void)
{
    free(ram_memory);
    ram_memory = NULL;
    memory_size = 0;
}
