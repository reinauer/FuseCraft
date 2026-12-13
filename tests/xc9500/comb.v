// Combinational logic: AND/OR, XOR, inversion, constants
module t(input a, input b, input c, input d, input e,
         output y0, output y1, output y2, output y3, output y4,
         output y5, output y6, output y7);
  assign y0 = (a & b) | ~c;
  assign y1 = a ^ b ^ c ^ d ^ e;
  assign y2 = ~(a | b | c);
  assign y3 = a;
  assign y4 = (a & b & c) | (d & e) | (a & ~d) | (~b & ~e & c);
  assign y5 = 1'b1;
  assign y6 = 1'b0;
  assign y7 = ~a;
endmodule
