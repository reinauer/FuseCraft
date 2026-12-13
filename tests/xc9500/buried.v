// Buried registers and nodes, macrocell feedback
module t(input clk, input go, input rst,
         output y, output z, output w);
  reg [3:0] st = 4'd0;
  reg [4:0] lfsr = 5'b00001;
  always @(posedge clk)
    if (rst) st <= 4'd0;
    else if (go) st <= (st == 4'd11) ? 4'd0 : st + 4'd1;
  always @(posedge clk) lfsr <= {lfsr[3:0], lfsr[4] ^ lfsr[2]};
  assign y = (st == 4'd9) | (st == 4'd3);
  assign z = st[3] ^ st[0] ^ lfsr[4];
  assign w = ^lfsr;
endmodule
