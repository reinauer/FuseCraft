--  SPDX-License-Identifier: BSD-2-Clause
with Ada.IO_Exceptions;
with Ada.Unchecked_Deallocation;
with GNAT.Directory_Operations;
with System;
package body Ada.Directories is
   use type System.Address;
   function Open (Directory, Pattern : System.Address; Mask : Integer)
                 return System.Address;
   pragma Import (C, Open, "fusecraft_dir_open");
   function Next (Handle : System.Address) return Integer;
   pragma Import (C, Next, "fusecraft_dir_next");
   procedure Copy (Handle, Buffer : System.Address);
   pragma Import (C, Copy, "fusecraft_dir_copy");
   procedure Close (Handle : System.Address);
   pragma Import (C, Close, "fusecraft_dir_close");
   procedure Free is new Ada.Unchecked_Deallocation (String, String_Access);
   function Current_Directory return String is
   begin
      return GNAT.Directory_Operations.Get_Current_Dir;
   end Current_Directory;
   function Simple_Name (Directory_Entry : Directory_Entry_Type) return String is
   begin
      if Directory_Entry.Name = null then
         raise Ada.IO_Exceptions.Use_Error;
      end if;
      return Directory_Entry.Name.all;
   end Simple_Name;
   procedure Search
     (Directory : String; Pattern : String;
      Filter : Filter_Type := (others => True);
      Process : not null access procedure (Directory_Entry : Directory_Entry_Type))
   is
      D : constant String := Directory & ASCII.NUL;
      P : constant String := Pattern & ASCII.NUL;
      Mask : Integer := 0;
      Handle : System.Address;
      Item : Directory_Entry_Type;
      Size : Integer;
   begin
      for Kind in File_Kind loop
         if Filter (Kind) then
            Mask := Mask + 2 ** File_Kind'Pos (Kind);
         end if;
      end loop;
      Handle := Open (D'Address, P'Address, Mask);
      if Handle = System.Null_Address then
         raise Ada.IO_Exceptions.Use_Error;
      end if;
      begin
         loop
            Size := Next (Handle);
            exit when Size = -1;
            if Size < 0 then
               raise Ada.IO_Exceptions.Use_Error;
            end if;
            Item.Name := new String (1 .. Size);
            Copy (Handle, Item.Name.all'Address);
            Process (Item);
            Free (Item.Name);
         end loop;
      end;
      Close (Handle);
   end Search;
end Ada.Directories;
