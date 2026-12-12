# Shared source list, sourced by build.sh and tests/run_soc_tests.sh at repo root.
soc_sources=(verilog/apple_soc_top/lint.vlt verilog/apple_soc_top/apple_soc_top.v
    verilog/apple_mmu/mmu_addr.v verilog/apple_mmu/mmu_addr16.v
    verilog/apple_mmu/mmu_mem_map.v verilog/apple_mmu/mmu_mem_select.v
    verilog/apple_mmu/mmu_slot_ctrl.v verilog/apple_vga/apple_vga*.v
    verilog/apple_vga/video_addr_gen.v verilog/apple_vga/video_data.v
    verilog/softswitch/softswitch.v verilog/sdcard/*.v verilog/uart_block/*.v
    verilog/65C816/*.v verilog/p_memory/prom.v verilog/p_memory/pram.v
    verilog/cache/direct_mapped_cache.v verilog/sdram/mmu_addr_shuffle.v
    verilog/sdram/sdram_block.v verilog/sdram/sdram_mmu_bridge.v)
soc_includes=(-Iverilog/uart_block -Iverilog/65C816)
