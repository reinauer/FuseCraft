--  SPDX-License-Identifier: BSD-2-Clause
with Simple_IO;
package body Bug is
   function Get_Gnat_Version return String is
   begin
      return "GNAT LLVM 14 (WebAssembly)";
   end Get_Gnat_Version;
   procedure Disp_Bug_Box (Except : Exception_Occurrence) is
      pragma Unreferenced (Except);
   begin
      Simple_IO.Put_Line_Err ("GHDL internal error during WebAssembly synthesis");
   end Disp_Bug_Box;
end Bug;
