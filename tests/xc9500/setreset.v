// Global set/reset pin and product term set and reset
module t(input clk, input rst, input a, input b, input d,
         output q1, output q2, output q3, output q4, output q5);
  reg r1 = 1'b0, r2 = 1'b1, r3 = 1'b0, r4 = 1'b1, r5 = 1'b0;
  wire pre = a & b;
  wire clr = a & ~b;
  always @(posedge clk or posedge rst) if (rst) r1 <= 1'b0; else r1 <= d;
  always @(posedge clk or posedge rst) if (rst) r2 <= 1'b1; else r2 <= ~d;
  always @(posedge clk or posedge pre) if (pre) r3 <= 1'b1; else r3 <= d;
  always @(posedge clk or posedge clr) if (clr) r4 <= 1'b0; else r4 <= d;
  always @(posedge clk or posedge clr or posedge pre)
    if (clr) r5 <= 1'b0; else if (pre) r5 <= 1'b1; else r5 <= ~r5;
  assign q1 = r1; assign q2 = r2; assign q3 = r3; assign q4 = r4; assign q5 = r5;
endmodule
