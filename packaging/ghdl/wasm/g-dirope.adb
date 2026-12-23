--  SPDX-License-Identifier: BSD-2-Clause
with Ada.IO_Exceptions;
with System;
package body GNAT.Directory_Operations is
   function Length return Integer;
   pragma Import (C, Length, "fusecraft_cwd_length");
   procedure Copy (Buffer : System.Address);
   pragma Import (C, Copy, "fusecraft_cwd_copy");
   function Get_Current_Dir return String is
      Size : constant Integer := Length;
   begin
      if Size < 0 then
         raise Ada.IO_Exceptions.Use_Error;
      end if;
      declare
         Result : String (1 .. Size);
      begin
         Copy (Result'Address);
         return Result;
      end;
   end Get_Current_Dir;
end GNAT.Directory_Operations;
