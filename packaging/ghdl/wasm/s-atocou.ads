--  SPDX-License-Identifier: BSD-2-Clause
--  Each browser invocation owns an unshared memory and has no Ada tasks.
package System.Atomic_Counters is
   pragma Pure;
   type Atomic_Unsigned is mod 2 ** 32 with Default_Value => 0;
   type Atomic_Counter is limited private;
   procedure Increment (Item : in out Atomic_Counter);
   function Decrement (Item : in out Atomic_Counter) return Boolean;
   function Is_One (Item : Atomic_Counter) return Boolean;
   procedure Initialize (Item : out Atomic_Counter);
   procedure Increment (Item : aliased in out Atomic_Unsigned);
   procedure Decrement (Item : aliased in out Atomic_Unsigned);
   function Decrement (Item : aliased in out Atomic_Unsigned) return Boolean;
private
   type Atomic_Counter is record
      Value : aliased Atomic_Unsigned := 1;
   end record;
end System.Atomic_Counters;
