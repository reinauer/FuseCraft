--  SPDX-License-Identifier: BSD-2-Clause
with System;
package body Ada.Command_Line is
   function Count return Integer;
   pragma Import (C, Count, "fusecraft_arg_count");
   function Length (Index : Integer) return Integer;
   pragma Import (C, Length, "fusecraft_arg_length");
   procedure Copy (Index : Integer; Buffer : System.Address);
   pragma Import (C, Copy, "fusecraft_arg_copy");
   procedure Set_Status (Code : Integer);
   pragma Import (C, Set_Status, "fusecraft_exit_status");
   function Argument_Count return Natural is
   begin
      return Natural (Count);
   end Argument_Count;
   function Argument (Number : Positive) return String is
   begin
      if Number > Argument_Count then
         raise Constraint_Error;
      end if;
      declare
         Result : String (1 .. Length (Number));
      begin
         Copy (Number, Result'Address);
         return Result;
      end;
   end Argument;
   function Command_Name return String is
   begin
      return "/opt/ghdl/bin/ghdl";
   end Command_Name;
   procedure Set_Exit_Status (Code : Exit_Status) is
   begin
      Set_Status (Integer (Code));
   end Set_Exit_Status;
end Ada.Command_Line;
