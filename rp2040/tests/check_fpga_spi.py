"""Check compiled SPI PIO timing and framing at PIO instruction-cycle resolution."""

import re
import sys
from pathlib import Path


class Transceiver:
    def __init__(self, header):
        def define(name):
            return int(re.search(rf"^#define fpga_spi_{name} (\d+)$", header, re.M)[1])

        instructions = header.split("fpga_spi_program_instructions[] = {", 1)[1].split("};", 1)[0]
        self.program = [int(s, 16) for s in re.findall(r"^\s*(0x[0-9a-f]+),", instructions, re.M)]
        self.pc = self.target = define("wrap_target")
        self.end = define("wrap")
        assert define("TICKS_PER_BIT") == 4
        self.osr = self.isr = self.x = self.mosi = 0
        self.trace = []
        self.samples = []
        self.tx = []
        self.rx = []

    def step(self, miso=0):
        word = self.program[self.pc]
        op, arg = word >> 13, word & 255
        side, delay = word >> 11 & 3, word >> 8 & 7
        cs, sck = side & 1, side >> 1
        next_pc = self.target if self.pc == self.end else self.pc + 1
        if op == 0:  # JMP X--
            assert arg >> 5 == 2
            if self.x:
                next_pc = arg & 31
            self.x = (self.x - 1) & 0xFFFFFFFF
        elif op == 2:  # IN PINS, 1, shift left, no autopush
            assert arg == 1
            self.isr = (self.isr << 1) | miso
            self.samples.append(len(self.trace))
        elif op == 3:  # OUT PINS, 1, shift left, no autopull
            assert arg == 1
            self.mosi = self.osr >> 31
            self.osr = (self.osr << 1) & 0xFFFFFFFF
        elif op == 4:
            if arg == 0xA0:  # PULL BLOCK
                if not self.tx:
                    self.trace.append((cs, sck, self.mosi))
                    return
                self.osr = self.tx.pop(0)
            else:  # PUSH BLOCK
                assert arg == 0x20
                self.rx.append(self.isr)
                self.isr = 0
        elif op == 5:  # NOP (MOV Y, Y)
            assert arg == 0x42
        else:  # SET X, count
            assert op == 7 and arg >> 5 == 1
            self.x = arg & 31
        self.trace.extend([(cs, sck, self.mosi)] * (1 + delay))
        self.pc = next_pc

    def check_frame(self, tx, rx):
        self.trace.clear()
        self.samples.clear()
        self.tx.append(tx << 19)  # Exactly the firmware's FIFO alignment.
        for _ in range(84):  # Bounded even if bad code never pushes or stalls.
            tick = len(self.trace)
            bit = (tick - 25) // 4
            self.step((rx >> (12 - bit)) & 1 if 0 <= bit < 13 else 0)
            if self.rx:
                break

        assert self.rx == [rx]
        self.rx.clear()
        assert self.samples == list(range(25, 77, 4))
        assert len(self.trace) == 84
        for tick, (cs, sck, mosi) in enumerate(self.trace):
            # Five deselected clocks from tick 2; 13+1 selected from tick 26.
            assert cs == int(tick < 22 or tick >= 82), (tick, cs)
            expected_high = (2 <= tick < 22 and (tick - 2) % 4 < 2) or (
                26 <= tick < 80 and (tick - 26) % 4 < 2
            )
            assert sck == expected_high, (tick, sck)
            expected_mosi = (tx >> (12 - (tick - 24) // 4)) & 1 if 24 <= tick < 76 else 0
            assert mosi == expected_mosi, (tick, mosi)

    def check_idle(self):
        self.trace.clear()
        for _ in range(16):
            self.step()
        assert not self.rx and self.trace == [(1, 0, 0)] * 16


if __name__ == "__main__":
    if len(sys.argv) != 2:
        sys.exit("usage: check_fpga_spi.py <generated fpga_spi.pio.h>")
    pio = Transceiver(Path(sys.argv[1]).read_text(encoding="utf-8"))
    pio.check_idle()
    for selector in range(32):
        for tx, rx in ((0x00, 0x1FFF), (0xFF, 0x0000), (0x5A, 0x0AA5), (0xA5, 0x155A)):
            pio.check_frame((selector << 8) | tx, rx)
        pio.check_idle()
    print("FPGA SPI PIO: idle, 2+2 tick SCK, 5+13+1 clocks, MOSI order, and low-phase MISO passed")