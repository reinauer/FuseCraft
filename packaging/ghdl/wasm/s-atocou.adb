--  SPDX-License-Identifier: BSD-2-Clause
package body System.Atomic_Counters is
   procedure Increment (Item : aliased in out Atomic_Unsigned) is
   begin
      if Item = Atomic_Unsigned'Last then raise Storage_Error; end if;
      Item := Item + 1;
   end Increment;
   procedure Decrement (Item : aliased in out Atomic_Unsigned) is
   begin
      if Item = 0 then raise Program_Error; end if;
      Item := Item - 1;
   end Decrement;
   function Decrement (Item : aliased in out Atomic_Unsigned) return Boolean is
   begin
      Decrement (Item);
      return Item = 0;
   end Decrement;
   procedure Increment (Item : in out Atomic_Counter) is
   begin
      Increment (Item.Value);
   end Increment;
   function Decrement (Item : in out Atomic_Counter) return Boolean is
   begin
      return Decrement (Item.Value);
   end Decrement;
   function Is_One (Item : Atomic_Counter) return Boolean is
   begin
      return Item.Value = 1;
   end Is_One;
   procedure Initialize (Item : out Atomic_Counter) is
   begin
      Item.Value := 1;
   end Initialize;
end System.Atomic_Counters;
