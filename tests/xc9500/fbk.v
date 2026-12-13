// Counters and state machines with feedback within a block and across blocks
module t(input clk, input rst, input up, input ld, input d0, input d1, input d2, input d3,
         output q0, output q1, output q2, output q3, output m, output g0, output g1, output g2);
  reg [3:0] c = 4'd0;
  reg [2:0] g = 3'd0;
  always @(posedge clk or posedge rst)
    if (rst) c <= 4'd0;
    else if (ld) c <= {d3, d2, d1, d0};
    else if (up) c <= c + 4'd1;
    else c <= c - 4'd1;
  always @(negedge clk) g <= {g[1:0], ~g[2]} ^ {2'b00, c[3] & c[0]};
  assign {q3, q2, q1, q0} = c;
  assign m = (c == 4'd7) | (g == 3'd5);
  assign {g2, g1, g0} = g;
endmodule
