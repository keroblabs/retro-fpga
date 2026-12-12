#-Wno-PINCONNECTEMPTY -Wno-UNUSEDSIGNAL -fno-dfg-pre-inline
export VERILATOR_ROOT="$HOME/Tools/verilator"
export PROJECT_DEFINES="-D_DEBUG_GPIO -DEXTERNAL_CPU -DVERILATOR_RUN -DEXTERNAL_MEMORY"
export PROJECT_INCLUDES="-I$VERILATOR_ROOT/include -I../cache -I../sdram -I../p_memory -I../apple_mmu -I../uart_block -I../sdcard -I../softswitch -I../apple_vga -I../65C816"
export PROJECT_PARAMETERS="-Wno-PINCONNECTEMPTY -Wno-UNUSEDSIGNAL -Wno-UNUSEDPARAM"
$VERILATOR_ROOT/bin/verilator  --cc --build -Wall --pins-inout-enables $PROJECT_DEFINES $PROJECT_INCLUDES $PROJECT_PARAMETERS $1