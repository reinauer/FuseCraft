// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, FuseCraft team
//
// atf150x_cells.v - cell library of the Verilog netlists (.vo) the ATF1502,
// ATF1504 and ATF1508 fitters write with -str Verilog_sim sdf.
//
// Each cell is one element of the macrocell architecture of the data
// sheets: input buffers, the switch matrix, the global clock, clear and
// output enable drivers, product terms, foldback terms, the sum with its
// cascade input, the XOR polarity gate, the combinational output delay,
// the fast input path, registers and latches, and the output buffer.
//
// Every path delay of a specify block is 0 here.  Without an SDF file the
// netlist simulates the logic only; the .sdo file the fitter writes beside
// the netlist annotates each cell instance with its delays.  The time unit
// is 1 ns, the unit of the SDF file (Icarus Verilog takes SDF values in
// the time unit of the annotated module).
//
// The registers and latches carry $setuphold timing checks for the SETUP
// and HOLD entries of the SDF file; simulators without timing checks
// ignore them. FUSECRAFT_TIMING_CHECKS enables the matching procedural
// checks using limits emitted by the fitter, with picosecond diagnostics.

`timescale 1ns/1ps

`ifdef FUSECRAFT_TIMING_CHECKS
`include "fusecraft_timing_checks.v"
`endif

`celldefine

// Input buffer of a pin: tIN (dedicated input) or tIO (I/O pin), with the
// adders of the BE parts' Schmitt trigger and SSTL input.
module atf150x_ibuf (pad, o);
    // TERM: floating, pull-up, pull-down or bus keeper.
    parameter TERM = 0;
    input pad;
    output o;
    reg held = 1'bx;
    always @(pad)
        if (pad === 1'b0 || pad === 1'b1) held = pad;
    wire level = pad === 1'bz ? (TERM == 1 ? 1'b1 : TERM == 2 ? 1'b0 :
                                 TERM == 3 ? held : 1'bx) : pad;
    buf (o, level);
    specify
        (pad => o) = (0, 0);
    endspecify
endmodule

// Switch matrix: one block input, or the multiplexer of a global output
// enable (tUIM).
module atf150x_uim (i, o);
    input i;
    output o;
    buf (o, i);
    specify
        (i => o) = (0, 0);
    endspecify
endmodule

// Global clock, clear or output enable driver with its polarity (tGLOB).
module atf150x_glob (i, o);
    parameter INV = 1'b0;
    input i;
    output o;
    assign o = i ^ INV;
    specify
        (i => o) = (0, 0);
    endspecify
endmodule

// Fast input path from an I/O pin to its register (tFIN).
module atf150x_fin (i, o);
    input i;
    output o;
    buf (o, i);
    specify
        (i => o) = (0, 0);
    endspecify
endmodule

// Product term: the AND of N literals; bit k of NEG complements input k.
// Its delay depends on what it drives: tLAD into the sum, tIC as a clock,
// tLAC as a reset or preset, tEN as a clock enable, tIOE as an output
// enable (with the reduced-power adder tRPA where it applies).
module atf150x_pterm (i, o);
    parameter N = 1;
    parameter [N-1:0] NEG = {N{1'b0}};
    input [N-1:0] i;
    output o;
    assign o = &(i ^ NEG);
    specify
        (i *> o) = (0, 0);
    endspecify
endmodule

// Foldback term: the complement of a product term, fed back into the
// logic block (tSEXP).
module atf150x_foldback (i, o);
    parameter N = 1;
    parameter [N-1:0] NEG = {N{1'b0}};
    input [N-1:0] i;
    output o;
    assign o = ~&(i ^ NEG);
    specify
        (i *> o) = (0, 0);
    endspecify
endmodule

// Sum: the OR of the product terms of the macrocell and of the cascade
// input from the neighbouring macrocell (tPEXP on the cascade input).
module atf150x_sum (pt, casc, o);
    parameter N = 1;
    input [N-1:0] pt;
    input casc;
    output o;
    assign o = (|pt) | casc;
    specify
        (pt *> o) = (0, 0);
        (casc => o) = (0, 0);
    endspecify
endmodule

// XOR gate of the macrocell with the output polarity INV.
module atf150x_xor (a, b, o);
    parameter INV = 1'b0;
    input a, b;
    output o;
    assign o = a ^ b ^ INV;
    specify
        (a => o) = (0, 0);
        (b => o) = (0, 0);
    endspecify
endmodule

// Combinational macrocell output, to the pin and the feedback (tCOMB).
module atf150x_comb (i, o);
    input i;
    output o;
    buf (o, i);
    specify
        (i => o) = (0, 0);
    endspecify
endmodule

// The storage cells: an asynchronous reset (ar) or preset (ap) alone
// sets the state, both together make it unknown.  INIT is the power-up
// state.  A clock edge is a change from a known low to a high level; an
// unknown level in between (a glitch of the simulation) is skipped, and
// the first known level after power-up does not clock.

// Preload bypasses clocks and asynchronous controls while it is active.
// Releasing it restores the ordinary cell behavior immediately. With
// SDF, an asserted control remains active until its deassertion reaches
// the register through the fitted input path.

// D register: rising clock edge while ce is high (tRD, tCLR, tPRE; tSU,
// tH).
module atf150x_dff (d, clk, ce, ar, ap, q);
    parameter INIT = 1'b0;
    parameter TIMING_CHECKS = 0;
    parameter SETUP_PS = 0, HOLD_PS = 0;
    parameter CE_SETUP_PS = 0, CE_HOLD_PS = 0;
    reg s, c0;
    reg preloading = 1'b0;
    input d, clk, ce, ar, ap;
    output q;
    task preload_begin; begin preloading = 1'b1; end endtask
    task preload; input value; begin s <= value; end endtask
    task preload_end; begin c0 = clk; preloading = 1'b0; end endtask
    initial begin
        s = INIT;
        c0 = 1'bx;
    end
    reg qv;
    assign q = qv;
    // one process computes the output, so that it never passes through an
    // intermediate value while the inputs change
    always @(s or ar or ap or preloading)
        qv = preloading ? s : (ar === 1'b0 && ap === 1'b0) ? s : (ar === 1'b1 && ap === 1'b0) ? 1'b0
           : (ar === 1'b0 && ap === 1'b1) ? 1'b1 : 1'bx;
    always @(ar or ap or preloading)
        if (!preloading) begin
            if (ar === 1'b1 && ap === 1'b0) s = 1'b0;
            else if (ap === 1'b1 && ar === 1'b0) s = 1'b1;
            else if (ar === 1'b1 && ap === 1'b1) s = 1'bx;
        end
    always @(clk)
        if (clk === 1'b0 || clk === 1'b1) begin
            if (!preloading && c0 === 1'b0 && clk === 1'b1 && ar === 1'b0 && ap === 1'b0 && ce === 1'b1)
                s <= d;
            c0 = clk;
        end
`ifdef FUSECRAFT_TIMING_CHECKS
    generate if (TIMING_CHECKS) begin : checked
        fusecraft_timing_checks #(.SETUP_PS(SETUP_PS), .HOLD_PS(HOLD_PS),
            .CE_SETUP_PS(CE_SETUP_PS), .CE_HOLD_PS(CE_HOLD_PS),
            .CLOSING_LEVEL(1'b1), .DATA_PORT("d")) timing_checks
            (.data(d), .clk(clk), .ce(ce), .ar(ar), .ap(ap),
             .inhibit(preloading));
    end endgenerate
`endif
    specify
        (posedge clk => (q +: d)) = (0, 0);
        (ar => q) = (0, 0);
        (ap => q) = (0, 0);
        $setuphold(posedge clk, d, 0, 0);
        $setuphold(posedge clk, ce, 0, 0);
    endspecify
endmodule

// T register: toggles on the rising clock edge while t and ce are high
// (the true T register of the BE parts; the others make one of a D
// register and the XOR gate).
module atf150x_tff (t, clk, ce, ar, ap, q);
    parameter INIT = 1'b0;
    parameter TIMING_CHECKS = 0;
    parameter SETUP_PS = 0, HOLD_PS = 0;
    parameter CE_SETUP_PS = 0, CE_HOLD_PS = 0;
    reg s, c0;
    reg preloading = 1'b0;
    input t, clk, ce, ar, ap;
    output q;
    task preload_begin; begin preloading = 1'b1; end endtask
    task preload; input value; begin s <= value; end endtask
    task preload_end; begin c0 = clk; preloading = 1'b0; end endtask
    initial begin
        s = INIT;
        c0 = 1'bx;
    end
    reg qv;
    assign q = qv;
    // one process computes the output, so that it never passes through an
    // intermediate value while the inputs change
    always @(s or ar or ap or preloading)
        qv = preloading ? s : (ar === 1'b0 && ap === 1'b0) ? s : (ar === 1'b1 && ap === 1'b0) ? 1'b0
           : (ar === 1'b0 && ap === 1'b1) ? 1'b1 : 1'bx;
    always @(ar or ap or preloading)
        if (!preloading) begin
            if (ar === 1'b1 && ap === 1'b0) s = 1'b0;
            else if (ap === 1'b1 && ar === 1'b0) s = 1'b1;
            else if (ar === 1'b1 && ap === 1'b1) s = 1'bx;
        end
    always @(clk)
        if (clk === 1'b0 || clk === 1'b1) begin
            if (!preloading && c0 === 1'b0 && clk === 1'b1 && ar === 1'b0 && ap === 1'b0 && ce === 1'b1)
                s <= t === 1'b0 ? s : t === 1'b1 ? ~s : 1'bx;
            c0 = clk;
        end
`ifdef FUSECRAFT_TIMING_CHECKS
    generate if (TIMING_CHECKS) begin : checked
        fusecraft_timing_checks #(.SETUP_PS(SETUP_PS), .HOLD_PS(HOLD_PS),
            .CE_SETUP_PS(CE_SETUP_PS), .CE_HOLD_PS(CE_HOLD_PS),
            .CLOSING_LEVEL(1'b1), .DATA_PORT("t")) timing_checks
            (.data(t), .clk(clk), .ce(ce), .ar(ar), .ap(ap),
             .inhibit(preloading));
    end endgenerate
`endif
    specify
        (posedge clk => (q +: t)) = (0, 0);
        (ar => q) = (0, 0);
        (ap => q) = (0, 0);
        $setuphold(posedge clk, t, 0, 0);
        $setuphold(posedge clk, ce, 0, 0);
    endspecify
endmodule

// Latch: transparent while g and ce are high (tRD from the gate and from
// the data input).
module atf150x_latch (d, g, ce, ar, ap, q);
    parameter INIT = 1'b0;
    parameter TIMING_CHECKS = 0;
    parameter SETUP_PS = 0, HOLD_PS = 0;
    parameter CE_SETUP_PS = 0, CE_HOLD_PS = 0;
    reg s;
    reg preloading = 1'b0;
    input d, g, ce, ar, ap;
    output q;
    task preload_begin; begin preloading = 1'b1; end endtask
    task preload; input value; begin s <= value; end endtask
    task preload_end; begin preloading = 1'b0; end endtask
    initial s = INIT;
    reg qv;
    assign q = qv;
    // one process computes the output, so that it never passes through an
    // intermediate value while the inputs change
    always @(s or ar or ap or preloading)
        qv = preloading ? s : (ar === 1'b0 && ap === 1'b0) ? s : (ar === 1'b1 && ap === 1'b0) ? 1'b0
           : (ar === 1'b0 && ap === 1'b1) ? 1'b1 : 1'bx;
    always @(d or g or ce or ar or ap or preloading)
        if (!preloading) begin
            if (ar === 1'b1 && ap === 1'b0) s = 1'b0;
            else if (ap === 1'b1 && ar === 1'b0) s = 1'b1;
            else if (ar === 1'b1 && ap === 1'b1) s = 1'bx;
            else if (ar === 1'b0 && ap === 1'b0 && g === 1'b1 && ce === 1'b1) s = d;
        end
`ifdef FUSECRAFT_TIMING_CHECKS
    generate if (TIMING_CHECKS) begin : checked
        fusecraft_timing_checks #(.SETUP_PS(SETUP_PS), .HOLD_PS(HOLD_PS),
            .CE_SETUP_PS(CE_SETUP_PS), .CE_HOLD_PS(CE_HOLD_PS),
            .CLOSING_LEVEL(1'b0), .DATA_PORT("d")) timing_checks
            (.data(d), .clk(g), .ce(ce), .ar(ar), .ap(ap),
             .inhibit(preloading));
    end endgenerate
`endif
    specify
        (g => q) = (0, 0);
        (d => q) = (0, 0);
        (ar => q) = (0, 0);
        (ap => q) = (0, 0);
        $setuphold(negedge g, d, 0, 0);
    endspecify
endmodule

// Output buffer: drives the pin while oe is high, else Z (tOD; tZX when
// enabled, tXZ when disabled).  With OD (open drain) a high output is Z.
module atf150x_obuf (i, oe, pad);
    parameter OD = 1'b0;
    input i, oe;
    output pad;
    wire en = OD ? oe & ~i : oe;
    bufif1 (pad, i, en);
    specify
        (i => pad) = (0, 0, 0, 0, 0, 0);
        (oe => pad) = (0, 0, 0, 0, 0, 0);
    endspecify
endmodule

`endcelldefine
