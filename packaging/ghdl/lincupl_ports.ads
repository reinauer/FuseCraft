--  SPDX-License-Identifier: BSD-2-Clause
--  Describe the original elaborated top-level ports beside a netlist.
with Types;
with Vhdl.Nodes;
with Elab.Vhdl_Context;

package Lincupl_Ports is
   procedure Write
     (Entity : Vhdl.Nodes.Node;
      Instance : Elab.Vhdl_Context.Synth_Instance_Acc;
      Filename : Types.String_Acc;
      Success : out Boolean);
end Lincupl_Ports;
