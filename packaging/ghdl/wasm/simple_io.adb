--  SPDX-License-Identifier: BSD-2-Clause
--  Console output through the worker's Emscripten stdout/stderr streams.
with System;

package body Simple_IO is
   function Write
     (Fd : Integer; Buffer : System.Address; Length : Natural) return Integer;
   pragma Import (C, Write, "fusecraft_fs_write");

   procedure Emit (Fd : Integer; S : String) is
   begin
      if Write (Fd, S'Address, S'Length) /= 0 then
         raise Program_Error with "cannot write GHDL console output";
      end if;
   end Emit;

   procedure Put (S : String) is
   begin
      Emit (1, S);
   end Put;

   procedure Put (C : Character) is
   begin
      Emit (1, String'(1 => C));
   end Put;

   procedure New_Line is
   begin
      Put (ASCII.LF);
   end New_Line;

   procedure Put_Line (S : String) is
   begin
      Put (S);
      New_Line;
   end Put_Line;

   procedure Put_Err (S : String) is
   begin
      Emit (2, S);
   end Put_Err;

   procedure Put_Err (C : Character) is
   begin
      Emit (2, String'(1 => C));
   end Put_Err;

   procedure New_Line_Err is
   begin
      Put_Err (ASCII.LF);
   end New_Line_Err;

   procedure Put_Line_Err (S : String) is
   begin
      Put_Err (S);
      New_Line_Err;
   end Put_Line_Err;
end Simple_IO;
