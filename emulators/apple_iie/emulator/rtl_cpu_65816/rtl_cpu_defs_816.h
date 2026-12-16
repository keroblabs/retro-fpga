#ifndef rtl_cpu_defs_h_
#define rtl_cpu_defs_h_

#include "types.h"

typedef struct _regs
{
    union FLAGS {
        struct {
            bool_t             f_c : 1;
            bool_t             f_z : 1;
            bool_t             f_i : 1;
            bool_t             f_d : 1;
            bool_t             f_x : 1;
            bool_t             f_m : 1;
            bool_t             f_v : 1;
            bool_t             f_n : 1;
        };
        uint8_t            b;
    }   p;

    bool_t     e;
    bool_t     stopped;

    union REGS {
        uint8_t  b;
        uint16_t w;
    }   a, x, y, sp, dp;

    uint16_t   pc;
    uint8_t    pbr;
    uint8_t    dbr;

    uint8_t    irq;
    uint32_t   cycles;
    uint64_t   total_cycles;

} regs_t;

#endif
