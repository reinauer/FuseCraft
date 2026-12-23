--  SPDX-License-Identifier: BSD-2-Clause
--  Register upstream analysis and synthesis without a simulation backend.
with Ghdlmain;
with Ghdllocal;
with Ghdlprint;
with Ghdlsynth;
with Fusecraft_Analysis;

procedure Fusecraft_Ghdl is
begin
   Ghdlmain.Version_String := new String'("analysis and synthesis");
   Fusecraft_Analysis.Register;
   Ghdlsynth.Register_Commands;
   Ghdllocal.Register_Commands;
   Ghdlprint.Register_Commands;
   Ghdlmain.Register_Commands;
   Ghdlmain.Main;
end Fusecraft_Ghdl;
