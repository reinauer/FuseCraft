// D and T registers on a global clock, power-up values 0 and 1
module t(input clk, input d, input tg,
         output c0, output c1, output c2, output c3,
         output s0, output s1, output s2, output tq);
  reg [3:0] cnt = 4'd0;
  reg [2:0] sh = 3'b101;
  reg tqr = 1'b1;
  always @(posedge clk) cnt <= cnt + 4'd1;
  always @(posedge clk) sh <= {sh[1:0], d};
  always @(posedge clk) if (tg) tqr <= ~tqr;
  assign {c3, c2, c1, c0} = cnt;
  assign {s2, s1, s0} = sh;
  assign tq = tqr;
endmodule
