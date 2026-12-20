--  SPDX-License-Identifier: BSD-2-Clause
--  Register upstream analysis, simulation by interpretation and synthesis.
--  The simulator needs no code generator, compiler or linker at run time.
with Ghdlmain;
with Ghdllocal;
with Ghdlprint;
with Ghdlsimul;
with Ghdlsynth;
with Lincupl_Analysis;
with Lincupl_Vcd;

procedure Lincupl_Ghdl_Native is
begin
   Ghdlmain.Version_String :=
     new String'("analysis, simulation (interpretation) and synthesis");
   --  Registered first, so that -a keeps analyzing every file and reporting
   --  each one's diagnostics, as the synthesis flow expects.
   Lincupl_Analysis.Register;
   Ghdlsimul.Register_Commands;
   --  --vcd=FILE for -r and --elab-run.
   Lincupl_Vcd.Register;
   Ghdlsynth.Register_Commands;
   Ghdllocal.Register_Commands;
   Ghdlprint.Register_Commands;
   Ghdlmain.Register_Commands;
   Ghdlmain.Main;
end Lincupl_Ghdl_Native;
