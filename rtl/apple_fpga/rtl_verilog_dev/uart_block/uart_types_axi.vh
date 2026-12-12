`include "rtl_types.vh"

parameter   ST_IDLE     = 2'd0,
            ST_FRAME    = 2'd1,
            ST_SHIFT    = 2'd2,
            ST_DONE     = 2'd3;

parameter   ST_BUS_IDLE  = 2'd0,
            ST_BUS_BUSY  = 2'd1,
            ST_BUS_READ  = 2'd2,
            ST_READ_DONE = 2'd3;

parameter   REG_CONTROL     = 2'd0,
            REG_BAUD_L      = 2'd1,
            REG_BAUD_H      = 2'd2,
            REG_DATA        = 2'd3;

typedef enum reg [1:0] {
    S_IDLE, 
    S_READ,
    S_WAIT_MEM, 
    S_MEM_RESP
} s_state_t;
