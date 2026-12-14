--  SPDX-License-Identifier: BSD-2-Clause
--  This worker accepts VHDL; Verilog projects use the separate Yosys worker.
with Ghdlmain;
package body Ghdlverilog is
   procedure Unsupported is
   begin
      Ghdlmain.Error ("the GHDL browser runtime accepts VHDL sources only");
      raise Ghdlmain.Compile_Error;
   end Unsupported;
   procedure Load_Verilog_File (Filename : String) is
      pragma Unreferenced (Filename);
   begin
      Unsupported;
   end Load_Verilog_File;
   procedure Export_Verilog_Units is
   begin
      Unsupported;
   end Export_Verilog_Units;
   procedure Export_Vhdl_Units is
   begin
      Unsupported;
   end Export_Vhdl_Units;
   procedure Register_Commands is
   begin
      Unsupported;
   end Register_Commands;
end Ghdlverilog;
