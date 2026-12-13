// Sums wider than one macrocell: product term export and import
module t(input s0, input s1, input s2, input s3,
         input d0, input d1, input d2, input d3, input d4, input d5, input d6, input d7,
         input d8, input d9, input d10, input d11, input d12, input d13, input d14, input d15,
         output y1, output y2, output y3, output y4);
  wire [15:0] d = {d15, d14, d13, d12, d11, d10, d9, d8, d7, d6, d5, d4, d3, d2, d1, d0};
  wire [3:0] s = {s3, s2, s1, s0};
  assign y1 = d[{1'b0, s[2:0]}];
  assign y2 = d[s];
  assign y3 = ~(d[s] & d[~s]);
  assign y4 = (d0 & d1 & d2) | (d0 & d1 & d3) | (d0 & d2 & d3) | (d1 & d2 & d3) |
              (d0 & d1 & d4) | (d0 & d2 & d4) | (d1 & d2 & d4) | (d0 & d3 & d4) |
              (d1 & d3 & d4) | (d2 & d3 & d4);
endmodule
