-- SPDX-License-Identifier: BSD-2-Clause
library ieee;
use ieee.std_logic_1164.all;
use ieee.math_real.all;

entity rtl_top is
  generic (CAPACITY : positive := 9);
  port (a : in std_logic_vector(8 to 7 + integer(ceil(log2(real(CAPACITY)))));
        y : out std_logic_vector(7 + integer(ceil(log2(real(CAPACITY)))) downto 8));
end entity;

architecture rtl of rtl_top is
  function close(a, b : real) return boolean is
  begin
    return abs(a - b) < 1.0e-9;
  end function;
  constant checked : boolean :=
    close(2.0 ** 3.0, 8.0) and close(2 ** 3.0, 8.0) and
    close(realmax(1.5, 2.5), 2.5) and close(realmin(1.5, 2.5), 1.5) and
    close(5.5 mod 2.0, 1.5) and close(sign(-2.0), -1.0) and
    close(sqrt(9.0), 3.0) and close(cbrt(8.0), 2.0) and
    close(exp(1.0), MATH_E) and close(log(MATH_E), 1.0) and
    close(log(8.0, 2.0), 3.0) and close(log2(8.0), 3.0) and
    close(log10(100.0), 2.0) and close(ceil(1.25), 2.0) and
    close(floor(1.75), 1.0) and close(round(1.75), 2.0) and
    close(trunc(-1.75), -1.0) and close(sin(MATH_PI / 2.0), 1.0) and
    close(cos(MATH_PI), -1.0) and close(tan(MATH_PI / 4.0), 1.0) and
    close(arcsin(1.0), MATH_PI / 2.0) and close(arccos(-1.0), MATH_PI) and
    close(arctan(1.0), MATH_PI / 4.0) and
    close(arctan(1.0, 1.0), MATH_PI / 4.0) and
    close(sinh(log(2.0)), 0.75) and close(cosh(log(2.0)), 1.25) and
    close(tanh(log(2.0)), 0.6) and close(arcsinh(0.75), log(2.0)) and
    close(arccosh(1.25), log(2.0)) and close(arctanh(0.6), log(2.0));
begin
  y <= a when checked else not a;
end architecture;
