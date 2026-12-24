--  SPDX-License-Identifier: BSD-2-Clause
--  Preserve port identities that normalized Verilog vectors cannot express.
with Errorout;
with Name_Table;
with Outputs; use Outputs;
with Types; use Types;
with Vhdl.Nodes; use Vhdl.Nodes;
with Elab.Vhdl_Context; use Elab.Vhdl_Context;
with Elab.Vhdl_Objtypes; use Elab.Vhdl_Objtypes;

package body Fusecraft_Ports is
   function Basic_Identifier (Name : String) return Boolean is
   begin
      if Name'Length = 0 or else Name (Name'First) not in 'a' .. 'z'
        or else Name (Name'Last) = '_'
      then
         return False;
      end if;
      for I in Name'Range loop
         if Name (I) not in 'a' .. 'z' and then Name (I) not in '0' .. '9'
           and then Name (I) /= '_'
         then
            return False;
         end if;
         if I > Name'First and then Name (I) = '_'
           and then Name (I - 1) = '_'
         then
            return False;
         end if;
      end loop;
      return True;
   end Basic_Identifier;

   function Bit_Type (Typ : Type_Acc) return Boolean is
   begin
      return Typ /= null and then Typ.Kind in Type_All_Discrete
        and then Typ.W = 1;
   end Bit_Type;

   function Supported_Type (Typ : Type_Acc) return Boolean is
   begin
      return Bit_Type (Typ) or else
        (Typ /= null and then Typ.Kind in Type_Vector | Type_Array
         and then Typ.Alast and then Typ.Abound.Len > 0
         and then Bit_Type (Typ.Arr_El));
   end Supported_Type;

   procedure Write
     (Entity : Node; Instance : Synth_Instance_Acc;
      Filename : String_Acc; Success : out Boolean)
   is
      Port : Node;
      Typ : Type_Acc;
   begin
      Success := False;
      if not Basic_Identifier (Name_Table.Image (Get_Identifier (Entity))) then
         Errorout.Error_Msg_Option
           ("VHDL top entity must use a basic identifier");
         return;
      end if;
      Port := Get_Port_Chain (Entity);
      while Port /= Null_Node loop
         if Get_Kind (Port) /= Iir_Kind_Interface_Signal_Declaration
           or else not Basic_Identifier
             (Name_Table.Image (Get_Identifier (Port)))
         then
            Errorout.Error_Msg_Option
              ("VHDL ports must use basic signal identifiers");
            return;
         end if;
         Typ := Get_Subtype_Object (Instance, Get_Type (Port));
         if not Supported_Type (Typ) then
            Errorout.Error_Msg_Option
              ("unsupported VHDL port type for "
               & Name_Table.Image (Get_Identifier (Port))
               & ": expected a bit or a one-dimensional bit vector");
            return;
         end if;
         case Get_Mode (Port) is
            when Iir_In_Mode | Iir_Out_Mode | Iir_Inout_Mode
              | Iir_Buffer_Mode => null;
            when others =>
               Errorout.Error_Msg_Option
                 ("unsupported VHDL port mode for "
                  & Name_Table.Image (Get_Identifier (Port)));
               return;
         end case;
         Port := Get_Chain (Port);
      end loop;
      if not Open_File (Filename) then
         Errorout.Error_Msg_Option
           ("cannot open VHDL port metadata '" & Filename.all & "'");
         return;
      end if;
      Wr_Line ("FUSECRAFT_VHDL_PORTS" & ASCII.HT & "1");
      Wr_Line ("TOP" & ASCII.HT
               & Name_Table.Image (Get_Identifier (Entity)));
      Port := Get_Port_Chain (Entity);
      while Port /= Null_Node loop
         Typ := Get_Subtype_Object (Instance, Get_Type (Port));
         Wr ("PORT" & ASCII.HT
              & Name_Table.Image (Get_Identifier (Port)) & ASCII.HT);
         case Get_Mode (Port) is
            when Iir_In_Mode => Wr ("input");
            when Iir_Out_Mode | Iir_Buffer_Mode => Wr ("output");
            when Iir_Inout_Mode => Wr ("inout");
            when others => raise Internal_Error;
         end case;
         if Bit_Type (Typ) then
            Wr_Line (ASCII.HT & "scalar" & ASCII.HT & "0" & ASCII.HT & "0");
         else
            Wr (ASCII.HT & "vector" & ASCII.HT);
            Wr_Int32 (Typ.Abound.Left);
            Wr (ASCII.HT);
            Wr_Int32 (Typ.Abound.Right);
            Wr_Line;
         end if;
         Port := Get_Chain (Port);
      end loop;
      Close;
      Success := True;
   end Write;
end Fusecraft_Ports;
