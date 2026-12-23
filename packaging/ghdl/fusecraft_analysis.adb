--  SPDX-License-Identifier: BSD-2-Clause
with Ghdlmain; use Ghdlmain;
with Ghdllocal; use Ghdllocal;
with Types; use Types;

package body Fusecraft_Analysis is
   type Analyze_Command is new Command_Lib with null record;
   overriding function Decode_Command
     (Cmd : Analyze_Command; Name : String) return Boolean;
   overriding function Get_Short_Help
     (Cmd : Analyze_Command) return String;
   overriding procedure Perform_Action
     (Cmd : in out Analyze_Command; Args : String_Acc_Array;
      Success : out Boolean);

   function Decode_Command
     (Cmd : Analyze_Command; Name : String) return Boolean
   is
      pragma Unreferenced (Cmd);
   begin
      return Name = "-a" or else Name = "analyze";
   end Decode_Command;

   function Get_Short_Help (Cmd : Analyze_Command) return String is
      pragma Unreferenced (Cmd);
   begin
      return "analyze [OPTIONS] FILE..." & ASCII.LF
        & "  Analyze VHDL into a work library for synthesis";
   end Get_Short_Help;

   procedure Perform_Action
     (Cmd : in out Analyze_Command; Args : String_Acc_Array;
      Success : out Boolean)
   is
      pragma Unreferenced (Cmd);
      Failed : Boolean;
   begin
      Analyze_Files (Args, True, Failed);
      Success := not Failed;
   end Perform_Action;

   procedure Register is
   begin
      Register_Command (new Analyze_Command);
   end Register;
end Fusecraft_Analysis;
