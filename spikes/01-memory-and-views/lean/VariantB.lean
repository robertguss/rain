namespace RainSpike1B

abbrev Loc := Nat
abbrev Reg := Nat

inductive Ty where
  | int : Ty
  | lin : Ty
  | ref : Reg → Ty
  | handle : Reg → Ty
  deriving DecidableEq, Repr

def Ty.wellScoped (depth : Nat) : Ty → Bool
  | .int => true
  | .lin => true
  | .ref r => decide (r < depth)
  | .handle r => decide (r < depth)

inductive SlotState where
  | alive : Nat → SlotState
  | freed : SlotState
  deriving DecidableEq, Repr

structure Slot where
  region : Reg
  state : SlotState
  deriving DecidableEq, Repr

abbrev Store := Loc → Option Slot

def Store.popRegion (s : Store) (deadReg : Reg) : Store :=
  fun l =>
    match s l with
    | none => none
    | some sl =>
      if sl.region = deadReg then some { sl with state := .freed }
      else some sl

def Store.freeLoc (s : Store) (target : Loc) : Store :=
  fun l =>
    if l = target then
      match s l with
      | none => none
      | some sl => some { sl with state := .freed }
    else s l

inductive Val where
  | vint : Nat → Val
  | vlin : Loc → Val
  | vref : Reg → Loc → Val
  | vhandle : Reg → Loc → Val
  deriving DecidableEq, Repr

inductive HasValType (depth : Nat) (s : Store) : Val → Ty → Prop where
  | int (n : Nat) : HasValType depth s (.vint n) .int
  | lin (l : Loc) (r : Reg) (payload : Nat)
      (hreg : r < depth)
      (hslot : s l = some { region := r, state := .alive payload }) :
      HasValType depth s (.vlin l) .lin
  | ref (r : Reg) (l : Loc) (payload : Nat)
      (hreg : r < depth)
      (hslot : s l = some { region := r, state := .alive payload }) :
      HasValType depth s (.vref r l) (.ref r)
  | handle (r : Reg) (l : Loc) (payload : Nat)
      (hreg : r < depth)
      (hslot : s l = some { region := r, state := .alive payload }) :
      HasValType depth s (.vhandle r l) (.handle r)

theorem region_pop_preserves_outer_values
    {depth : Nat} {s : Store} {v : Val} {t : Ty}
    (ht : HasValType (depth + 1) s v t)
    (houter : t.wellScoped depth = true)
    (hlinOuter : ∀ l r payload, v = .vlin l → s l = some { region := r, state := .alive payload } → r < depth) :
    HasValType depth (s.popRegion depth) v t := by
  cases ht with
  | int n =>
    exact HasValType.int n
  | lin l r payload _ hslot =>
    have hlt : r < depth := hlinOuter l r payload rfl hslot
    have hne : r ≠ depth := Nat.ne_of_lt hlt
    apply HasValType.lin l r payload hlt
    simp [Store.popRegion, hslot, hne]
  | ref r l payload _ hslot =>
    simp [Ty.wellScoped] at houter
    have hne : r ≠ depth := Nat.ne_of_lt houter
    apply HasValType.ref r l payload houter
    simp [Store.popRegion, hslot, hne]
  | handle r l payload _ hslot =>
    simp [Ty.wellScoped] at houter
    have hne : r ≠ depth := Nat.ne_of_lt houter
    apply HasValType.handle r l payload houter
    simp [Store.popRegion, hslot, hne]

theorem region_deref_always_alive
    {depth : Nat} {s : Store} {r : Reg} {l : Loc}
    (ht : HasValType depth s (.vref r l) (.ref r)) :
    r < depth ∧ ∃ payload, s l = some { region := r, state := .alive payload } := by
  cases ht with
  | ref _ _ payload hreg hslot =>
    exact ⟨hreg, payload, hslot⟩

inductive ArenaLookup (depth : Nat) (s : Store) (arenaReg : Reg) : Val → Prop where
  | ok (l : Loc) (ht : HasValType depth s (.vhandle arenaReg l) (.handle arenaReg)) :
      ArenaLookup depth s arenaReg (.vhandle arenaReg l)

theorem wrong_arena_handle_impossible
    {depth : Nat} {s : Store} {r1 r2 : Reg} {l : Loc}
    (hne : r1 ≠ r2)
    (hlookup : ArenaLookup depth s r2 (.vhandle r1 l)) :
    False := by
  cases hlookup
  exact hne rfl

theorem borrow_then_pop_restores_linear_consumption
    {depth : Nat} {s : Store} {l : Loc} {r : Reg} {payload : Nat}
    (hreg : r < depth)
    (hslot : s l = some { region := r, state := .alive payload }) :
    let sAfterBorrow := s.popRegion depth
    HasValType depth sAfterBorrow (.vlin l) .lin ∧
    (sAfterBorrow.freeLoc l) l = some { region := r, state := .freed } := by
  have hne : r ≠ depth := Nat.ne_of_lt hreg
  have hstill : (s.popRegion depth) l = some { region := r, state := .alive payload } := by
    simp [Store.popRegion, hslot, hne]
  refine ⟨HasValType.lin l r payload hreg hstill, ?_⟩
  simp [Store.freeLoc, hstill]

end RainSpike1B
