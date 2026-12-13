// Internal three-state bus, always driven by one of four drivers
module t(input a, input b, input c, input e, input s0, input s1,
         output y);
  wire bus;
  assign bus = (~s1 & ~s0) ? a : 1'bz;
  assign bus = (~s1 & s0) ? b : 1'bz;
  assign bus = (s1 & ~s0) ? c : 1'bz;
  assign bus = (s1 & s0) ? ~e : 1'bz;
  assign y = bus;
endmodule
