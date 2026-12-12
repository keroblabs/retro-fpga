module direct_mapped_cache #(
    parameter integer ADDR_WIDTH = 24,
    parameter integer INDEX_BITS = 8,
    parameter integer PARALLEL_READS = 0
) (
    input wire clk,
    input wire reset_n,
    input wire [ADDR_WIDTH-1:0] cpu_addr,
    input wire                  cpu_rd,
    input wire                  cpu_wr,
    input wire                  cpu_invalidate,
    input wire [7:0]            cpu_wdata,
    output reg [31:0]           cpu_rdata,
    output wire                 cpu_req_ready,
    output reg                  cpu_done,
    output reg                  cpu_overflow,
    output reg                  cpu_hit,

    output wire [ADDR_WIDTH-1:0] mem_addr,
    output wire                 mem_rd,
    output wire                 mem_wr,
    output wire [7:0]           mem_wdata,
    input wire [31:0]           mem_rdata,
    input wire                  mem_req_ready,
    input wire                  mem_done,
    input wire                  mem_rdata_valid,
    output wire                 mem_abort,
    input wire                  mem_abort_ack,
    input wire                  mem_abort_late
);
    localparam integer TAG_BITS = ADDR_WIDTH - INDEX_BITS - 2;
    localparam integer LINE_COUNT = 2 ** INDEX_BITS;
    localparam integer ENTRY_WIDTH = 32 + TAG_BITS;
    localparam [2:0] ST_IDLE = 3'd0, ST_LOOKUP = 3'd1,
                     ST_ISSUE = 3'd2, ST_WAIT_MEM = 3'd3,
                     ST_RESPOND = 3'd4, ST_WAIT_ABORT = 3'd5,
                     ST_WAIT_DRAIN = 3'd6;

    reg [2:0] state;
    reg [LINE_COUNT-1:0] valid_bits;
    reg [ADDR_WIDTH-1:0] request_address;
    reg [7:0] request_wdata;
    reg request_read, lookup_valid, speculative_pending;
    wire [INDEX_BITS-1:0] request_index = request_address[INDEX_BITS+1:2];
    wire [TAG_BITS-1:0] request_tag = request_address[ADDR_WIDTH-1:INDEX_BITS+2];
    wire [ENTRY_WIDTH-1:0] lookup_entry;
    wire cache_hit = lookup_valid && (lookup_entry[TAG_BITS-1:0] == request_tag);
    wire cpu_request = cpu_rd || cpu_wr;
    // Invalidation uses cpu_addr, requires readiness, is exclusive with read/write,
    // and has no response or backing-memory transaction.
    wire accept = cpu_req_ready && !cpu_invalidate && (cpu_rd ^ cpu_wr);
    wire speculative_read = (PARALLEL_READS != 0) && accept && cpu_rd && mem_req_ready;
    wire issue = reset_n && (state == ST_ISSUE) && mem_req_ready;
    wire read_complete = mem_done && mem_rdata_valid;
    wire refill = reset_n && request_read && read_complete &&
        ((state == ST_WAIT_MEM) ||
         ((state == ST_LOOKUP) && speculative_pending && !cache_hit));

    assign cpu_req_ready = reset_n && (state == ST_IDLE);
    assign mem_addr = speculative_read ? {cpu_addr[ADDR_WIDTH-1:2], 2'b00} 
                                       : (request_read ? {request_address[ADDR_WIDTH-1:2], 2'b00} : request_address);
    assign mem_wdata = request_wdata;
    assign mem_rd = speculative_read || (issue && request_read);
    assign mem_wr = issue && !request_read;
    assign mem_abort = reset_n && (state == ST_LOOKUP) && speculative_pending && cache_hit;

    pram #(
        .DATA_WIDTH (ENTRY_WIDTH), 
        .DEPTH      (LINE_COUNT), 
        .ADDR_WIDTH (INDEX_BITS)
    ) lines (
        .clock      (clk), 
        .data       ({mem_rdata, request_tag}),
        .rdaddress  (cpu_addr[INDEX_BITS+1:2]), 
        .rden       (accept && cpu_rd),
        .wraddress  (request_index), 
        .wren       (refill), 
        .q          (lookup_entry)
    );

    always @(posedge clk or negedge reset_n) begin
        if (!reset_n) begin
            state               <= ST_IDLE;
            valid_bits          <= {LINE_COUNT{1'b0}};
            request_address     <= {ADDR_WIDTH{1'b0}};
            request_wdata       <= 8'd0;
            request_read        <= 1'b0;
            lookup_valid        <= 1'b0;
            speculative_pending <= 1'b0;
            cpu_rdata           <= 32'd0;
            cpu_done            <= 1'b0;
            cpu_overflow        <= 1'b0;
            cpu_hit             <= 1'b0;
        end else begin
            cpu_done <= 1'b0;
            cpu_hit <= 1'b0;
            if ((cpu_request || cpu_invalidate) &&
                (!cpu_req_ready || (cpu_rd && cpu_wr) || (cpu_request && cpu_invalidate)))
                cpu_overflow <= 1'b1;

            case (state)
                ST_IDLE: begin
                    if (cpu_invalidate && !cpu_request)
                        valid_bits[cpu_addr[INDEX_BITS+1:2]] <= 1'b0;
                    if (accept) begin
                        request_address     <= cpu_addr;
                        request_wdata       <= cpu_wdata;
                        request_read        <= cpu_rd;
                        speculative_pending <= speculative_read;
                        if (cpu_rd) begin
                            lookup_valid    <= valid_bits[cpu_addr[INDEX_BITS+1:2]];
                            state           <= ST_LOOKUP;
                        end else begin
                            valid_bits[cpu_addr[INDEX_BITS+1:2]] <= 1'b0;
                            lookup_valid    <= 1'b0;
                            state           <= ST_ISSUE;
                        end
                    end
                end
                ST_LOOKUP: begin
                    if (cache_hit) begin
                        cpu_rdata <= lookup_entry[ENTRY_WIDTH-1:TAG_BITS];
                        cpu_done <= 1'b1;
                        cpu_hit <= 1'b1;
                        if (!speculative_pending || mem_abort_ack || mem_done) begin
                            speculative_pending <= 1'b0;
                            state <= ST_RESPOND;
                        end else if (mem_abort_late) begin
                            state <= ST_WAIT_DRAIN;
                        end else begin
                            state <= ST_WAIT_ABORT;
                        end
                    end else begin
                        valid_bits[request_index] <= 1'b0;
                        if (speculative_pending) begin
                            if (read_complete) begin
                                cpu_rdata <= mem_rdata;
                                cpu_done <= 1'b1;
                                speculative_pending <= 1'b0;
                                state <= ST_RESPOND;
                            end else begin
                                state <= ST_WAIT_MEM;
                            end
                        end else begin
                            state <= ST_ISSUE;
                        end
                    end
                end
                ST_ISSUE: begin
                    if (mem_req_ready) state <= ST_WAIT_MEM;
                end
                ST_WAIT_MEM: begin
                    if (mem_done && (!request_read || mem_rdata_valid)) begin
                        if (request_read) cpu_rdata <= mem_rdata;
                        cpu_done <= 1'b1;
                        speculative_pending <= 1'b0;
                        state <= ST_RESPOND;
                    end
                end
                ST_RESPOND: state <= ST_IDLE;
                ST_WAIT_ABORT: begin
                    if (mem_abort_ack || mem_done) begin
                        speculative_pending <= 1'b0;
                        state <= ST_IDLE;
                    end else if (mem_abort_late) begin
                        state <= ST_WAIT_DRAIN;
                    end
                end
                ST_WAIT_DRAIN: begin
                    if (mem_done) begin
                        speculative_pending <= 1'b0;
                        state <= ST_IDLE;
                    end
                end
                default: begin
                    state <= ST_IDLE;
                    valid_bits <= {LINE_COUNT{1'b0}};
                    speculative_pending <= 1'b0;
                    cpu_overflow <= 1'b1;
                end
            endcase

            if (refill) valid_bits[request_index] <= 1'b1;
        end
    end

    // synthesis translate_off
    initial begin
        if (ADDR_WIDTH < 4 || INDEX_BITS < 1 || INDEX_BITS > 30 ||
            INDEX_BITS > ADDR_WIDTH - 3 ||
            (PARALLEL_READS != 0 && PARALLEL_READS != 1)) begin
            $display("ERROR: invalid direct_mapped_cache address/index/parallel parameters");
            $finish;
        end
    end
    // synthesis translate_on
endmodule
