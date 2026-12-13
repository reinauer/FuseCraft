// Clock enable
module t(input clk, input en, input en2, input d,
         output q1, output q2, output c0, output c1, output c2);
  reg r1 = 1'b0, r2 = 1'b1;
  reg [2:0] cnt = 3'd0;
  always @(posedge clk) if (en) r1 <= d;
  always @(posedge clk) if (en & en2) r2 <= ~d;
  always @(posedge clk) if (en2) cnt <= cnt + 3'd1;
  assign q1 = r1; assign q2 = r2; assign {c2, c1, c0} = cnt;
endmodule
