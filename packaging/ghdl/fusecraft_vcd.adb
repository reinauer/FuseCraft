--  SPDX-License-Identifier: BSD-2-Clause
--  A four-state value change dump (IEEE 1364) for GHDL's interpreter.
--
--  GHDL's own VCD and GHW writers find signals through the run-time type
--  information that its code generators emit, which the interpreter does
--  not have.  This writer reads the interpreter's elaborated signal table
--  instead: the signals and ports of the design hierarchy and of packages.
--  Bit, boolean, std_ulogic, other enumeration, integer, physical and real
--  scalars, bit and std_ulogic vectors are dumped; records and arrays of
--  them element by element.  The values that changed are written at the
--  end of each time step.
with Types; use Types;
with Name_Table;
with Files_Map;
with Tables;
with Version;
with Vhdl.Nodes; use Vhdl.Nodes;
with Vhdl.Utils;
with Vhdl.Std_Package;
with Elab.Memtype; use Elab.Memtype;
with Elab.Vhdl_Objtypes; use Elab.Vhdl_Objtypes;
with Elab.Vhdl_Values; use Elab.Vhdl_Values;
with Elab.Vhdl_Context; use Elab.Vhdl_Context;
with Simul.Vhdl_Elab; use Simul.Vhdl_Elab;
with Simul.Vhdl_Simul;
with Grt.Types; use Grt.Types;
with Grt.Vhdl_Types; use Grt.Vhdl_Types;
with Grt.Signals; use Grt.Signals;
with Grt.Stdio; use Grt.Stdio;
with Grt.Astdio; use Grt.Astdio;
with Grt.Hooks; use Grt.Hooks;
with Grt.Options;
with Grt.Errors;
with Grt.Fcvt;

package body Fusecraft_Vcd is
   Filename : String_Access;
   Output : FILEs := NULL_Stream;

   type Var_Kind is
     (Var_Bit,       --  bit or boolean: 0 or 1
      Var_Logic,     --  std_ulogic: 0, 1, x or z
      Var_Bits,      --  vector of bits
      Var_Logics,    --  vector of std_ulogic
      Var_Unsigned,  --  other enumeration: its position, in binary
      Var_Signed,    --  integer or physical: two's complement
      Var_Real);

   --  A variable with its own identifier code.  A port that is the same
   --  simulator signal as its actual shares the actual's code.
   type Var_Type is record
      Kind : Var_Kind;
      --  Out ports show their driving value: their effective value need
      --  not be computed.
      Driving : Boolean;
      Sig : Memory_Ptr;
      --  Number of scalar signals.
      Count : Uns32;
      --  Number of bits.
      Width : Natural;
      --  The value last written, in History.
      Last : Natural;
      Last_Len : Natural;
      --  Previous variable that starts with the same signal.
      Same_First : Natural;
   end record;

   package Vars is new Tables
     (Table_Component_Type => Var_Type,
      Table_Index_Type => Natural,
      Table_Low_Bound => 1,
      Table_Initial => 64);

   package History is new Tables
     (Table_Component_Type => Character,
      Table_Index_Type => Natural,
      Table_Low_Bound => 1,
      Table_Initial => 1024);

   --  Room for a real value: Grt.Fcvt.Format_Image needs 24 characters.
   Real_Width : constant := 32;

   Buffer : String_Access;
   Max_Width : Natural := Real_Width;
   Dumped : Boolean := False;
   Time_Written : Boolean := False;
   Last_Time : Std_Time := 0;

   LF : constant Character := ASCII.LF;

   function Image (V : Int64) return String
   is
      S : constant String := Int64'Image (V);
   begin
      if S (S'First) = ' ' then
         return S (S'First + 1 .. S'Last);
      end if;
      return S;
   end Image;

   function Image (V : Natural) return String is
   begin
      return Image (Int64 (V));
   end Image;

   function To_Lower (C : Character) return Character is
   begin
      if C in 'A' .. 'Z' then
         return Character'Val (Character'Pos (C) + 32);
      end if;
      return C;
   end To_Lower;

   --  VCD references cannot contain spaces or control characters.
   function Clean (S : String) return String
   is
      Res : String (1 .. S'Length) := S;
   begin
      for I in Res'Range loop
         if Res (I) not in '!' .. '~' then
            Res (I) := '_';
         end if;
      end loop;
      return Res;
   end Clean;

   --  The identifier of N as the source writes it, else as GHDL stores it.
   function Name_Of (N : Node) return String
   is
      Stored : constant String := Name_Table.Image (Get_Identifier (N));
      Loc : constant Location_Type := Get_Location (N);
      File : Source_File_Entry;
      Pos : Source_Ptr;
      Buf : File_Buffer_Acc;
      Res : String (1 .. Stored'Length);
   begin
      if Loc = No_Location or else Loc = Vhdl.Std_Package.Std_Location then
         return Clean (Stored);
      end if;
      Files_Map.Location_To_File_Pos (Loc, File, Pos);
      if File = No_Source_File_Entry then
         return Clean (Stored);
      end if;
      Buf := Files_Map.Get_File_Source (File);
      if Buf = null then
         return Clean (Stored);
      end if;
      for I in Res'Range loop
         declare
            P : constant Source_Ptr := Pos + Source_Ptr (I - 1);
         begin
            if P > Buf'Last or else To_Lower (Buf (P))
              /= To_Lower (Stored (Stored'First + I - 1))
            then
               return Clean (Stored);
            end if;
            Res (I) := Buf (P);
         end;
      end loop;
      return Clean (Res);
   end Name_Of;

   --  Identifier codes: base 94 numbers of printable characters.
   function Code (N : Positive) return String
   is
      Res : String (1 .. 8);
      First : Positive := Res'Last + 1;
      V : Natural := N - 1;
   begin
      loop
         First := First - 1;
         Res (First) := Character'Val (33 + V mod 94);
         V := V / 94;
         exit when V = 0;
      end loop;
      return Res (First .. Res'Last);
   end Code;

   function Option (Opt : String) return Boolean
   is
      Prefix : constant String := "--vcd=";
   begin
      if Opt'Length > Prefix'Length
        and then Opt (Opt'First .. Opt'First + Prefix'Length - 1) = Prefix
      then
         Filename :=
           new String'(Opt (Opt'First + Prefix'Length .. Opt'Last));
         return True;
      end if;
      return False;
   end Option;

   procedure Help is
   begin
      Put_Line (" --vcd=FILENAME     dump signal values into a VCD file");
   end Help;

   --  Called after the options are decoded.
   procedure Init
   is
      Mode : constant String := "wb" & ASCII.NUL;
   begin
      if Filename = null then
         return;
      end if;
      declare
         Name : constant String := Filename.all & ASCII.NUL;
      begin
         Output := fopen (Name'Address, Mode'Address);
      end;
      if Output = NULL_Stream then
         Grt.Errors.Error_S ("vcd: cannot open ");
         Grt.Errors.Error_E (Filename.all);
      end if;
   end Init;

   --  Scopes.

   Max_Depth : constant := 256;
   type Inst_Array is array (1 .. Max_Depth) of Synth_Instance_Acc;
   Open : Inst_Array;
   Open_Depth : Natural := 0;

   --  Generate statements are named by their bodies and component
   --  declarations by their instances.
   function Has_Scope (Inst : Synth_Instance_Acc) return Boolean is
   begin
      case Get_Kind (Get_Source_Scope (Inst)) is
         when Iir_Kind_Architecture_Body
           | Iir_Kind_Block_Statement
           | Iir_Kind_Generate_Statement_Body
           | Iir_Kind_Package_Declaration
           | Iir_Kind_Package_Instantiation_Declaration =>
            return True;
         when others =>
            return False;
      end case;
   end Has_Scope;

   function Scope_Name (Inst : Synth_Instance_Acc) return String
   is
      Src : constant Node := Get_Source_Scope (Inst);
   begin
      case Get_Kind (Src) is
         when Iir_Kind_Architecture_Body =>
            declare
               Stmt : constant Node := Get_Statement_Scope (Inst);
            begin
               if Get_Instance_Parent (Inst) = Root_Instance
                 or else Stmt = Null_Node
               then
                  return Name_Of (Vhdl.Utils.Get_Entity (Src));
               end if;
               return Name_Of (Stmt);
            end;
         when Iir_Kind_Generate_Statement_Body =>
            declare
               Gen : constant Node := Get_Parent (Src);
            begin
               if Get_Kind (Gen) = Iir_Kind_For_Generate_Statement then
                  return Name_Of (Gen) & '(' & Image
                    (Read_Discrete
                       (Get_Value (Inst, Get_Parameter_Specification (Gen))))
                    & ')';
               end if;
               return Name_Of (Gen);
            end;
         when others =>
            return Name_Of (Src);
      end case;
   end Scope_Name;

   --  True for an instance inside a library package.
   function In_Package (Inst : Synth_Instance_Acc) return Boolean
   is
      Top : Synth_Instance_Acc := Inst;
   begin
      while Get_Instance_Parent (Top) /= null
        and then Get_Instance_Parent (Top) /= Root_Instance
      loop
         Top := Get_Instance_Parent (Top);
      end loop;
      return Get_Kind (Get_Source_Scope (Top))
        in Iir_Kind_Package_Declaration
         | Iir_Kind_Package_Instantiation_Declaration;
   end In_Package;

   --  Close and open scopes to reach the one of INST.
   procedure Enter (Inst : Synth_Instance_Acc; Ok : out Boolean)
   is
      --  From INST outwards.
      Chain : Inst_Array;
      Depth : Natural := 0;
      Common : Natural := 0;
      P : Synth_Instance_Acc := Inst;
   begin
      Ok := False;
      while P /= null and then P /= Root_Instance loop
         if Has_Scope (P) then
            if Depth = Max_Depth then
               return;
            end if;
            Depth := Depth + 1;
            Chain (Depth) := P;
         end if;
         P := Get_Instance_Parent (P);
      end loop;
      while Common < Open_Depth and then Common < Depth
        and then Open (Common + 1) = Chain (Depth - Common)
      loop
         Common := Common + 1;
      end loop;
      while Open_Depth > Common loop
         Put (Output, "$upscope $end" & LF);
         Open_Depth := Open_Depth - 1;
      end loop;
      for I in Common + 1 .. Depth loop
         Open (I) := Chain (Depth - I + 1);
         Put (Output, "$scope module " & Scope_Name (Open (I)) & " $end" & LF);
      end loop;
      Open_Depth := Depth;
      Ok := True;
   end Enter;

   --  Variables.

   function Signal_At (Base : Memory_Ptr; Idx : Uns32) return Ghdl_Signal_Ptr
   is
      use Simul.Vhdl_Simul;
   begin
      return Read_Sig (Sig_Index (Base, Idx));
   end Signal_At;

   function Same_Signals (V : Var_Type; Sig : Memory_Ptr) return Boolean is
   begin
      for I in 0 .. V.Count - 1 loop
         if Signal_At (V.Sig, I) /= Signal_At (Sig, I) then
            return False;
         end if;
      end loop;
      return True;
   end Same_Signals;

   procedure Add_Var (Sig : Memory_Ptr;
                      Kind : Var_Kind;
                      Count : Uns32;
                      Width : Natural;
                      Driving : Boolean;
                      Declaration : String;
                      Name : String)
   is
      First : constant Ghdl_Signal_Ptr := Signal_At (Sig, 0);
      Previous : Natural := Natural (First.Dump_Table_Idx);
      Idx : Natural;
      Owner : Natural := 0;
   begin
      --  While the header is written, Dump_Table_Idx of a signal is the
      --  last variable that starts with it.
      if Previous > Vars.Last then
         Previous := 0;
      end if;
      Idx := Previous;
      while Idx /= 0 loop
         declare
            V : Var_Type renames Vars.Table (Idx);
         begin
            if V.Kind = Kind and then V.Count = Count
              and then V.Width = Width and then V.Driving = Driving
              and then Same_Signals (V, Sig)
            then
               Owner := Idx;
               exit;
            end if;
            Idx := V.Same_First;
         end;
      end loop;
      if Owner = 0 then
         declare
            Room : constant Natural :=
              (if Kind = Var_Real then Real_Width else Width);
            Last : constant Natural := History.Allocate (Room);
         begin
            Vars.Append ((Kind => Kind,
                          Driving => Driving,
                          Sig => Sig,
                          Count => Count,
                          Width => Width,
                          Last => Last,
                          Last_Len => 0,
                          Same_First => Previous));
            Owner := Vars.Last;
            First.Dump_Table_Idx := Dump_Table_Index (Owner);
            Max_Width := Natural'Max (Max_Width, Room);
         end;
      end if;
      Put (Output, "$var " & Declaration & ' ' & Code (Owner) & ' ' & Name
             & " $end" & LF);
   end Add_Var;

   --  Bits for the values 0 .. N.
   function Bits (N : Natural) return Natural
   is
      Res : Natural := 1;
      Limit : Int64 := 2;
   begin
      while Limit <= Int64 (N) loop
         Res := Res + 1;
         Limit := Limit * 2;
      end loop;
      return Res;
   end Bits;

   procedure Add_Signal (Sig : Memory_Ptr;
                         Typ : Type_Acc;
                         Decl_Type : Node;
                         Name : String;
                         Driving : Boolean) is
   begin
      case Typ.Kind is
         when Type_Bit =>
            Add_Var (Sig, Var_Bit, 1, 1, Driving, "reg 1", Name);
         when Type_Logic =>
            Add_Var (Sig, Var_Logic, 1, 1, Driving, "reg 1", Name);
         when Type_Discrete =>
            declare
               Base : constant Node := Vhdl.Utils.Get_Base_Type (Decl_Type);
               Width : Natural;
            begin
               if Get_Kind (Base) = Iir_Kind_Enumeration_Type_Definition then
                  Width := Bits
                    (Flist_Last (Get_Enumeration_Literal_List (Base)));
                  Add_Var (Sig, Var_Unsigned, 1, Width, Driving,
                           "reg " & Image (Width), Name);
               else
                  Width := Natural (Typ.Sz) * 8;
                  Add_Var (Sig, Var_Signed, 1, Width, Driving,
                           "integer " & Image (Width), Name);
               end if;
            end;
         when Type_Float =>
            Add_Var (Sig, Var_Real, 1, 64, Driving, "real 64", Name);
         when Type_Vector =>
            if Typ.Abound.Len = 0 then
               return;
            end if;
            Add_Var (Sig,
                     (if Typ.Arr_El.Kind = Type_Logic
                      then Var_Logics else Var_Bits),
                     Typ.Abound.Len, Natural (Typ.Abound.Len), Driving,
                     "reg " & Image (Natural (Typ.Abound.Len)),
                     Name & " [" & Image (Int64 (Typ.Abound.Left)) & ':'
                       & Image (Int64 (Typ.Abound.Right)) & ']');
         when Type_Array =>
            declare
               El_Type : constant Node :=
                 (if Typ.Alast then Get_Element_Subtype (Decl_Type)
                  else Decl_Type);
               Index : Int64;
            begin
               for I in 1 .. Typ.Abound.Len loop
                  case Typ.Abound.Dir is
                     when Dir_To =>
                        Index := Int64 (Typ.Abound.Left) + Int64 (I - 1);
                     when Dir_Downto =>
                        Index := Int64 (Typ.Abound.Left) - Int64 (I - 1);
                  end case;
                  Add_Signal (Simul.Vhdl_Simul.Sig_Index
                                (Sig, (I - 1) * Typ.Arr_El.W),
                              Typ.Arr_El, El_Type,
                              Name & '(' & Image (Index) & ')', Driving);
               end loop;
            end;
         when Type_Record =>
            declare
               List : constant Node_Flist :=
                 Get_Elements_Declaration_List (Decl_Type);
               El : Node;
            begin
               for I in Typ.Rec.E'Range loop
                  El := Get_Nth_Element (List, Natural (I - 1));
                  Add_Signal (Simul.Vhdl_Simul.Sig_Index
                                (Sig, Typ.Rec.E (I).Offs.Net_Off),
                              Typ.Rec.E (I).Typ, Get_Type (El),
                              Name & '.' & Name_Of (El), Driving);
               end loop;
            end;
         when others =>
            Put (Output, "$comment " & Name & " is not dumped $end" & LF);
      end case;
   end Add_Signal;

   procedure Add_Entry (S : Signal_Entry)
   is
      Driving : Boolean;
      Ok : Boolean;
   begin
      if S.Sig = null or else S.Typ = null then
         return;
      end if;
      --  The ports of a component declaration repeat those of the entity
      --  that it instantiates.
      if Get_Kind (Get_Source_Scope (S.Inst)) = Iir_Kind_Component_Declaration
      then
         return;
      end if;
      case Get_Kind (S.Decl) is
         when Iir_Kind_Signal_Declaration =>
            Driving := False;
         when Iir_Kind_Interface_Signal_Declaration =>
            Driving := Get_Mode (S.Decl) = Iir_Out_Mode;
         when others =>
            return;
      end case;
      Enter (S.Inst, Ok);
      if Ok then
         Add_Signal (S.Sig, S.Typ, Get_Type (S.Decl), Name_Of (S.Decl),
                     Driving);
      end if;
   end Add_Entry;

   --  Values.

   function Value_Of (Sig : Ghdl_Signal_Ptr; Driving : Boolean)
                     return Value_Union is
   begin
      if Driving then
         return Sig.Driving_Value;
      end if;
      return Read_Value (Sig.Value_Ptr, Sig.Mode);
   end Value_Of;

   function To_U64 (V : Value_Union; Mode : Mode_Type) return Ghdl_U64 is
   begin
      case Mode is
         when Mode_B1 =>
            return Ghdl_B1'Pos (V.B1);
         when Mode_E8 =>
            return Ghdl_U64 (V.E8);
         when Mode_E32 =>
            return Ghdl_U64 (V.E32);
         when Mode_I32 =>
            return To_Ghdl_U64 (Ghdl_I64 (V.I32));
         when Mode_I64 =>
            return To_Ghdl_U64 (V.I64);
         when Mode_F64 =>
            return 0;
      end case;
   end To_U64;

   --  std_ulogic in four states: U X 0 1 Z W L H -.
   type Logic_Map_Type is array (Ghdl_E8 range 0 .. 8) of Character;
   Logic_Map : constant Logic_Map_Type := "xx01zx01x";

   function Logic_Char (Sig : Ghdl_Signal_Ptr; Driving : Boolean)
                       return Character
   is
      V : constant Ghdl_E8 := Value_Of (Sig, Driving).E8;
   begin
      if V > 8 then
         return 'x';
      end if;
      return Logic_Map (V);
   end Logic_Char;

   function Bit_Char (Sig : Ghdl_Signal_Ptr; Driving : Boolean)
                     return Character is
   begin
      if To_U64 (Value_Of (Sig, Driving), Sig.Mode) mod 2 = 0 then
         return '0';
      end if;
      return '1';
   end Bit_Char;

   --  The value of V in Buffer (1 .. Len).
   procedure Format (V : Var_Type; Len : out Natural)
   is
      Sig : Ghdl_Signal_Ptr;
   begin
      case V.Kind is
         when Var_Bit =>
            Buffer (1) := Bit_Char (Signal_At (V.Sig, 0), V.Driving);
            Len := 1;
         when Var_Logic =>
            Buffer (1) := Logic_Char (Signal_At (V.Sig, 0), V.Driving);
            Len := 1;
         when Var_Bits =>
            for I in 1 .. V.Count loop
               Buffer (Positive (I)) :=
                 Bit_Char (Signal_At (V.Sig, I - 1), V.Driving);
            end loop;
            Len := Natural (V.Count);
         when Var_Logics =>
            for I in 1 .. V.Count loop
               Buffer (Positive (I)) :=
                 Logic_Char (Signal_At (V.Sig, I - 1), V.Driving);
            end loop;
            Len := Natural (V.Count);
         when Var_Unsigned
           | Var_Signed =>
            Sig := Signal_At (V.Sig, 0);
            declare
               U : Ghdl_U64 := To_U64 (Value_Of (Sig, V.Driving), Sig.Mode);
            begin
               for K in reverse 1 .. V.Width loop
                  if U mod 2 = 0 then
                     Buffer (K) := '0';
                  else
                     Buffer (K) := '1';
                  end if;
                  U := U / 2;
               end loop;
            end;
            Len := V.Width;
         when Var_Real =>
            Sig := Signal_At (V.Sig, 0);
            Grt.Fcvt.Format_Image
              (Buffer (1 .. Real_Width), Len, Value_Of (Sig, V.Driving).F64);
      end case;
   end Format;

   procedure Write_Time is
   begin
      Put (Output, '#');
      Put_I64 (Output, Ghdl_I64 (Current_Time));
      Put (Output, LF);
      Last_Time := Current_Time;
      Time_Written := True;
   end Write_Time;

   --  Write the variables whose value differs from the one last written.
   procedure Write_Changes
   is
      Len : Natural;
      Same : Boolean;
   begin
      for I in Vars.First .. Vars.Last loop
         Format (Vars.Table (I), Len);
         declare
            V : Var_Type renames Vars.Table (I);
         begin
            Same := Len = V.Last_Len;
            if Same then
               for K in 1 .. Len loop
                  if History.Table (V.Last + K - 1) /= Buffer (K) then
                     Same := False;
                     exit;
                  end if;
               end loop;
            end if;
            if not Same then
               if not Time_Written or else Last_Time /= Current_Time then
                  Write_Time;
               end if;
               for K in 1 .. Len loop
                  History.Table (V.Last + K - 1) := Buffer (K);
               end loop;
               V.Last_Len := Len;
               case V.Kind is
                  when Var_Bit
                    | Var_Logic =>
                     Put (Output, Buffer (1));
                  when Var_Real =>
                     Put (Output, 'r' & Buffer (1 .. Len) & ' ');
                  when others =>
                     Put (Output, 'b' & Buffer (1 .. Len) & ' ');
               end case;
               Put (Output, Code (I) & LF);
            end if;
         end;
      end loop;
   end Write_Changes;

   --  Called after each time step.
   procedure Cycle is
   begin
      if not Dumped then
         Write_Time;
         Put (Output, "$dumpvars" & LF);
         Write_Changes;
         Put (Output, "$end" & LF);
         Dumped := True;
      else
         Write_Changes;
      end if;
   end Cycle;

   --  Called after elaboration: write the header.
   procedure Start
   is
      type Unit_Array is array (Grt.Options.Natural_Time_Scale)
        of String (1 .. 2);
      Units : constant Unit_Array := ("s ", "ms", "us", "ns", "ps", "fs");
      Unit : constant String :=
        Units (Grt.Options.Time_Resolution_Scale);
   begin
      if Output = NULL_Stream then
         return;
      end if;
      Put (Output, "$version GHDL " & Version.Ghdl_Ver
             & " (interpretation) $end" & LF);
      Put (Output, "$timescale 1 "
             & Unit (1 .. (if Unit (2) = ' ' then 1 else 2)) & " $end" & LF);
      --  Library packages first, then the design hierarchy.
      for Packages in reverse Boolean loop
         for I in Signals_Table.First .. Signals_Table.Last loop
            declare
               S : Signal_Entry renames Signals_Table.Table (I);
            begin
               if S.Kind = Signal_User and then S.Inst /= null
                 and then In_Package (S.Inst) = Packages
               then
                  Add_Entry (S);
               end if;
            end;
         end loop;
      end loop;
      while Open_Depth > 0 loop
         Put (Output, "$upscope $end" & LF);
         Open_Depth := Open_Depth - 1;
      end loop;
      Put (Output, "$enddefinitions $end" & LF);
      for I in Vars.First .. Vars.Last loop
         Signal_At (Vars.Table (I).Sig, 0).Dump_Table_Idx := 0;
      end loop;
      Buffer := new String (1 .. Max_Width);
      Register_Cycle_Hook (Cycle'Access);
   end Start;

   --  Called at the end of the run, which may stop within a time step.
   procedure Finish is
   begin
      if Output = NULL_Stream then
         return;
      end if;
      if Buffer /= null and then Current_Time /= Std_Time'Last then
         Cycle;
         if Last_Time /= Current_Time then
            Write_Time;
         end if;
      end if;
      fclose (Output);
      Output := NULL_Stream;
   end Finish;

   Vcd_Hooks : aliased constant Hooks_Type :=
     (Desc => new String'("vcd: dump signal values into a VCD file"),
      Option => Option'Access,
      Help => Help'Access,
      Init => Init'Access,
      Start => Start'Access,
      Finish => Finish'Access);

   procedure Register is
   begin
      Register_Hooks (Vcd_Hooks'Access);
   end Register;
end Fusecraft_Vcd;
