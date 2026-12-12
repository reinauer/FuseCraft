// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, LinCUPL team
//
// xc95xl_cells.v - cell library of the Verilog netlists (.vo) xc95fit
// writes for the XC9500XL devices with -str Verilog_sim sdf.
//
// Each cell is one element of the device: the input buffer of a pin, a
// block input of the switch matrix, the global clock, set/reset and
// output enable drivers, product terms, the export chain into a sum, the
// sum, the XOR gate with the output polarity, the combinational output,
// the D and T registers, and the output buffer.
//
// Every path delay of a specify block is 0 here.  Without an SDF file the
// netlist simulates the logic only; the .sdo file the fitter writes beside
// the netlist annotates each cell instance with its delays.  The time unit
// is 1 ns, the unit of the SDF file.
//
// The registers carry $setuphold timing checks for the SETUP and HOLD
// entries of the SDF file; simulators without timing checks ignore them.

`timescale 1ns/1ps
`celldefine

// Input buffer of a pin.
module xc95xl_ibuf (pad, o);
    input pad;
    output o;
    buf (o, pad);
    specify
        (pad => o) = (0, 0);
    endspecify
endmodule

// Block input of the switch matrix: a pin or a macrocell output.
module xc95xl_uim (i, o);
    input i;
    output o;
    buf (o, i);
    specify
        (i => o) = (0, 0);
    endspecify
endmodule

// Global clock, set/reset or output enable driver with its polarity.
module xc95xl_glob (i, o);
    parameter INV = 1'b0;
    input i;
    output o;
    assign o = i ^ INV;
    specify
        (i => o) = (0, 0);
    endspecify
endmodule

// Polarity of a clock or output enable in the macrocell.
module xc95xl_pol (i, o);
    parameter INV = 1'b0;
    input i;
    output o;
    assign o = i ^ INV;
    specify
        (i => o) = (0, 0);
    endspecify
endmodule

// Product term: the AND of N literals; bit k of NEG complements input k.
// Its delay depends on what it drives: the sum or XOR gate (high
// performance or low power), a clock, a set or reset, a clock enable or
// an output enable.
module xc95xl_pterm (i, o);
    parameter N = 1;
    parameter [N-1:0] NEG = {N{1'b0}};
    input [N-1:0] i;
    output o;
    assign o = &(i ^ NEG);
    specify
        (i *> o) = (0, 0);
    endspecify
endmodule

// A constant: a product term without inputs (1) or with both literals of
// an input (0).
module xc95xl_const (o);
    parameter V = 1'b1;
    output o;
    assign o = V;
endmodule

// A product term of a neighbouring macrocell, through the export chain
// into the sum: the import delay and one step per macrocell it passes.
module xc95xl_exp (i, o);
    input i;
    output o;
    buf (o, i);
    specify
        (i => o) = (0, 0);
    endspecify
endmodule

// Sum: the OR of the product terms and imported terms of the macrocell.
module xc95xl_sum (pt, o);
    parameter N = 1;
    input [N-1:0] pt;
    output o;
    assign o = |pt;
    specify
        (pt *> o) = (0, 0);
    endspecify
endmodule

// XOR gate of the macrocell (product term 4) with the output polarity.
module xc95xl_xor (a, b, o);
    parameter INV = 1'b0;
    input a, b;
    output o;
    assign o = a ^ b ^ INV;
    specify
        (a => o) = (0, 0);
        (b => o) = (0, 0);
    endspecify
endmodule

// Combinational macrocell output, to the pin and the switch matrix.
module xc95xl_comb (i, o);
    input i;
    output o;
    buf (o, i);
    specify
        (i => o) = (0, 0);
    endspecify
endmodule

// The registers: the reset (ar) wins over the set (ap); either one sets
// the state while it is high, and an unknown level makes the output
// unknown while it lasts.  INIT is the power-up state.  A clock edge is a change from a known low to a
// high level; an unknown level in between (a glitch of the simulation) is
// skipped, and the first known level after power-up does not clock.

// D register: rising clock edge while ce is high.
module xc95xl_dff (d, clk, ce, ar, ap, q);
    parameter INIT = 1'b0;
    input d, clk, ce, ar, ap;
    output q;
    reg s, c0;
    initial begin
        s = INIT;
        c0 = 1'bx;
    end
    reg qv;
    assign q = qv;
    // one process computes the output, so that it never passes through an
    // intermediate value while the inputs change
    always @(s or ar or ap)
        qv = ar === 1'b1 ? 1'b0 : ar === 1'b0 && ap === 1'b1 ? 1'b1
           : ar === 1'b0 && ap === 1'b0 ? s : 1'bx;
    always @(ar or ap)
        if (ar === 1'b1) s = 1'b0;
        else if (ap === 1'b1 && ar === 1'b0) s = 1'b1;
    always @(clk)
        if (clk === 1'b0 || clk === 1'b1) begin
            if (c0 === 1'b0 && clk === 1'b1 && ar === 1'b0 && ap === 1'b0 && ce === 1'b1)
                s <= d;
            c0 = clk;
        end
    specify
        (posedge clk => (q +: d)) = (0, 0);
        (ar => q) = (0, 0);
        (ap => q) = (0, 0);
        $setuphold(posedge clk, d, 0, 0);
        $setuphold(posedge clk, ce, 0, 0);
    endspecify
endmodule

// T register: toggles on the rising clock edge while t and ce are high.
module xc95xl_tff (t, clk, ce, ar, ap, q);
    parameter INIT = 1'b0;
    input t, clk, ce, ar, ap;
    output q;
    reg s, c0;
    initial begin
        s = INIT;
        c0 = 1'bx;
    end
    reg qv;
    assign q = qv;
    always @(s or ar or ap)
        qv = ar === 1'b1 ? 1'b0 : ar === 1'b0 && ap === 1'b1 ? 1'b1
           : ar === 1'b0 && ap === 1'b0 ? s : 1'bx;
    always @(ar or ap)
        if (ar === 1'b1) s = 1'b0;
        else if (ap === 1'b1 && ar === 1'b0) s = 1'b1;
    always @(clk)
        if (clk === 1'b0 || clk === 1'b1) begin
            if (c0 === 1'b0 && clk === 1'b1 && ar === 1'b0 && ap === 1'b0 && ce === 1'b1)
                s <= t === 1'b0 ? s : t === 1'b1 ? ~s : 1'bx;
            c0 = clk;
        end
    specify
        (posedge clk => (q +: t)) = (0, 0);
        (ar => q) = (0, 0);
        (ap => q) = (0, 0);
        $setuphold(posedge clk, t, 0, 0);
        $setuphold(posedge clk, ce, 0, 0);
    endspecify
endmodule

// Output buffer: drives the pin while oe is high, else Z.  The output
// enable paths carry their whole delay to the pin in the global driver or
// the product term.
module xc95xl_obuf (i, oe, pad);
    input i, oe;
    output pad;
    bufif1 (pad, i, oe);
    specify
        (i => pad) = (0, 0, 0, 0, 0, 0);
        (oe => pad) = (0, 0, 0, 0, 0, 0);
    endspecify
endmodule

`endcelldefine
