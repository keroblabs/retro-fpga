#-Wno-PINCONNECTEMPTY -Wno-UNUSEDSIGNAL -fno-dfg-pre-inline
export VERILATOR_ROOT="$HOME/Tools/verilator"
export PROJECT_DEFINES="-D_DEBUG_GPIO -DEXTERNAL_CPU -DVERILATOR_RUN -DEXTERNAL_MEMORY"
$VERILATOR_ROOT/bin/verilator  --cc --build -Wall --pins-inout-enables -Wno-UNUSEDPARAM $PROJECT_DEFINES -I$VERILATOR_ROOT/include -I../cache -I../sdram -I../p_memory $1