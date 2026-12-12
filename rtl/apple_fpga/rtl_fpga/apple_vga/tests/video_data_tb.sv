`timescale 1ns/1ps
module video_data_tb #(
    parameter integer   CLOCK_HZ = 100_700_000
);
    localparam real     HALF_NS = 500_000_000.0 / CLOCK_HZ;
    reg                 clk = 1'b0,
                        reset_n = 1'b0,
                        flash_clk = 1'b0,
                        sw_hires = 1'b0,
                        sw_text = 1'b0,
                        sw_altchar = 1'b0,
                        fetch_req = 1'b0,
                        data_valid = 1'b0;
    reg [2:0]          char_line = 3'd0;
    reg [31:0]         data_in = 32'd0;
    wire [31:0]        data_out;
    wire                result_valid;
    reg [7:0]          reference_rom [0:4095];
    integer             rom_reads = 0,
                        completions = 0,
                        cases_checked = 0;

    always #(HALF_NS) clk = !clk;

    video_data #(
        .CHAR_ROM_FILE  ("apple_vga/charmap.hex")
    ) dut (
        .clk                    (clk),
        .reset_n                (reset_n),
        .flash_clk              (flash_clk),
        .SW_HIRES               (sw_hires),
        .SW_TEXT                (sw_text),
        .SW_ALTCHAR             (sw_altchar),
        .fetch_req              (fetch_req),
        .video_char_line        (char_line),
        .video_data_in          (data_in),
        .video_data_valid_in    (data_valid),
        .video_data_out         (data_out),
        .video_data_valid_out   (result_valid)
    );

    function automatic [31:0] rendered_word(input bit [31:0] raw_word,
                                             input bit alternate, input bit flash,
                                             input int row_number);
        bit [31:0] result;
        bit [7:0] character;
        int address, glyph_bank;
        for (int byte_number = 0; byte_number < 4; byte_number++) begin
            character = raw_word[byte_number * 8 +: 8];
            // Character classes, independent of the RTL bit expression.
            if (character >= 8'hC0) glyph_bank = 3;
            else if (character >= 8'h80) glyph_bank = 2;
            else if (character < 8'h40) glyph_bank = 0;
            else if (alternate) glyph_bank = 1;
            else glyph_bank = flash ? 2 : 0;
            address = (alternate ? 2048 : 0) + glyph_bank * 512 +
                      (int'(character) % 64) * 8 + row_number;
            result[byte_number * 8 +: 8] = reference_rom[address];
        end
        return result;
    endfunction

    always @(posedge clk) begin
        bit [31:0] previous_word;
        if (!reset_n) begin
            rom_reads = 0;
            completions = 0;
        end else begin
            previous_word = data_out;
            if (dut.char_rom_rden) rom_reads++;
            #0.002;
            if (result_valid) completions++;
            else if (data_out != previous_word)
                $fatal(1, "partial glyph word changed output before completion");
        end
    end

    task automatic check_word(input bit [31:0] raw_word, input bit text_mode,
                              input bit hires_mode, input bit alternate, input bit flash,
                              input int row_number, input int delay_cycles);
        bit [31:0] expected_word;
        int reads_before, completions_before, wait_cycles;
        expected_word = (text_mode && !hires_mode) ?
                        rendered_word(raw_word, alternate, flash, row_number) : raw_word;
        @(negedge clk);
        reads_before = rom_reads;
        completions_before = completions;
        fetch_req = 1;
        sw_text = text_mode;
        sw_hires = hires_mode;
        sw_altchar = alternate;
        flash_clk = flash;
        char_line = 3'(row_number);
        data_in = raw_word;
        data_valid = delay_cycles == 0;
        @(negedge clk);
        data_valid = 0;
        sw_text = !text_mode;
        sw_hires = !hires_mode;
        sw_altchar = !alternate;
        flash_clk = !flash;
        char_line = ~3'(row_number);
        if (delay_cycles != 0) begin
            repeat (delay_cycles - 1) @(negedge clk);
            data_valid = 1;
            @(negedge clk);
            data_valid = 0;
        end
        data_in = ~raw_word;
        wait_cycles = 0;
        while (!result_valid && wait_cycles < 12) begin
            @(negedge clk);
            wait_cycles++;
        end
        if (!result_valid || data_out != expected_word)
            $fatal(1, "text/bypass mismatch raw=%08h row=%0d alternate=%0d flash=%0d got=%08h expected=%08h",
                raw_word, row_number, alternate, flash, data_out, expected_word);
        if (rom_reads - reads_before != ((text_mode && !hires_mode) ? 4 : 0))
            $fatal(1, "conversion did not issue exactly four ROM reads or bypass issued a ROM read");
        data_valid = 1;
        repeat (4) begin
            @(negedge clk);
            if (result_valid || data_out != expected_word)
                $fatal(1, "held request or repeated memory valid duplicated/changed completion");
        end
        if (completions - completions_before != 1)
            $fatal(1, "request did not complete exactly once");
        data_valid = 0;
        fetch_req = 0;
        @(negedge clk);
        cases_checked++;
    endtask

    initial begin
        int reads_before;
        bit [31:0] raw_word;
        $readmemh("apple_vga/charmap.hex", reference_rom);
        repeat (4) @(negedge clk);
        reset_n = 1;
        data_valid = 1;
        repeat (3) @(negedge clk);
        if (result_valid || completions != 0 || rom_reads != 0)
            $fatal(1, "unsolicited memory response was accepted");
        data_valid = 0;
        for (int alternate = 0; alternate < 2; alternate++) begin
            for (int flash = 0; flash < 2; flash++) begin
                for (int row_number = 0; row_number < 8; row_number++) begin
                    for (int character = 0; character < 256; character++) begin
                        raw_word = {8'(character + 192), 8'(character + 128),
                                    8'(character + 64), 8'(character)};
                        check_word(raw_word, 1, 0, 1'(alternate), 1'(flash), row_number, character % 4);
                    end
                end
            end
        end
        for (int mode = 0; mode < 4; mode++) begin
            if (mode == 2) continue;
            for (int sample = 0; sample < 64; sample++)
                check_word(32'hc30951a7 ^ (32'(sample) * 32'h10204081),
                    1'(mode / 2), 1'(mode % 2), 0, 0, sample % 8, sample % 4);
        end
        for (int interrupted_read = 1; interrupted_read <= 4; interrupted_read++) begin
            @(negedge clk);
            reads_before = rom_reads;
            fetch_req = 1;
            sw_text = 1;
            sw_hires = 0;
            data_in = 32'hc3814101;
            data_valid = 1;
            wait (rom_reads - reads_before == interrupted_read);
            @(negedge clk);
            reset_n = 0;
            fetch_req = 0;
            data_valid = 0;
            repeat (3) @(negedge clk);
            if (result_valid || data_out != 0) $fatal(1, "reset did not cancel text conversion");
            reset_n = 1;
            check_word(32'hc3814101, 1, 0, 0, 0, interrupted_read, 0);
        end
        $display("PASS video_data %0d Hz: %0d requests, all character codes/rows/alternate/flash states, ordered synchronous ROM reads, three bypass modes, first-edge/delayed data, captured controls, held requests, unsolicited data and reset in each ROM read",
            CLOCK_HZ, cases_checked);
        $finish;
    end

    initial begin
        #10_000_000;
        $fatal(1, "video_data unit test timeout");
    end
endmodule
