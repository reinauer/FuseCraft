// Global and product term output enables, a bidirectional pin
module t(input clk, input goe, input goen, input a, input b, input d1, input d2, input en,
         output y1, output y2, output y3, inout io, output y4, output y5);
  reg r = 1'b0;
  assign y1 = goe ? d1 : 1'bz;
  assign y2 = ~goen ? d2 : 1'bz;
  assign y3 = (a & b) ? d1 : 1'bz;
  assign io = en ? d2 : 1'bz;
  assign y4 = io ^ a;
  always @(posedge clk) r <= io;
  assign y5 = r;
endmodule
