namespace RainCore

abbrev Loc := Nat
abbrev Reg := Nat

inductive Ty where
  | int : Ty
  | lin : Ty
  | slice : Reg → Ty
  | handle : Reg → Ty
  deriving DecidableEq, Repr

def Ty.wellScoped (depth : Nat) : Ty → Bool
  | .int => true
  | .lin => true
  | .slice r => decide (r < depth)
  | .handle r => decide (r < depth)

def Ty.isPointerView : Ty → Bool
  | .slice _ => true
  | _ => false

def Ty.isArenaHandle : Ty → Bool
  | .handle _ => true
  | _ => false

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

def Store.mutateInPlace (s : Store) (target : Loc) (newPayload : Nat) : Store :=
  fun l =>
    if l = target then
      match s l with
      | none => none
      | some sl =>
        match sl.state with
        | .alive _ => some { sl with state := .alive newPayload }
        | .freed => some sl
    else s l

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
  | vslice : Reg → Loc → Val
  | vhandle : Reg → Loc → Val
  deriving DecidableEq, Repr

inductive HasValType (depth : Nat) (s : Store) : Val → Ty → Prop where
  | int (n : Nat) : HasValType depth s (.vint n) .int
  | lin (l : Loc) (r : Reg) (payload : Nat)
      (hreg : r < depth)
      (hslot : s l = some { region := r, state := .alive payload }) :
      HasValType depth s (.vlin l) .lin
  | slice (r : Reg) (l : Loc) (payload : Nat)
      (hreg : r < depth)
      (hslot : s l = some { region := r, state := .alive payload }) :
      HasValType depth s (.vslice r l) (.slice r)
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
  | slice r l payload _ hslot =>
    simp [Ty.wellScoped] at houter
    have hne : r ≠ depth := Nat.ne_of_lt houter
    apply HasValType.slice r l payload houter
    simp [Store.popRegion, hslot, hne]
  | handle r l payload _ hslot =>
    simp [Ty.wellScoped] at houter
    have hne : r ≠ depth := Nat.ne_of_lt houter
    apply HasValType.handle r l payload houter
    simp [Store.popRegion, hslot, hne]

theorem arena_mutation_preserves_handle_validity
    {depth : Nat} {s : Store} {r : Reg} {l target : Loc} {newPayload : Nat}
    (ht : HasValType depth s (.vhandle r l) (.handle r)) :
    HasValType depth (s.mutateInPlace target newPayload) (.vhandle r l) (.handle r) := by
  cases ht with
  | handle _ _ payload hreg hslot =>
    by_cases h : l = target
    · subst h
      apply HasValType.handle r l newPayload hreg
      simp [Store.mutateInPlace, hslot]
    · apply HasValType.handle r l payload hreg
      simp [Store.mutateInPlace, h, hslot]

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

theorem borrow_pop_restores_linear_free
    {depth : Nat} {s : Store} {l : Loc} {r : Reg} {payload : Nat}
    (hreg : r < depth)
    (hslot : s l = some { region := r, state := .alive payload }) :
    let sAfter := s.popRegion depth
    HasValType depth sAfter (.vlin l) .lin ∧
    (sAfter.freeLoc l) l = some { region := r, state := .freed } := by
  have hne : r ≠ depth := Nat.ne_of_lt hreg
  have hstill : (s.popRegion depth) l = some { region := r, state := .alive payload } := by
    simp [Store.popRegion, hslot, hne]
  refine ⟨HasValType.lin l r payload hreg hstill, ?_⟩
  simp [Store.freeLoc, hstill]

inductive Effect where
  | net : Effect
  | alloc : Effect
  | panic : Effect
  deriving DecidableEq, Repr

structure EffectRow where
  net : Bool := false
  alloc : Bool := false
  panic : Bool := false
  deriving DecidableEq, Repr

def EffectRow.add (r : EffectRow) : Effect → EffectRow
  | .net => { r with net := true }
  | .alloc => { r with alloc := true }
  | .panic => { r with panic := true }

inductive Expr where
  | val : Nat → Expr
  | checkedDiv : Nat → Nat → Expr
  | uncheckedDiv : Nat → Nat → Expr
  | netRead : Nat → Expr
  | handleNet : Expr → Expr
  | seq : Expr → Expr → Expr
  deriving DecidableEq, Repr

inductive HasEffect : EffectRow → Expr → Prop where
  | val (r : EffectRow) (n : Nat) :
      HasEffect r (.val n)
  | checkedDiv (r : EffectRow) (a b : Nat) :
      HasEffect r (.checkedDiv a b)
  | uncheckedDiv (r : EffectRow) (a b : Nat) (hp : r.panic = true) :
      HasEffect r (.uncheckedDiv a b)
  | netRead (r : EffectRow) (fd : Nat) (hn : r.net = true) :
      HasEffect r (.netRead fd)
  | handleNet (r : EffectRow) (e : Expr) (he : HasEffect (r.add .net) e) :
      HasEffect r (.handleNet e)
  | seq (r : EffectRow) (e1 e2 : Expr) (h1 : HasEffect r e1) (h2 : HasEffect r e2) :
      HasEffect r (.seq e1 e2)

inductive Outcome where
  | ok : Nat → Outcome
  | trapped : Outcome
  deriving DecidableEq, Repr

inductive Eval : Expr → Outcome → Prop where
  | val (n : Nat) :
      Eval (.val n) (.ok n)
  | checkedDivZero (a : Nat) :
      Eval (.checkedDiv a 0) (.ok 0)
  | checkedDivPos (a b : Nat) (hb : b > 0) :
      Eval (.checkedDiv a b) (.ok (a / b))
  | uncheckedDivZero (a : Nat) :
      Eval (.uncheckedDiv a 0) .trapped
  | uncheckedDivPos (a b : Nat) (hb : b > 0) :
      Eval (.uncheckedDiv a b) (.ok (a / b))
  | netRead (fd : Nat) :
      Eval (.netRead fd) (.ok fd)
  | handleNet (e : Expr) (out : Outcome) (he : Eval e out) :
      Eval (.handleNet e) out
  | seqTrap (e1 e2 : Expr) (h1 : Eval e1 .trapped) :
      Eval (.seq e1 e2) .trapped
  | seqOk (e1 e2 : Expr) (v : Nat) (out : Outcome)
      (h1 : Eval e1 (.ok v)) (h2 : Eval e2 out) :
      Eval (.seq e1 e2) out

theorem panic_free_never_traps
    {r : EffectRow} {e : Expr} {out : Outcome}
    (ht : HasEffect r e)
    (hnp : r.panic = false)
    (heval : Eval e out) :
    out ≠ .trapped := by
  induction heval generalizing r with
  | val => intro h; cases h
  | checkedDivZero => intro h; cases h
  | checkedDivPos => intro h; cases h
  | uncheckedDivZero =>
    cases ht with
    | uncheckedDiv _ _ _ hp =>
      rw [hnp] at hp
      cases hp
  | uncheckedDivPos => intro h; cases h
  | netRead => intro h; cases h
  | handleNet e out _ ih =>
    cases ht with
    | handleNet _ _ he =>
      exact ih he hnp
  | seqTrap e1 e2 _ ih =>
    cases ht with
    | seq _ _ _ h1 _ =>
      exact ih h1 hnp
  | seqOk e1 e2 v out _ _ _ ih2 =>
    cases ht with
    | seq _ _ _ _ h2 =>
      exact ih2 h2 hnp

theorem handler_discharges_net_effect
    {e : Expr}
    (he : HasEffect { net := true, alloc := false, panic := false } e) :
    HasEffect { net := false, alloc := false, panic := false } (.handleNet e) := by
  exact HasEffect.handleNet { net := false, alloc := false, panic := false } e he

structure Behaviour where
  stamp : Nat
  cowns : List Nat
  deriving DecidableEq, Repr

def minByStamp : (xs : List Behaviour) → xs ≠ [] → Behaviour
  | [b], _ => b
  | b :: rest, _ =>
    match rest with
    | [] => b
    | r :: rs =>
      let m := minByStamp (r :: rs) (by simp)
      if b.stamp ≤ m.stamp then b else m

theorem minByStamp_mem : ∀ (xs : List Behaviour) (hne : xs ≠ []),
    minByStamp xs hne ∈ xs
  | [b], _ => by simp [minByStamp]
  | b :: r :: rs, _ => by
    have ih := minByStamp_mem (r :: rs) (by simp)
    simp only [minByStamp]
    split
    · exact List.Mem.head _
    · exact List.Mem.tail _ ih

theorem minByStamp_le : ∀ (xs : List Behaviour) (hne : xs ≠ []) (x : Behaviour),
    x ∈ xs → (minByStamp xs hne).stamp ≤ x.stamp
  | [b], _, x, hx => by
    simp [minByStamp] at hx ⊢
    rw [hx]
    exact Nat.le_refl _
  | b :: r :: rs, _, x, hx => by
    have ih := minByStamp_le (r :: rs) (by simp)
    simp only [minByStamp]
    split
    · rename_i hle
      cases hx with
      | head => exact Nat.le_refl _
      | tail _ hmem => exact Nat.le_trans hle (ih x hmem)
    · rename_i hnot
      have hgt : (minByStamp (r :: rs) (by simp)).stamp ≤ b.stamp := Nat.le_of_not_ge hnot
      cases hx with
      | head => exact hgt
      | tail _ hmem => exact ih x hmem

theorem boc_always_has_unblocked_behaviour
    (pending : List Behaviour)
    (hne : pending ≠ [])
    (hdistinct : ∀ a b, a ∈ pending → b ∈ pending → a.stamp = b.stamp → a = b) :
    ∃ b, b ∈ pending ∧ ∀ other, other ∈ pending → other ≠ b → b.stamp < other.stamp := by
  refine ⟨minByStamp pending hne, minByStamp_mem pending hne, ?_⟩
  intro other hmem hneq
  have hle := minByStamp_le pending hne other hmem
  have hne_stamp : (minByStamp pending hne).stamp ≠ other.stamp := by
    intro heq
    have eqb := hdistinct (minByStamp pending hne) other (minByStamp_mem pending hne) hmem heq
    exact hneq eqb.symm
  exact Nat.lt_of_le_of_ne hle hne_stamp

end RainCore
