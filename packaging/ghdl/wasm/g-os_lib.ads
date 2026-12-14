--  SPDX-License-Identifier: BSD-2-Clause
--  OS scalar types used by GHDL's browser filesystem interface.
with Interfaces;

package GNAT.OS_Lib is
   type OS_Time is new Interfaces.Integer_64;
   Invalid_Time : constant OS_Time := OS_Time'First;
   type File_Descriptor is new Integer;
   Invalid_FD : constant File_Descriptor := -1;
   Directory_Separator : constant Character := '/';
   Path_Separator : constant Character := ':';
end GNAT.OS_Lib;
