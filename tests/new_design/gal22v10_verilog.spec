# Unusual names, quotes, %1, non-ASCII text, active-low pins, descriptions and pinnodes.
# The expected files are the IDE's New Project output for this spec.
name=4bit Zähler-"v2" 100%1 it's 😀!
partno=P/N 42 %2
date=01/02/2027
revision=A'1
designer=Jürgen "JJ" O'Neil
company=ACME; Inc. 😀
assembly=Board #3
location=U7
device=g22v10
language=verilog
input=*;clk;0;Clock "main"
input=*;reset;1;Active-low */ reset
input=*;a_very_long_input_name_beyond_columns;0;
input=*;;1;unnamed; %1 'q'
input=*;dätä;0;ü
input=*;e😀;0;emoji
output=*;q0;1;first output
output=*;;0;
output=*;Q_2;1;
pinnode=;state0;0;buried "st"
pinnode=[30..31];st1;1;
pinnode=;;0;
