// Third global clock, active-low global set/reset, GOE2/GOE3, clock
// enable next to a product term set
module t(input clk3, input rstn, input goe2, input goe3, input a, input b, input d, input en,
         output q1, output q2, output q3, output y1, output y2);
  reg r1 = 1'b0, r2 = 1'b1, r3 = 1'b0;
  wire s = a & b;
  always @(posedge clk3 or negedge rstn) if (!rstn) r1 <= 1'b0; else r1 <= d;
  always @(posedge clk3 or negedge rstn) if (!rstn) r2 <= 1'b1; else r2 <= d ^ a;
  always @(posedge clk3 or posedge s) if (s) r3 <= 1'b1; else if (en) r3 <= d;
  assign q1 = r1; assign q2 = r2; assign q3 = r3;
  assign y1 = goe2 ? d : 1'bz;
  assign y2 = goe3 ? ~d : 1'bz;
endmodule
