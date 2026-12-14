--  SPDX-License-Identifier: BSD-2-Clause
package Ada.Command_Line is
   function Argument_Count return Natural;
   function Argument (Number : Positive) return String;
   function Command_Name return String;
   type Exit_Status is range 0 .. 255;
   Success : constant Exit_Status := 0;
   Failure : constant Exit_Status := 1;
   procedure Set_Exit_Status (Code : Exit_Status);
end Ada.Command_Line;
