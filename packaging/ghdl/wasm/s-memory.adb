--  SPDX-License-Identifier: BSD-2-Clause
--  Share Emscripten's allocator with C; do not maintain a second WASM heap.
package body System.Memory is
   function C_Alloc (Size : size_t) return System.Address;
   pragma Import (C, C_Alloc, "malloc");
   procedure C_Free (Ptr : System.Address);
   pragma Import (C, C_Free, "free");
   function C_Realloc (Ptr : System.Address; Size : size_t) return System.Address;
   pragma Import (C, C_Realloc, "realloc");
   function Alloc (Size : size_t) return System.Address is
      Result : System.Address;
   begin
      if Size = size_t'Last then
         raise Storage_Error;
      end if;
      Result := C_Alloc (size_t'Max (Size, 1));
      if Result = System.Null_Address then
         raise Storage_Error;
      end if;
      return Result;
   end Alloc;
   procedure Free (Ptr : System.Address) is
   begin
      C_Free (Ptr);
   end Free;
   function Realloc (Ptr : System.Address; Size : size_t) return System.Address is
      Result : System.Address;
   begin
      if Size = size_t'Last then
         raise Storage_Error;
      end if;
      Result := C_Realloc (Ptr, size_t'Max (Size, 1));
      if Result = System.Null_Address then
         raise Storage_Error;
      end if;
      return Result;
   end Realloc;
end System.Memory;
