Run the headless CPU bus regression from the repository root:

```sh
bash rtl/apple_fpga/rtl_verilog_dev/verification/tests/run_cpu_bus_tests.sh
```

The script selects only sources in `rtl/apple_fpga/rtl_fpga` and runs from that directory.
It builds the real `apple_vga_memory` RTL with the production C++ CPU, SDRAM
and VGA models and request pipes. It checks both supported master clocks and
CAS latencies 2/3, including a stack-based write queued immediately after
`rtl_reset`, queued request copies, MAIN/AUX byte lanes, instruction/data reads,
memory-region and SDRAM-bank separation, completion without repeated writes,
the rendered first two text glyphs, and reset cancellation/recovery.
Build artifacts are kept in a temporary directory and removed on exit.

`cpu_bus_request` copies its input, so callers can reuse their request object.
The driver waits for `cpu_ready`, sets up the bus while `cpu_clk` is low, and
keeps the transaction stable through `cpu_done`. Reads also require
`cpu_rdata_valid`. Each completed request produces one response:

```cpp
if (cpu_bus_request_done(rtl)) {
    cpu_bus_t *response = cpu_bus_response(rtl);
    // Inspect response->addr, response->data and response->rw here.
    pipe_release_buffer(reinterpret_cast<uint8_t *>(response));
}
```

Include `rtl_model_cpu.h` and `pipe.h` for these calls. `rtl_reset` cancels
queued/inflight requests and unread responses while preserving SDRAM contents.
