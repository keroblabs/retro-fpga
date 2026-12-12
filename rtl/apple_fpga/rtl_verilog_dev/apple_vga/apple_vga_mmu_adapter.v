module apple_vga_mmu_adapter (
    input wire          clk,
    input wire          reset_n,
    input wire          cpu_phase,
    input wire          mmu_ready,
    input wire          mmu_cpu_done,
    input wire          fetch_req,
    input wire [23:0]   translated_video_addr,
    input wire          translated_dhires_enable,
    input wire          translated_color_enable,
    output reg [23:0]   mmu_video_addr,
    input wire [31:0]   mmu_video_rdata,
    input wire          mmu_video_rdata_valid,
    output reg [31:0]   video_data,
    output reg          video_data_valid,
    output reg          dhires_enable,
    output reg          color_enable
);
    reg                 request_pending,
                        request_seen,
                        video_owned,
                        phase_seen,
                        sampled_phase,
                        phase_inflight;
    reg                 pending_dhires_enable,
                        pending_color_enable;
    wire                phase_changed = !phase_seen || (cpu_phase != sampled_phase);
    wire                phase_capture = mmu_ready && phase_changed &&
                                        (!phase_inflight || mmu_cpu_done || mmu_video_rdata_valid);

    always @(posedge clk or negedge reset_n) begin
        if (!reset_n) begin
            request_pending <= 1'b0;
            request_seen    <= 1'b0;
            video_owned     <= 1'b0;
            phase_seen      <= 1'b0;
            sampled_phase   <= 1'b0;
            phase_inflight  <= 1'b0;
            pending_dhires_enable <= 1'b0;
            pending_color_enable  <= 1'b0;
            mmu_video_addr  <= 24'd0;
            video_data      <= 32'd0;
            video_data_valid <= 1'b0;
            dhires_enable   <= 1'b0;
            color_enable    <= 1'b0;
        end else begin
            video_data_valid <= 1'b0;
            if (!fetch_req) request_seen <= 1'b0;
            if (fetch_req && !request_seen && !request_pending && !video_owned && !video_data_valid) begin
                request_pending <= 1'b1;
                request_seen    <= 1'b1;
                pending_dhires_enable <= translated_dhires_enable;
                pending_color_enable  <= translated_color_enable;
                mmu_video_addr  <= translated_video_addr;
            end
            if (mmu_cpu_done || mmu_video_rdata_valid) phase_inflight <= 1'b0;
            if (mmu_video_rdata_valid) begin
                video_owned <= 1'b0;
                if (video_owned && request_pending) begin
                    video_data       <= mmu_video_rdata;
                    video_data_valid <= 1'b1;
                    dhires_enable    <= pending_dhires_enable;
                    color_enable     <= pending_color_enable;
                    request_pending  <= 1'b0;
                end
            end
            if (phase_capture) begin
                phase_seen     <= 1'b1;
                sampled_phase  <= cpu_phase;
                phase_inflight <= 1'b1;
                if (!cpu_phase) video_owned <= request_pending;
            end
        end
    end
endmodule
