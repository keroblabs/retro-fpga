#ifndef rtl_cpu_control_816_h_
#define rtl_cpu_control_816_h_

// Shared CPU run-control and interrupt state (also used by the board).
#define IRQ_STATE_NONE                  0
#define IRQ_STATE_PENDING               1
#define IRQ_STATE_SERVING               2

enum
{
    CPU_HALT_NONE,
    CPU_HALT_BREAK,
    CPU_HALT_STEP,
    CPU_HALT_SYNC,
    CPU_HALT_SWI,
    CPU_HALT_INVALID
};

#endif
