"""Exercise the assembled RX program against 8N1 waveforms at PIO cycle resolution."""

import re
import sys
from pathlib import Path


class Receiver:
    def __init__(self, header):
        def define(name):
            return int(re.search(rf"^#define keyboard_rx_{name} (\d+)$", header, re.M)[1])

        instructions = header.split("keyboard_rx_program_instructions[] = {", 1)[1].split("};", 1)[0]
        self.program = [int(s, 16) for s in re.findall(r"^\s*(0x[0-9a-f]+),", instructions, re.M)]
        self.target = define("wrap_target")
        self.end = define("wrap")
        self.bit_ticks = define("TICKS_PER_BIT")

    def run(self, pin_at, cycles):
        # Model only the RP2040 PIO instructions used by this RX-only program.
        # Use the actual machine words, including delay fields and jump targets.
        pc = self.target
        tick = x = isr = 0
        words = []
        while tick < cycles:
            word = self.program[pc]
            op, delay, arg = word >> 13, (word >> 8) & 31, word & 255
            pin = pin_at(tick * 100)
            next_pc = self.target if pc == self.end else pc + 1
            if op == 0:  # JMP PIN or JMP X--
                cc = arg >> 5
                if cc == 6:
                    take = pin
                else:
                    assert cc == 2, "unsupported JMP condition"
                    take = x != 0
                    x = (x - 1) & 0xFFFFFFFF
                if take:
                    next_pc = arg & 31
            elif op == 1:  # WAIT polarity, PIN 0
                assert arg & 0x7F == 0x20, "unexpected WAIT pin source"
                if pin != arg >> 7:
                    tick += 1
                    continue
            elif op == 2:  # IN PINS, 1, right shift, no autopush
                assert arg == 1, "unexpected IN source or width"
                isr = (isr >> 1) | (pin << 31)
            elif op == 4:  # PUSH NOBLOCK
                assert arg == 0, "expected nonblocking PUSH"
                words.append(isr)
                isr = 0
            else:
                assert op == 7 and arg >> 5 == 1, "only SET X is allowed"
                x = arg & 31
            pc = next_pc
            tick += 1 + delay
        return [(word >> 23 & 0xFF, word >> 31) for word in words]


def frame(byte, stop=1):
    return [0, *((byte >> i) & 1 for i in range(8)), stop]


def wave(bits, start, bit_width):
    def sample(time):
        n = (time - start) // bit_width
        return bits[n] if 0 <= n < len(bits) else 1

    return sample


def check(receiver):
    # All data values, back-to-back, with multiple edge phases and +/-4%
    # transmitter bit-time error (time is in hundredths of a PIO tick).
    bit = receiver.bit_ticks * 100
    bits = [level for byte in range(256) for level in frame(byte)]
    for bit_width in (bit * 96 // 100, bit, bit * 104 // 100):
        for start in (200, 201, 249, 299):
            actual = receiver.run(wave(bits, start, bit_width), (start + len(bits) * bit_width) // 100 + 20)
            assert actual == [(byte, 1) for byte in range(256)], (bit_width, start)

    # At startup (or after a break) a held-low pin is not a continuous
    # stream of zero bytes. A low stop reports one error and then resyncs.
    held_low = wave([0] * 16 + [1, 1] + frame(0x41), 0, bit)
    assert receiver.run(held_low, (28 * bit) // 100 + 20) == [(0x41, 1)]
    bad_stop = wave(frame(0xA5, stop=0) + [0] * 16 + [1, 1] + frame(0x0D), bit, bit)
    assert receiver.run(bad_stop, (39 * bit) // 100 + 20) == [(0xA5, 0), (0x0D, 1)]

    good = wave(frame(0x5A), 3 * bit, bit)
    def glitch(t):
        return 0 if bit <= t < bit + bit // 3 else good(t)

    assert receiver.run(glitch, (13 * bit) // 100 + 20) == [(0x5A, 1)]


if __name__ == "__main__":
    if len(sys.argv) != 2:
        sys.exit("usage: check_keyboard_rx.py <generated keyboard_rx.pio.h>")
    check(Receiver(Path(sys.argv[1]).read_text(encoding="utf-8")))
    print("PIO keyboard RX: back-to-back 8N1, clock tolerance, framing recovery and false-start checks passed")