--  SPDX-License-Identifier: BSD-2-Clause
package Ada.Directories is
   type File_Kind is (Directory, Ordinary_File, Special_File);
   type Filter_Type is array (File_Kind) of Boolean;
   type Directory_Entry_Type is limited private;
   function Current_Directory return String;
   function Simple_Name (Directory_Entry : Directory_Entry_Type) return String;
   procedure Search
     (Directory : String; Pattern : String;
      Filter : Filter_Type := (others => True);
      Process : not null access procedure (Directory_Entry : Directory_Entry_Type));
private
   type String_Access is access String;
   type Directory_Entry_Type is limited record
      Name : String_Access;
   end record;
end Ada.Directories;
