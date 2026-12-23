--  SPDX-License-Identifier: BSD-2-Clause
--  GHDL filesystem operations backed by the worker's POSIX-compatible libc.
with Interfaces;
with Simple_IO;

package body Filesystem is
   use type GNAT.OS_Lib.File_Descriptor;
   use type Interfaces.Integer_64;

   function C_Open (Name : System.Address; Writing : Integer) return Integer;
   pragma Import (C, C_Open, "fusecraft_fs_open");
   function C_Close (Fd : Integer) return Integer;
   pragma Import (C, C_Close, "fusecraft_fs_close");
   function C_Length (Fd : Integer) return Integer;
   pragma Import (C, C_Length, "fusecraft_fs_length");
   function C_Read
     (Fd : Integer; Buffer : System.Address; Length : Natural) return Integer;
   pragma Import (C, C_Read, "fusecraft_fs_read");
   function C_Write
     (Fd : Integer; Buffer : System.Address; Length : Natural) return Integer;
   pragma Import (C, C_Write, "fusecraft_fs_write");
   function C_Kind (Name : System.Address; Kind : Integer) return Integer;
   pragma Import (C, C_Kind, "fusecraft_fs_kind");
   function C_Mtime (Name : System.Address) return Interfaces.Integer_64;
   pragma Import (C, C_Mtime, "fusecraft_fs_mtime");
   function C_Getcwd return Thin_String_Ptr;
   pragma Import (C, C_Getcwd, "fusecraft_fs_getcwd");
   procedure C_Free (Value : Thin_String_Ptr);
   pragma Import (C, C_Free, "fusecraft_fs_free");
   function C_Delete (Name : System.Address) return Integer;
   pragma Import (C, C_Delete, "fusecraft_fs_delete");
   function C_Rename (Before, After : System.Address) return Integer;
   pragma Import (C, C_Rename, "fusecraft_fs_rename");
   function C_Now
     (Year, Month, Day, Seconds, Milliseconds : out Integer) return Integer;
   pragma Import (C, C_Now, "fusecraft_fs_now");
   function C_Getenv (Name : System.Address) return Thin_String_Ptr;
   pragma Import (C, C_Getenv, "getenv");
   function C_Locate (Name : System.Address) return Thin_String_Ptr;
   pragma Import (C, C_Locate, "fusecraft_fs_locate");
   function Strlen (Value : Thin_String_Ptr) return Natural;
   pragma Import (C, Strlen, "strlen");

   function ">" (L, R : OS_Time_T) return Boolean is
   begin
      return Interfaces.Integer_64 (L) > Interfaces.Integer_64 (R);
   end ">";

   function Get_Current_Directory return String is
      Value : constant Thin_String_Ptr := C_Getcwd;
   begin
      if Value = null then
         raise Program_Error with "cannot obtain GHDL working directory";
      end if;
      declare
         Result : constant String := Value (1 .. Strlen (Value));
      begin
         C_Free (Value);
         return Result;
      end;
   end Get_Current_Directory;

   function Get_Directory_Separator return Character is
   begin
      return '/';
   end Get_Directory_Separator;

   function Is_Absolute_Path (Filename : String) return Boolean is
   begin
      return Filename'Length > 0 and then Filename (Filename'First) = '/';
   end Is_Absolute_Path;

   function Check_Kind (Filename : String; Kind : Integer) return Boolean is
      Name : constant String := Filename & ASCII.NUL;
   begin
      return C_Kind (Name'Address, Kind) /= 0;
   end Check_Kind;

   function Is_Directory (Filename : String) return Boolean is
   begin
      return Check_Kind (Filename, 1);
   end Is_Directory;

   function Is_Regular_File (Filename : String) return Boolean is
   begin
      return Check_Kind (Filename, 0);
   end Is_Regular_File;

   function Is_Executable_File (Filename : String) return Boolean is
   begin
      return Check_Kind (Filename, 2);
   end Is_Executable_File;

   procedure Delete_File (Filename : String; Success : out Boolean) is
      Name : constant String := Filename & ASCII.NUL;
   begin
      Success := C_Delete (Name'Address) = 0;
   end Delete_File;

   procedure Rename_File (Old_Filename : String;
                          New_Filename : String;
                          Success : out Boolean)
   is
      Before : constant String := Old_Filename & ASCII.NUL;
      After : constant String := New_Filename & ASCII.NUL;
   begin
      Success := C_Rename (Before'Address, After'Address) = 0;
   end Rename_File;

   function Get_File_Modification_Time (Filename : String) return OS_Time_T is
      Name : constant String := Filename & ASCII.NUL;
   begin
      return OS_Time_T (C_Mtime (Name'Address));
   end Get_File_Modification_Time;

   procedure Split_Now_Utc (Year : out Year_Range;
                            Month : out Month_Range;
                            Day : out Day_Range;
                            Sec : out Sec_Range;
                            Ms : out Ms_Range)
   is
      Y, M, D, S, F : Integer;
   begin
      if C_Now (Y, M, D, S, F) /= 0 then
         raise Program_Error with "cannot obtain GHDL UTC clock";
      end if;
      Year := Year_Range (Y);
      Month := Month_Range (M);
      Day := Day_Range (D);
      Sec := Sec_Range (S);
      Ms := Ms_Range (F);
   end Split_Now_Utc;

   procedure Open_Read (Fd : out File_Descriptor; Filename : String) is
      Name : constant String := Filename & ASCII.NUL;
   begin
      Fd.Fd := GNAT.OS_Lib.File_Descriptor (C_Open (Name'Address, 0));
      Fd.Error := Fd.Fd = GNAT.OS_Lib.Invalid_FD;
   end Open_Read;

   procedure Open_Write (Fd : out File_Descriptor; Filename : String) is
      Name : constant String := Filename & ASCII.NUL;
   begin
      Fd.Fd := GNAT.OS_Lib.File_Descriptor (C_Open (Name'Address, 1));
      Fd.Error := Fd.Fd = GNAT.OS_Lib.Invalid_FD;
   end Open_Write;

   procedure Close (Fd : in out File_Descriptor) is
   begin
      if Fd.Fd /= GNAT.OS_Lib.Invalid_FD
        and then C_Close (Integer (Fd.Fd)) /= 0
      then
         Fd.Error := True;
      end if;
      Fd.Fd := GNAT.OS_Lib.Invalid_FD;
   end Close;

   function File_Length (Fd : File_Descriptor) return Long_Integer is
   begin
      return Long_Integer (C_Length (Integer (Fd.Fd)));
   end File_Length;

   function Is_Error (Fd : File_Descriptor) return Boolean is
   begin
      return Fd.Error;
   end Is_Error;

   procedure Read (Fd : in out File_Descriptor;
                   Buffer : System.Address;
                   Length : Long_Integer) is
   begin
      if Length < 0 or else
        C_Read (Integer (Fd.Fd), Buffer, Natural (Length)) /= 0
      then
         Fd.Error := True;
      end if;
   end Read;

   procedure Write (Fd : in out File_Descriptor;
                    Buffer : System.Address;
                    Length : Long_Integer) is
   begin
      if Length < 0 or else
        C_Write (Integer (Fd.Fd), Buffer, Natural (Length)) /= 0
      then
         Fd.Error := True;
      end if;
   end Write;

   function Spawn (Command : String; Args : String_Acc_Array) return Integer is
      pragma Unreferenced (Args);
   begin
      Simple_IO.Put_Line_Err
        ("GHDL: subprocess execution is unavailable in the browser: " & Command);
      return -1;
   end Spawn;

   function Getenv (Name : String) return String_Acc is
      Key : constant String := Name & ASCII.NUL;
      Value : constant Thin_String_Ptr := C_Getenv (Key'Address);
   begin
      if Value = null then
         return null;
      end if;
      return new String'(Value (1 .. Strlen (Value)));
   end Getenv;

   function Locate_Executable_On_Path (Command : String) return String_Acc is
      Name : constant String := Command & ASCII.NUL;
      Value : constant Thin_String_Ptr := C_Locate (Name'Address);
   begin
      if Value = null then
         return null;
      end if;
      declare
         Result : constant String_Acc := new String'(Value (1 .. Strlen (Value)));
      begin
         C_Free (Value);
         return Result;
      end;
   end Locate_Executable_On_Path;
end Filesystem;
