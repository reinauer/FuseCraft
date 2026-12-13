// Product term clock, inverted global clock, second global clock
module t(input clk, input clk2, input k1, input k2, input d,
         output q1, output q2, output q3, output q4);
  reg r1 = 1'b0, r2 = 1'b0, r3 = 1'b0, r4 = 1'b1;
  wire kk = k1 & k2;
  always @(posedge kk) r1 <= d;
  always @(negedge clk) r2 <= d;
  always @(posedge clk2) r3 <= ~d;
  always @(posedge clk) r4 <= d ^ r4;
  assign q1 = r1; assign q2 = r2; assign q3 = r3; assign q4 = r4;
endmodule
