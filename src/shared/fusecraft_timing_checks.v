// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, FuseCraft team
//
// Procedural setup/hold checks for simulators without SDF TIMINGCHECK
// support. The fitter supplies the same integer picosecond limits that
// it writes to the SDF file. Reports do not change the simulated state.
`ifndef FUSECRAFT_TIMING_CHECK_CELL
`define FUSECRAFT_TIMING_CHECK_CELL
`timescale 1ps/1ps
module fusecraft_timing_checks (data, clk, ce, ar, ap, inhibit);
    parameter SETUP_PS = 0, HOLD_PS = 0;
    parameter CE_SETUP_PS = 0, CE_HOLD_PS = 0;
    parameter CLOSING_LEVEL = 1'b1;
    parameter DATA_PORT = "d";
    input data, clk, ce, ar, ap, inhibit;
    time data_at, ce_at, edge_at, now_ps;
    time reported_ds, reported_dh, reported_cs, reported_ch;
    reg data_seen, ce_seen, edge_seen, data_enabled, c0;
    reg [4095:0] instance_name;
    initial begin
        data_seen = 0; ce_seen = 0; edge_seen = 0;
        data_enabled = 0; c0 = 1'bx;
        data_at = 0; ce_at = 0; edge_at = 0;
        reported_ds = -1; reported_dh = -1;
        reported_cs = -1; reported_ch = -1;
        $sformat(instance_name, "%m");
    end

    task report;
        input [39:0] kind;
        input [15:0] port_name;
        input time required_ps, observed_ps;
        time stamp;
        begin
            stamp = $time;
            $display("FUSECRAFT_TIMING_VIOLATION\t%0d\t%0s\t%0s\t%0s\t%0d\t%0d",
                     stamp, instance_name, kind, port_name,
                     required_ps, observed_ps);
        end
    endtask

    // Called at the edge and again for coincident later delta events.
    // A time slot produces at most one report per port/check. Equal
    // intervals satisfy the requirement; zero requirements never fail.
    task check_data;
        input time stamp;
        begin
            if (data_enabled && data_seen && data_at <= edge_at &&
                SETUP_PS > 0 && edge_at - data_at < SETUP_PS &&
                reported_ds != edge_at) begin
                report("setup", DATA_PORT, SETUP_PS, edge_at - data_at);
                reported_ds = edge_at;
            end
            if (data_enabled && data_seen && data_at >= edge_at &&
                HOLD_PS > 0 && data_at - edge_at < HOLD_PS &&
                reported_dh != stamp) begin
                report("hold", DATA_PORT, HOLD_PS, data_at - edge_at);
                reported_dh = stamp;
            end
        end
    endtask
    task check_ce;
        input time stamp;
        begin
            if (ce_seen && ce_at <= edge_at && CE_SETUP_PS > 0 &&
                edge_at - ce_at < CE_SETUP_PS && reported_cs != edge_at) begin
                report("setup", "ce", CE_SETUP_PS, edge_at - ce_at);
                reported_cs = edge_at;
            end
            if (ce_seen && ce_at >= edge_at && CE_HOLD_PS > 0 &&
                ce_at - edge_at < CE_HOLD_PS && reported_ch != stamp) begin
                report("hold", "ce", CE_HOLD_PS, ce_at - edge_at);
                reported_ch = stamp;
            end
        end
    endtask

    always @(data) begin
        data_at = $time;
        data_seen = 1;
        if (edge_seen && !inhibit && ar === 1'b0 && ap === 1'b0)
            check_data(data_at);
    end
    always @(ce) begin
        ce_at = $time;
        ce_seen = 1;
        if (edge_seen && !inhibit && ar === 1'b0 && ap === 1'b0)
            check_ce(ce_at);
    end
    always @(inhibit) begin
        edge_seen = 0;
        c0 = clk;
    end
    always @(ar or ap)
        if (ar !== 1'b0 || ap !== 1'b0) edge_seen = 0;
    always @(clk) begin
        if (clk === 1'b0 || clk === 1'b1) begin
            if (c0 === !CLOSING_LEVEL && clk === CLOSING_LEVEL &&
                !inhibit && ar === 1'b0 && ap === 1'b0) begin
                edge_at = $time;
                edge_seen = 1;
                data_enabled = ce === 1'b1;
                // Let coincident data/CE changes enter the event history.
                #0;
                if (edge_seen && !inhibit && ar === 1'b0 && ap === 1'b0) begin
                    data_enabled = ce === 1'b1;
                    now_ps = $time;
                    check_data(now_ps);
                    check_ce(now_ps);
                end
            end
            c0 = clk;
        end
    end
endmodule
// The containing cell libraries and their SDF files use nanoseconds.
`timescale 1ns/1ps
`endif
