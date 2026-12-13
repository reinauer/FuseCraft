// Many inputs read by one function block
module t(input i0, input i1, input i2, input i3, input i4, input i5, input i6, input i7,
         input i8, input i9, input i10, input i11, input i12, input i13, input i14, input i15,
         input i16, input i17, input i18, input i19, input i20, input i21, input i22, input i23,
         input i24, input i25, input i26, input i27,
         output y0, output y1, output y2, output y3);
  wire [27:0] i = {i27, i26, i25, i24, i23, i22, i21, i20, i19, i18, i17, i16, i15, i14,
                   i13, i12, i11, i10, i9, i8, i7, i6, i5, i4, i3, i2, i1, i0};
  assign y0 = &i[13:0] | &i[27:14];
  assign y1 = |(i[13:0] & i[27:14]);
  assign y2 = (i[0] & ~i[27]) | (i[5] & i[9] & ~i[20]) | (~i[3] & i[17]);
  assign y3 = ~(i[26] | i[1]) ^ i[14];
endmodule
