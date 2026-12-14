library ieee;
use ieee.std_logic_1164.all;
use ieee.numeric_std.all;

entity vhdl_counter is
    port (clk, reset : in std_logic;
          count : out unsigned(3 downto 0));
end entity;

architecture rtl of vhdl_counter is
    signal value : unsigned(3 downto 0);
begin
    count <= value;
    process(clk)
    begin
        if rising_edge(clk) then
            if reset = '1' then value <= (others => '0');
            else value <= value + 1;
            end if;
        end if;
    end process;
end architecture;
