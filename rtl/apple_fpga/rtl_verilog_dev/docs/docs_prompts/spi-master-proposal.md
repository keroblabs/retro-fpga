we need a new RTL block to integrate the apple2_top.v - SPI master bus for SPI flash.
1) the block should integrate two SRAM blocks: 4K temporaly block and 16 bytes of temporary command and data.
2) the 16 bytes area is used for general data and flash command
2.1) byte 0-5: store the command and address if applicable.
2.1.1) command with address: 0x02, 0x20: byte 0 = command, byte 1-3 = address
2.1.2) command with address and size: 0x03: byte 0 = command, byte 1-3 = address, byte 4-5 = transfer size
2.1.3) command with status: 0x05: byte 0 = command, byte 1 = doesn't care but will have the returned byte stored in there.
2.1.4) command with no data: 0x04, 0x06, 0x60: byte 0: command
2.2) other bytes in the command/data SRAM are the general purpose use and does not affect the SPI block.
3) the SPI flash commands are the standard:
3.1) 0x02: program page. The host will issue a command + 24 bits address. The [11:8] bits will be used to set the starting point from the 4K internal SRAM. The flash chip select is asserted (=0), the command + 24 bits address is transfered from the command/data SRAM then each of the 256 bytes (fixed size) from the temporary block SRAM is transmitted. At the end, the chip select is deasserted.
3.2) 0x03: read data: the host will issue the command + 24 bits address + transfer size. The [11:9] bits will set the target address of the SRAM where the data will be stored. The flash chip select is asserted (=0), the command and 24 bits address is transmitted, then the number of bytes specified in the size is transfered (stored in the SRAM). Then chip-selected is deasserted (=1) at the end of the transfer. If the read overruns the SRAM space, the address wraps around and there will be no error generated - therefore the firmware needs to perform properly.
3.3) 0x04: write disable: The host issue the command. The flash chip select is asserted (=0) before the command and deasserted (=1) at the end.
3.4) 0x05: read status: The host issue the command + 1 byte. The flash chip select is asserted (=0) before the command and deasserted (=1) at the end of the transfer. The status register is stored in the byte 1 of the command/data SRAM.
3.5) 0x06: write enabled: same as the write disable
3.6) 0x20: sector erase:  erase the SPI flash from the address at bytes 1-3. The flash chip select is asserted (=0) before the command and deasserted (=1) at the end.
3.7) 0x60: chip erase: erase the chip.
4) register map:
4.1) $C0F0: data register 1: write the byte to the temporary block SRAM, or read the data from the memory
4.2) $C0F1: data regsiter 2: write the byte to the command/data SRAM or read the data from the memory
4.3) $C0F2: temporary SRAM address: set the current read/write temporary block SRAM address [11:4]. Bits [3:0] are set to zero. 
4.4) $C0F4: command/data SRAM address: set the current read/write command/data SRAM address, only bits [3:0], others are discarded
4.5) $C0F5: control register: write the index of the SPI flash chip select, can be from 0 to 3 (4 supported SPI flashes). Write to this register initiate the state machine to execute the command stored in the command/data SRAM.
4.6) $C0F6: status register, bit 7: set to 1 when a transfer is pending, 0 for idle. 
5) GPIO
5.1) m_spi_mosi
5.2) m_spi_miso
5.3) m_spi_sclk
5.4) m_spi_cs0
5.5) m_spi_cs1
5.6) m_spi_cs2
5.7) m_spi_cs3
6) information:
6.1) SRAM blocks: these blocks (16 bytes and 4K) to be portable depending on the FPGA vendor. For Verilator, use the same interface as bootrom.v, but adequate with the size of each of the blocks: 16 bytes takes 5 bits address, and 4K block takes 12 bits address, and they are read/write.
6.2) the RTL should be placed in ./rtl/spi_flash_master and the module should have this name. Place the SRAM blocks inside this folder so we have a self-contained IP block. Make a dood judgement for the module split to make it easier to review and modify if needed.
7) tasks:
7.1) create a comprehensive architecture document describing the block, how to implement the state machine, a detailed description of the command workflow and how the firmware should use this block. Store the document in ./docs/docs_design
7.1.1) ask for clarifications if needed.
7.2) review the document to make sure there are no gaps, it is consistent and can be integrated to apple2_top.v and any other block. THis IP block should be relatively portable.
7.3) implement the verilog as per item 6.2
7.4) review the implemented verilog against the architecture document. Fix any inconsistent with the document. Make sure the integration is consistent from the review point of view and minimise future verification from static review (we can't simulate at the moment by can be compiled with Verilator).
7.4.1) if any change is required after review, repeat the step 7.4 until the design is good.
7.5) write a document logging all the work performed in this task.
