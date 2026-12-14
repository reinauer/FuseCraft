--  SPDX-License-Identifier: BSD-2-Clause
with System.Secondary_Stack;

package body System.Soft_Links.Initialize is
begin
   --  The binder supplies the default pool before library elaboration.
   --  SS_Init selects that pool and retains the runtime's dynamic growth.
   System.Secondary_Stack.SS_Init (NT_TSD.Sec_Stack_Ptr);
end System.Soft_Links.Initialize;
