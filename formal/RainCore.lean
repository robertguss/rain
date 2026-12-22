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
  | isolate : Expr → Expr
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
  | isolate (r : EffectRow) (e : Expr) (he : HasEffect (r.add .panic) e) :
      HasEffect r (.isolate e)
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
  | isolateOk (e : Expr) (v : Nat) (he : Eval e (.ok v)) :
      Eval (.isolate e) (.ok v)
  | isolateTrap (e : Expr) (he : Eval e .trapped) :
      Eval (.isolate e) (.ok 90)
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
  | isolateOk => intro h; cases h
  | isolateTrap => intro h; cases h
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

theorem isolate_discharges_panic_effect
    {e : Expr}
    (he : HasEffect { net := false, alloc := false, panic := true } e) :
    HasEffect { net := false, alloc := false, panic := false } (.isolate e) := by
  exact HasEffect.isolate { net := false, alloc := false, panic := false } e he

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

inductive TombstoneCell where
  | empty : TombstoneCell
  | live : Nat → Nat → TombstoneCell
  | tomb : Nat → TombstoneCell
  deriving DecidableEq, Repr

def TombstoneCell.sepAdd : TombstoneCell → TombstoneCell → Option TombstoneCell
  | .empty, c => some c
  | c, .empty => some c
  | _, _ => none

def TombstoneCell.remove : TombstoneCell → TombstoneCell
  | .live g _ => .tomb (g + 1)
  | c => c

def TombstoneCell.reuse (newPayload : Nat) : TombstoneCell → TombstoneCell
  | .tomb g => .live g newPayload
  | c => c

def TombstoneCell.lookup (handleGen : Nat) : TombstoneCell → Option Nat
  | .live g payload => if g = handleGen then some payload else none
  | _ => none

theorem tombstone_sep_comm (a b : TombstoneCell) :
    TombstoneCell.sepAdd a b = TombstoneCell.sepAdd b a := by
  cases a <;> cases b <;> rfl

theorem stale_handle_fails_after_remove_and_reuse
    (gen payload newPayload : Nat) :
    let removed := (TombstoneCell.live gen payload).remove
    let reused := removed.reuse newPayload
    removed.lookup gen = none ∧ reused.lookup gen = none := by
  refine ⟨rfl, ?_⟩
  show (if gen + 1 = gen then some newPayload else none) = none
  split
  · rename_i heq
    exact absurd heq (Nat.succ_ne_self gen)
  · rfl

structure ReductionSystem (α : Type) where
  step : α → α → Prop

inductive MultiStep {α : Type} (rs : ReductionSystem α) : α → α → Prop where
  | refl (a : α) : MultiStep rs a a
  | trans {a b c : α} (h1 : rs.step a b) (h2 : MultiStep rs b c) : MultiStep rs a c

inductive IsTrapping : Expr → Prop where
  | uncheckedDivZero (a : Nat) : IsTrapping (.uncheckedDiv a 0)
  | handleNet {e : Expr} (ht : IsTrapping e) : IsTrapping (.handleNet e)
  | seq {e1 : Expr} (e2 : Expr) (ht : IsTrapping e1) : IsTrapping (.seq e1 e2)

inductive ExprStep : Expr → Expr → Prop where
  | checkedDivZero (a : Nat) :
      ExprStep (.checkedDiv a 0) (.val 0)
  | checkedDivPos (a b : Nat) (hb : b > 0) :
      ExprStep (.checkedDiv a b) (.val (a / b))
  | uncheckedDivPos (a b : Nat) (hb : b > 0) :
      ExprStep (.uncheckedDiv a b) (.val (a / b))
  | netRead (fd : Nat) :
      ExprStep (.netRead fd) (.val fd)
  | handleNetVal (n : Nat) :
      ExprStep (.handleNet (.val n)) (.val n)
  | handleNetStep {e e' : Expr} (hs : ExprStep e e') :
      ExprStep (.handleNet e) (.handleNet e')
  | isolateVal (n : Nat) :
      ExprStep (.isolate (.val n)) (.val n)
  | isolateTrap {e : Expr} (ht : IsTrapping e) :
      ExprStep (.isolate e) (.val 90)
  | isolateStep {e e' : Expr} (hs : ExprStep e e') :
      ExprStep (.isolate e) (.isolate e')
  | seqVal (n : Nat) (e2 : Expr) :
      ExprStep (.seq (.val n) e2) e2
  | seqStep {e1 e1' : Expr} (e2 : Expr) (hs : ExprStep e1 e1') :
      ExprStep (.seq e1 e2) (.seq e1' e2)

def exprRS : ReductionSystem Expr := { step := ExprStep }

theorem step_preserves_effect
    {r : EffectRow} {e e' : Expr}
    (ht : HasEffect r e)
    (hs : ExprStep e e') :
    HasEffect r e' := by
  induction hs generalizing r with
  | checkedDivZero => exact HasEffect.val r 0
  | checkedDivPos a b _ => exact HasEffect.val r (a / b)
  | uncheckedDivPos a b _ => exact HasEffect.val r (a / b)
  | netRead fd => exact HasEffect.val r fd
  | handleNetVal n => exact HasEffect.val r n
  | handleNetStep _ ih =>
    cases ht with
    | handleNet _ _ he => exact HasEffect.handleNet r _ (ih he)
  | isolateVal n => exact HasEffect.val r n
  | isolateTrap _ => exact HasEffect.val r 90
  | isolateStep _ ih =>
    cases ht with
    | isolate _ _ he => exact HasEffect.isolate r _ (ih he)
  | seqVal _ _ =>
    cases ht with
    | seq _ _ _ _ h2 => exact h2
  | seqStep _ _ ih =>
    cases ht with
    | seq _ _ _ h1 h2 => exact HasEffect.seq r _ _ (ih h1) h2

theorem multistep_preserves_effect_safety
    {r : EffectRow} {e e' : Expr}
    (ht : HasEffect r e)
    (hms : MultiStep exprRS e e') :
    HasEffect r e' := by
  induction hms with
  | refl => exact ht
  | trans h1 _ ih => exact ih (step_preserves_effect ht h1)

theorem expr_progress_or_trap (e : Expr) :
    (∃ n, e = .val n) ∨ IsTrapping e ∨ (∃ e', ExprStep e e') := by
  induction e with
  | val n => exact Or.inl ⟨n, rfl⟩
  | checkedDiv a b =>
    cases b with
    | zero => exact Or.inr (Or.inr ⟨.val 0, ExprStep.checkedDivZero a⟩)
    | succ k => exact Or.inr (Or.inr ⟨.val (a / (k + 1)), ExprStep.checkedDivPos a (k + 1) (Nat.succ_pos k)⟩)
  | uncheckedDiv a b =>
    cases b with
    | zero => exact Or.inr (Or.inl (IsTrapping.uncheckedDivZero a))
    | succ k => exact Or.inr (Or.inr ⟨.val (a / (k + 1)), ExprStep.uncheckedDivPos a (k + 1) (Nat.succ_pos k)⟩)
  | netRead fd => exact Or.inr (Or.inr ⟨.val fd, ExprStep.netRead fd⟩)
  | handleNet inner ih =>
    cases ih with
    | inl hv =>
      rcases hv with ⟨n, rfl⟩
      exact Or.inr (Or.inr ⟨.val n, ExprStep.handleNetVal n⟩)
    | inr hrest =>
      cases hrest with
      | inl htr => exact Or.inr (Or.inl (IsTrapping.handleNet htr))
      | inr hs =>
        rcases hs with ⟨e', hstep⟩
        exact Or.inr (Or.inr ⟨.handleNet e', ExprStep.handleNetStep hstep⟩)
  | isolate inner ih =>
    cases ih with
    | inl hv =>
      rcases hv with ⟨n, rfl⟩
      exact Or.inr (Or.inr ⟨.val n, ExprStep.isolateVal n⟩)
    | inr hrest =>
      cases hrest with
      | inl htr => exact Or.inr (Or.inr ⟨.val 90, ExprStep.isolateTrap htr⟩)
      | inr hs =>
        rcases hs with ⟨e', hstep⟩
        exact Or.inr (Or.inr ⟨.isolate e', ExprStep.isolateStep hstep⟩)
  | seq e1 e2 ih1 _ =>
    cases ih1 with
    | inl hv =>
      rcases hv with ⟨n, rfl⟩
      exact Or.inr (Or.inr ⟨e2, ExprStep.seqVal n e2⟩)
    | inr hrest =>
      cases hrest with
      | inl htr => exact Or.inr (Or.inl (IsTrapping.seq e2 htr))
      | inr hs =>
        rcases hs with ⟨e1', hstep⟩
        exact Or.inr (Or.inr ⟨.seq e1' e2, ExprStep.seqStep e2 hstep⟩)

theorem panic_free_not_trapping
    {r : EffectRow} {e : Expr}
    (ht : HasEffect r e)
    (hnp : r.panic = false)
    (htrap : IsTrapping e) :
    False := by
  induction htrap generalizing r with
  | uncheckedDivZero _ =>
    cases ht with
    | uncheckedDiv _ _ _ hp =>
      rw [hnp] at hp
      cases hp
  | handleNet _ ih =>
    cases ht with
    | handleNet _ _ he => exact ih he hnp
  | seq _ _ ih =>
    cases ht with
    | seq _ _ _ h1 _ => exact ih h1 hnp

theorem panic_free_multistep_progress
    {r : EffectRow} {e : Expr}
    (ht : HasEffect r e)
    (hnp : r.panic = false) :
    (∃ n, e = .val n) ∨ (∃ e', exprRS.step e e') := by
  cases expr_progress_or_trap e with
  | inl hv => exact Or.inl hv
  | inr hrest =>
    cases hrest with
    | inl htr => exact False.elim (panic_free_not_trapping ht hnp htr)
    | inr hs => exact Or.inr hs

def checkEffectBool (r : EffectRow) : Expr → Bool
  | .val _ => true
  | .checkedDiv _ _ => true
  | .uncheckedDiv _ _ => r.panic
  | .netRead _ => r.net
  | .handleNet e => checkEffectBool (r.add .net) e
  | .isolate e => checkEffectBool (r.add .panic) e
  | .seq e1 e2 => checkEffectBool r e1 && checkEffectBool r e2

theorem oracle_sound_and_complete (r : EffectRow) (e : Expr) :
    checkEffectBool r e = true ↔ HasEffect r e := by
  induction e generalizing r with
  | val n =>
    constructor
    · intro _; exact HasEffect.val r n
    · intro _; rfl
  | checkedDiv a b =>
    constructor
    · intro _; exact HasEffect.checkedDiv r a b
    · intro _; rfl
  | uncheckedDiv a b =>
    constructor
    · intro h; exact HasEffect.uncheckedDiv r a b h
    · intro h; cases h with | uncheckedDiv _ _ _ hp => exact hp
  | netRead fd =>
    constructor
    · intro h; exact HasEffect.netRead r fd h
    · intro h; cases h with | netRead _ _ hn => exact hn
  | handleNet inner ih =>
    constructor
    · intro h
      exact HasEffect.handleNet r inner ((ih (r.add .net)).mp h)
    · intro h
      cases h with
      | handleNet _ _ he => exact (ih (r.add .net)).mpr he
  | isolate inner ih =>
    constructor
    · intro h
      exact HasEffect.isolate r inner ((ih (r.add .panic)).mp h)
    · intro h
      cases h with
      | isolate _ _ he => exact (ih (r.add .panic)).mpr he
  | seq e1 e2 ih1 ih2 =>
    constructor
    · intro h
      simp only [checkEffectBool, Bool.and_eq_true] at h
      exact HasEffect.seq r e1 e2 ((ih1 r).mp h.1) ((ih2 r).mp h.2)
    · intro h
      cases h with
      | seq _ _ _ h1 h2 =>
        simp only [checkEffectBool, Bool.and_eq_true]
        exact ⟨(ih1 r).mpr h1, (ih2 r).mpr h2⟩

inductive WaitChain (rel : Nat → Nat → Prop) : Nat → Nat → Prop where
  | single {a b : Nat} (h : rel a b) : WaitChain rel a b
  | step {a b c : Nat} (h1 : rel a b) (h2 : WaitChain rel b c) : WaitChain rel a c

theorem waitChain_lt
    {rel : Nat → Nat → Prop}
    (hord : ∀ a b, rel a b → a < b)
    {a b : Nat}
    (hc : WaitChain rel a b) :
    a < b := by
  induction hc with
  | single h => exact hord _ _ h
  | step h1 _ ih => exact Nat.lt_trans (hord _ _ h1) ih

theorem canonical_lock_order_acyclic
    {rel : Nat → Nat → Prop}
    (hord : ∀ a b, rel a b → a < b)
    {x : Nat}
    (hcycle : WaitChain rel x x) :
    False := by
  exact Nat.lt_irrefl x (waitChain_lt hord hcycle)

structure TransferOp where
  src : Nat
  dst : Nat
  amt : Nat
  deriving DecidableEq, Repr

def applyPairTransfer (a b amt : Nat) : Nat × Nat :=
  if amt ≤ a then (a - amt, b + amt) else (a, b)

theorem applyPairTransfer_conserves (a b amt : Nat) :
    (applyPairTransfer a b amt).1 + (applyPairTransfer a b amt).2 = a + b := by
  unfold applyPairTransfer
  split
  · rename_i hle
    dsimp only
    have h1 : (a - amt) + (b + amt) = (a - amt) + (amt + b) := by rw [Nat.add_comm b amt]
    have h2 : (a - amt) + (amt + b) = ((a - amt) + amt) + b := by rw [Nat.add_assoc]
    have h3 : (a - amt) + amt = a := Nat.sub_add_cancel hle
    rw [h1, h2, h3]
  · rfl

def applyTransfers3 (s : Nat × Nat × Nat) : List TransferOp → Nat × Nat × Nat
  | [] => s
  | op :: rest =>
    let (b1, b2, b3) := s
    let next :=
      match op.src, op.dst with
      | 0, 1 =>
        let p := applyPairTransfer b1 b2 op.amt
        (p.1, p.2, b3)
      | 1, 2 =>
        let p := applyPairTransfer b2 b3 op.amt
        (b1, p.1, p.2)
      | 2, 0 =>
        let p := applyPairTransfer b3 b1 op.amt
        (p.2, b2, p.1)
      | _, _ => s
    applyTransfers3 next rest

theorem serialized_boc_transfers_linearizable
    (b1 b2 b3 : Nat) (ops : List TransferOp) :
    let res := applyTransfers3 (b1, b2, b3) ops
    res.1 + res.2.1 + res.2.2 = b1 + b2 + b3 := by
  induction ops generalizing b1 b2 b3 with
  | nil => rfl
  | cons op rest ih =>
    cases op with
    | mk s d amt =>
      match s, d with
      | 0, 1 =>
        have hc := applyPairTransfer_conserves b1 b2 amt
        have hr := ih (applyPairTransfer b1 b2 amt).1 (applyPairTransfer b1 b2 amt).2 b3
        change (applyTransfers3 ((applyPairTransfer b1 b2 amt).1,
            (applyPairTransfer b1 b2 amt).2, b3) rest).1 +
            (applyTransfers3 ((applyPairTransfer b1 b2 amt).1,
            (applyPairTransfer b1 b2 amt).2, b3) rest).2.1 +
            (applyTransfers3 ((applyPairTransfer b1 b2 amt).1,
            (applyPairTransfer b1 b2 amt).2, b3) rest).2.2 = b1 + b2 + b3
        dsimp only at hr
        rw [hr, hc]
      | 1, 2 =>
        have hc := applyPairTransfer_conserves b2 b3 amt
        have hr := ih b1 (applyPairTransfer b2 b3 amt).1 (applyPairTransfer b2 b3 amt).2
        change (applyTransfers3 (b1, (applyPairTransfer b2 b3 amt).1,
            (applyPairTransfer b2 b3 amt).2) rest).1 +
            (applyTransfers3 (b1, (applyPairTransfer b2 b3 amt).1,
            (applyPairTransfer b2 b3 amt).2) rest).2.1 +
            (applyTransfers3 (b1, (applyPairTransfer b2 b3 amt).1,
            (applyPairTransfer b2 b3 amt).2) rest).2.2 = b1 + b2 + b3
        dsimp only at hr
        rw [hr, Nat.add_assoc, hc, ← Nat.add_assoc]
      | 2, 0 =>
        have hc := applyPairTransfer_conserves b3 b1 amt
        have hr := ih (applyPairTransfer b3 b1 amt).2 b2 (applyPairTransfer b3 b1 amt).1
        change (applyTransfers3 ((applyPairTransfer b3 b1 amt).2, b2,
            (applyPairTransfer b3 b1 amt).1) rest).1 +
            (applyTransfers3 ((applyPairTransfer b3 b1 amt).2, b2,
            (applyPairTransfer b3 b1 amt).1) rest).2.1 +
            (applyTransfers3 ((applyPairTransfer b3 b1 amt).2, b2,
            (applyPairTransfer b3 b1 amt).1) rest).2.2 = b1 + b2 + b3
        dsimp only at hr
        rw [hr]
        have hre : (applyPairTransfer b3 b1 amt).2 + b2 + (applyPairTransfer b3 b1 amt).1 =
            ((applyPairTransfer b3 b1 amt).1 + (applyPairTransfer b3 b1 amt).2) + b2 := by
          rw [Nat.add_comm ((applyPairTransfer b3 b1 amt).2 + b2), ← Nat.add_assoc]
        rw [hre, hc, Nat.add_comm b3 b1, Nat.add_assoc, Nat.add_comm b3 b2, ← Nat.add_assoc]
      | 0, 0 | 0, _ + 2 | 1, 0 | 1, 1 | 1, _ + 3 | 2, _ + 1 | _ + 3, _ =>
        exact ih b1 b2 b3

def listAt : List Nat → Nat → Option Nat
  | [], _ => none
  | x :: _, 0 => some x
  | _ :: xs, n + 1 => listAt xs n

def listSet : List Nat → Nat → Nat → List Nat
  | [], _, _ => []
  | _ :: xs, 0, v => v :: xs
  | x :: xs, n + 1, v => x :: listSet xs n v

def listAppend : List Nat → Nat → List Nat
  | [], v => [v]
  | x :: xs, v => x :: listAppend xs v

theorem listAt_append_some : ∀ (xs : List Nat) (h v : Nat),
    (∃ y, listAt xs h = some y) → ∃ y, listAt (listAppend xs v) h = some y
  | [], _, _, ⟨_, hc⟩ => by cases hc
  | x :: _, 0, _, _ => ⟨x, rfl⟩
  | _ :: xs, h + 1, v, hs => listAt_append_some xs h v hs

theorem listAt_set_some : ∀ (xs : List Nat) (h idx val : Nat),
    (∃ y, listAt xs h = some y) → ∃ y, listAt (listSet xs idx val) h = some y
  | [], _, _, _, ⟨_, hc⟩ => by cases hc
  | _ :: _, 0, 0, val, _ => ⟨val, rfl⟩
  | x :: _, 0, _ + 1, _, _ => ⟨x, rfl⟩
  | _ :: xs, h + 1, 0, _, hs => hs
  | _ :: xs, h + 1, idx + 1, val, hs => listAt_set_some xs h idx val hs

structure MonotonicArena where
  items : List Nat
  deriving DecidableEq, Repr

inductive ArenaOp where
  | push (v : Nat) : ArenaOp
  | update (idx val : Nat) : ArenaOp
  deriving DecidableEq, Repr

def MonotonicArena.push (a : MonotonicArena) (v : Nat) : MonotonicArena :=
  { items := listAppend a.items v }

def MonotonicArena.update (a : MonotonicArena) (idx val : Nat) : MonotonicArena :=
  { items := listSet a.items idx val }

def MonotonicArena.lookup (a : MonotonicArena) (h : Nat) : Option Nat :=
  listAt a.items h

def MonotonicArena.applyOp (a : MonotonicArena) : ArenaOp → MonotonicArena
  | .push v => a.push v
  | .update idx val => a.update idx val

def MonotonicArena.applyOps (a : MonotonicArena) : List ArenaOp → MonotonicArena
  | [] => a
  | op :: rest => (a.applyOp op).applyOps rest

theorem monotonic_arena_lookup_always_live
    (a : MonotonicArena) (ops : List ArenaOp) (h : Nat)
    (hlive : ∃ v, a.lookup h = some v) :
    ∃ v, (a.applyOps ops).lookup h = some v := by
  induction ops generalizing a with
  | nil => exact hlive
  | cons op rest ih =>
    cases op with
    | push v =>
      exact ih (a.push v) (listAt_append_some a.items h v hlive)
    | update idx val =>
      exact ih (a.update idx val) (listAt_set_some a.items h idx val hlive)

structure FrozenArena where
  items : List Nat
  deriving DecidableEq, Repr

def MonotonicArena.freeze (a : MonotonicArena) : FrozenArena :=
  { items := a.items }

def FrozenArena.read (fa : FrozenArena) (h : Nat) : Option Nat :=
  listAt fa.items h

theorem frozen_arena_read_preserves_state
    (a : MonotonicArena) (hs : List Nat)
    (hall : ∀ h, h ∈ hs → ∃ v, a.lookup h = some v) :
    let fa := a.freeze
    ∀ h, h ∈ hs → ∃ v, fa.read h = some v ∧ a.lookup h = some v := by
  intro fa h hmem
  rcases hall h hmem with ⟨v, hv⟩
  exact ⟨v, hv, hv⟩

inductive DekkerSchedule where
  | m1m2w1w2
  | m1w1m2w2
  | m1w1w2m2
  | w1m1m2w2
  | w1m1w2m2
  | w1w2m1m2
  deriving DecidableEq, Repr

structure DekkerOutcome where
  waiterSeesBump : Bool
  mutatorSeesWaiter : Bool
  deriving DecidableEq, Repr

structure DekkerState where
  version : Nat
  waiters : Nat
  waiterSeesBump : Bool
  mutatorSeesWaiter : Bool
  deriving DecidableEq, Repr

inductive DekkerOp where
  | m1
  | m2
  | w1
  | w2
  deriving DecidableEq, Repr

def stepDekker (v0 : Nat) (st : DekkerState) : DekkerOp → DekkerState
  | .m1 => { st with version := st.version + 1 }
  | .m2 => { st with mutatorSeesWaiter := decide (st.waiters > 0) }
  | .w1 => { st with waiters := st.waiters + 1 }
  | .w2 => { st with waiterSeesBump := decide (st.version ≠ v0) }

def scheduleOps : DekkerSchedule → List DekkerOp
  | .m1m2w1w2 => [.m1, .m2, .w1, .w2]
  | .m1w1m2w2 => [.m1, .w1, .m2, .w2]
  | .m1w1w2m2 => [.m1, .w1, .w2, .m2]
  | .w1m1m2w2 => [.w1, .m1, .m2, .w2]
  | .w1m1w2m2 => [.w1, .m1, .w2, .m2]
  | .w1w2m1m2 => [.w1, .w2, .m1, .m2]

def runDekker (v0 : Nat) (sched : DekkerSchedule) : DekkerOutcome :=
  let init : DekkerState := {
    version := v0,
    waiters := 0,
    waiterSeesBump := false,
    mutatorSeesWaiter := false
  }
  let fin := (scheduleOps sched).foldl (stepDekker v0) init
  { waiterSeesBump := fin.waiterSeesBump, mutatorSeesWaiter := fin.mutatorSeesWaiter }

theorem version_bump_prevents_lost_wakeup
    (v0 : Nat) (sched : DekkerSchedule) :
    let out := runDekker v0 sched
    out.waiterSeesBump = true ∨ out.mutatorSeesWaiter = true := by
  cases sched with
  | m1m2w1w2 =>
    left
    show decide (v0 + 1 ≠ v0) = true
    exact decide_eq_true (Nat.succ_ne_self v0)
  | m1w1m2w2 => exact Or.inr rfl
  | m1w1w2m2 => exact Or.inr rfl
  | w1m1m2w2 => exact Or.inr rfl
  | w1m1w2m2 => exact Or.inr rfl
  | w1w2m1m2 => exact Or.inr rfl

def unwindCleanups : Store → List Loc → Store
  | s, [] => s
  | s, l :: rest => unwindCleanups (s.freeLoc l) rest

theorem freeLoc_preserves_other (s : Store) (target other : Loc) (hne : other ≠ target) :
    s.freeLoc target other = s other := by
  simp [Store.freeLoc, hne]

theorem freeLoc_preserves_freed (s : Store) (target l : Loc) (r : Reg)
    (h : s l = some { region := r, state := .freed }) :
    s.freeLoc target l = some { region := r, state := .freed } := by
  unfold Store.freeLoc
  split
  · rw [h]
  · exact h

theorem unwindCleanups_preserves_freed : ∀ (cleanups : List Loc) (s : Store) (l : Loc) (r : Reg),
    s l = some { region := r, state := .freed } →
    unwindCleanups s cleanups l = some { region := r, state := .freed }
  | [], _, _, _, h => h
  | x :: rest, s, l, r, h =>
    unwindCleanups_preserves_freed rest (s.freeLoc x) l r (freeLoc_preserves_freed s x l r h)

theorem unwindCleanups_preserves_outer : ∀ (cleanups : List Loc) (s : Store) (outer : Loc),
    outer ∉ cleanups →
    unwindCleanups s cleanups outer = s outer
  | [], _, _, _ => rfl
  | x :: rest, s, outer, hnot => by
    have hne : outer ≠ x := fun h => hnot (h ▸ List.Mem.head rest)
    have hnot_rest : outer ∉ rest := fun h => hnot (List.Mem.tail x h)
    rw [unwindCleanups, unwindCleanups_preserves_outer rest (s.freeLoc x) outer hnot_rest]
    exact freeLoc_preserves_other s x outer hne

theorem unwindCleanups_frees_local : ∀ (cleanups : List Loc) (s : Store) (l : Loc),
    l ∈ cleanups →
    (∃ r st, s l = some { region := r, state := st }) →
    ∃ r, unwindCleanups s cleanups l = some { region := r, state := .freed }
  | [], _, _, hmem, _ => by cases hmem
  | x :: rest, s, l, hmem, ⟨r, st, hsl⟩ => by
    cases hmem with
    | head =>
      refine ⟨r, ?_⟩
      have hf : s.freeLoc x x = some { region := r, state := .freed } := by
        show (if x = x then match s x with | none => none | some sl => some { sl with state := .freed } else s x) = _
        split
        · rw [hsl]
        · exact absurd rfl (by assumption)
      exact unwindCleanups_preserves_freed rest (s.freeLoc x) x r hf
    | tail _ htail =>
      have hstill : ∃ r' st', s.freeLoc x l = some { region := r', state := st' } := by
        show ∃ r' st', (if l = x then match s l with | none => none | some sl => some { sl with state := .freed } else s l) = _
        by_cases heq : l = x
        · refine ⟨r, .freed, ?_⟩
          split
          · rw [hsl]
          · contradiction
        · refine ⟨r, st, ?_⟩
          split
          · contradiction
          · exact hsl
      exact unwindCleanups_frees_local rest (s.freeLoc x) l htail hstill

theorem isolate_trap_discharges_linear_and_preserves_outer
    (isoDepth : Nat)
    (s : Store)
    (cleanups : List Loc)
    (hlocal : ∀ l, l ∈ cleanups → ∃ r p, s l = some { region := r, state := .alive p } ∧ r ≥ isoDepth) :
    let sAfter := unwindCleanups s cleanups
    (∀ l, l ∈ cleanups → ∃ r, sAfter l = some { region := r, state := .freed }) ∧
    (∀ outer r st, s outer = some { region := r, state := st } → r < isoDepth →
      sAfter outer = some { region := r, state := st }) := by
  refine ⟨?_, ?_⟩
  · intro l hmem
    rcases hlocal l hmem with ⟨r, p, hsl, _⟩
    exact unwindCleanups_frees_local cleanups s l hmem ⟨r, .alive p, hsl⟩
  · intro outer r st houter hlt
    have hnot : outer ∉ cleanups := by
      intro hmem
      rcases hlocal outer hmem with ⟨r', p', hsl, hge⟩
      rw [houter] at hsl
      injection hsl with hslot
      have hreq : r = r' := by
        have := congrArg Slot.region hslot
        exact this
      rw [hreq] at hlt
      exact Nat.not_lt_of_ge hge hlt
    rw [unwindCleanups_preserves_outer cleanups s outer hnot, houter]

def pushCleanups : List Loc → List Loc → List Loc
  | stack, [] => stack
  | stack, l :: rest => pushCleanups (l :: stack) rest

def unwindWithTrace : Store → List Loc → List Loc → Store × List Loc
  | s, acc, [] => (s, acc)
  | s, acc, l :: rest => unwindWithTrace (s.freeLoc l) (acc ++ [l]) rest

theorem pushCleanups_acc (stack allocs : List Loc) :
    pushCleanups stack allocs = allocs.reverse ++ stack := by
  induction allocs generalizing stack with
  | nil => simp [pushCleanups]
  | cons a rest ih =>
    simp [pushCleanups, ih, List.append_assoc]

theorem unwindWithTrace_acc (s : Store) (acc stack : List Loc) :
    unwindWithTrace s acc stack = (unwindCleanups s stack, acc ++ stack) := by
  induction stack generalizing s acc with
  | nil => simp [unwindWithTrace, unwindCleanups]
  | cons l rest ih =>
    simp [unwindWithTrace, unwindCleanups, ih, List.append_assoc]

theorem isolate_unwind_executes_lifo_reverse_alloc_order
    (s : Store) (allocOrder : List Loc) :
    let stack := pushCleanups [] allocOrder
    let res := unwindWithTrace s [] stack
    res.1 = unwindCleanups s stack ∧ res.2 = allocOrder.reverse := by
  refine ⟨?_, ?_⟩
  · simp [unwindWithTrace_acc]
  · simp [unwindWithTrace_acc, pushCleanups_acc]

structure IsolateFrame where
  isoDepth : Nat
  managed : List Loc
  unmanagedLive : List Loc
  deriving DecidableEq, Repr

def IsolateFrame.r201Checked (f : IsolateFrame) : Bool :=
  f.unmanagedLive.isEmpty

def Store.WellTrackedInIsolate (s : Store) (f : IsolateFrame) : Prop :=
  ∀ l r p, s l = some { region := r, state := .alive p } → r ≥ f.isoDepth →
    l ∈ f.managed ∨ l ∈ f.unmanagedLive

theorem freeLoc_alive_inv (s : Store) (target l : Loc) (r : Reg) (p : Nat)
    (h : s.freeLoc target l = some { region := r, state := .alive p }) :
    l ≠ target ∧ s l = some { region := r, state := .alive p } := by
  unfold Store.freeLoc at h
  by_cases heq : l = target
  · subst heq
    simp at h
    split at h
    · cases h
    · injection h with hs
      have hst := congrArg Slot.state hs
      cases hst
  · simp [heq] at h
    exact ⟨heq, h⟩

theorem unwindCleanups_alive_inv : ∀ (cleanups : List Loc) (s : Store) (l : Loc) (r : Reg) (p : Nat),
    unwindCleanups s cleanups l = some { region := r, state := .alive p } →
    l ∉ cleanups ∧ s l = some { region := r, state := .alive p }
  | [], s, _, _, _, h => ⟨by simp, h⟩
  | x :: rest, s, l, r, p, h => by
    rcases unwindCleanups_alive_inv rest (s.freeLoc x) l r p h with ⟨hnot_rest, hfree⟩
    rcases freeLoc_alive_inv s x l r p hfree with ⟨hne, horig⟩
    refine ⟨?_, horig⟩
    intro hmem
    cases hmem with
    | head => exact hne rfl
    | tail _ ht => exact hnot_rest ht

theorem isolate_well_typed_zero_live_leaks
    (s : Store)
    (f : IsolateFrame)
    (htrack : s.WellTrackedInIsolate f)
    (hr201 : f.r201Checked = true)
    (hmanaged : ∀ l, l ∈ f.managed → ∃ r p, s l = some { region := r, state := .alive p } ∧ r ≥ f.isoDepth) :
    let sAfter := unwindCleanups s f.managed
    (∀ l r p, r ≥ f.isoDepth → sAfter l ≠ some { region := r, state := .alive p }) ∧
    (∀ outer r st, s outer = some { region := r, state := st } → r < f.isoDepth →
      sAfter outer = some { region := r, state := st }) := by
  refine ⟨?_, ?_⟩
  · intro l r p hge halive
    rcases unwindCleanups_alive_inv f.managed s l r p halive with ⟨hnot_man, horig⟩
    have hempty : f.unmanagedLive = [] := List.isEmpty_iff.mp hr201
    cases htrack l r p horig hge with
    | inl hman => exact hnot_man hman
    | inr hunman =>
      rw [hempty] at hunman
      cases hunman
  · exact (isolate_trap_discharges_linear_and_preserves_outer f.isoDepth s f.managed hmanaged).2

inductive StorageWidth where
  | u8
  | u16
  | u32
  | i8
  | i16
  | i32
  | i64
  deriving DecidableEq, Repr

def StorageWidth.lo : StorageWidth → Int
  | .u8 => 0
  | .u16 => 0
  | .u32 => 0
  | .i8 => -128
  | .i16 => -32768
  | .i32 => -2147483648
  | .i64 => -9223372036854775808

def StorageWidth.hi : StorageWidth → Int
  | .u8 => 255
  | .u16 => 65535
  | .u32 => 4294967295
  | .i8 => 127
  | .i16 => 32767
  | .i32 => 2147483647
  | .i64 => 9223372036854775807

def StorageWidth.modulus : StorageWidth → Int
  | .u8 => 256
  | .u16 => 65536
  | .u32 => 4294967296
  | .i8 => 256
  | .i16 => 65536
  | .i32 => 4294967296
  | .i64 => 18446744073709551616

def StorageWidth.encode (w : StorageWidth) (x : Int) : Int :=
  x % w.modulus

def StorageWidth.decode (w : StorageWidth) (raw : Int) : Int :=
  if raw > w.hi then raw - w.modulus else raw

theorem decode_encode_bounded (lo hi m x : Int)
    (hzero : 0 ≤ lo + m) (hhi_m : hi < m) (hsplit : hi < lo + m)
    (hlo : lo ≤ x) (hhi : x ≤ hi) :
    (if (x % m) > hi then (x % m) - m else (x % m)) = x := by
  by_cases hnn : 0 ≤ x
  · have hlt : x < m := Int.lt_of_le_of_lt hhi hhi_m
    have hmod : x % m = x := Int.emod_eq_of_lt hnn hlt
    rw [hmod]
    have hngt : ¬ (x > hi) := Int.not_lt.mpr hhi
    split
    · contradiction
    · rfl
  · have hneg : x < 0 := Int.lt_of_not_ge hnn
    have hadd_le : lo + m ≤ x + m := Int.add_le_add_right hlo m
    have hadd_nn : 0 ≤ x + m := Int.le_trans hzero hadd_le
    have hadd_lt : x + m < m := by
      have h1 := Int.add_lt_add_right hneg m
      rw [Int.zero_add] at h1
      exact h1
    have hmod : x % m = x + m := by
      rw [← Int.add_emod_right x m]
      exact Int.emod_eq_of_lt hadd_nn hadd_lt
    rw [hmod]
    have hgt : x + m > hi := Int.lt_of_lt_of_le hsplit hadd_le
    split
    · exact Int.add_sub_cancel x m
    · contradiction

theorem storage_width_write_preserves_value (w : StorageWidth) (x : Int)
    (hlo : w.lo ≤ x) (hhi : x ≤ w.hi) :
    w.decode (w.encode x) = x := by
  cases w <;>
    exact decode_encode_bounded _ _ _ x (by decide) (by decide) (by decide) hlo hhi

structure LufState where
  parent : Nat → Nat
  delta : Nat → Int

def LufState.Sound (st : LufState) (env : Nat → Int) : Prop :=
  ∀ x, env x = env (st.parent x) + st.delta x

def LufState.findFuel (st : LufState) : Nat → Nat → Nat × Int
  | 0, x => (x, 0)
  | fuel + 1, x =>
    if st.parent x = x then (x, 0)
    else
      let res := st.findFuel fuel (st.parent x)
      (res.1, st.delta x + res.2)

def LufState.compress (st : LufState) (fuel x : Nat) : LufState :=
  let res := st.findFuel fuel x
  { parent := fun v => if v = x then res.1 else st.parent v
    delta := fun v => if v = x then res.2 else st.delta v }

def LufState.diff (st : LufState) (fuel a b : Nat) : Option Int :=
  let ra := st.findFuel fuel a
  let rb := st.findFuel fuel b
  if ra.1 = rb.1 then some (ra.2 - rb.2) else none

theorem luf_findFuel_sound (st : LufState) (env : Nat → Int) (hsound : st.Sound env) :
    ∀ (fuel x : Nat), env x = env (st.findFuel fuel x).1 + (st.findFuel fuel x).2
  | 0, x => (Int.add_zero (env x)).symm
  | fuel + 1, x => by
    change env x =
      env (if st.parent x = x then (x, 0)
           else ((st.findFuel fuel (st.parent x)).1,
                 st.delta x + (st.findFuel fuel (st.parent x)).2)).1 +
      (if st.parent x = x then (x, 0)
       else ((st.findFuel fuel (st.parent x)).1,
             st.delta x + (st.findFuel fuel (st.parent x)).2)).2
    by_cases hself : st.parent x = x
    · rw [ite_eq_left_of_eq_true _ _ (eq_true hself)]
      exact (Int.add_zero (env x)).symm
    · rw [ite_eq_right_of_eq_false _ _ (eq_false hself)]
      have ih := luf_findFuel_sound st env hsound fuel (st.parent x)
      have hx := hsound x
      dsimp only
      rw [hx, ih, Int.add_assoc, Int.add_comm (st.findFuel fuel (st.parent x)).2 (st.delta x)]

theorem luf_diff_sound (st : LufState) (env : Nat → Int) (fuel a b : Nat) (d : Int)
    (hsound : st.Sound env) (hdiff : st.diff fuel a b = some d) :
    env a - env b = d := by
  change (if (st.findFuel fuel a).1 = (st.findFuel fuel b).1
          then some ((st.findFuel fuel a).2 - (st.findFuel fuel b).2)
          else none) = some d at hdiff
  by_cases hroot : (st.findFuel fuel a).1 = (st.findFuel fuel b).1
  · rw [ite_eq_left_of_eq_true _ _ (eq_true hroot)] at hdiff
    injection hdiff with hd
    have ha := luf_findFuel_sound st env hsound fuel a
    have hb := luf_findFuel_sound st env hsound fuel b
    rw [hroot] at ha
    rw [ha, hb, ← hd]
    rw [Int.sub_eq_add_neg, Int.neg_add, Int.add_assoc,
        Int.add_comm (st.findFuel fuel a).2, ← Int.add_assoc,
        ← Int.add_assoc (env (st.findFuel fuel b).1),
        Int.add_right_neg, Int.zero_add, Int.add_comm, ← Int.sub_eq_add_neg]
  · rw [ite_eq_right_of_eq_false _ _ (eq_false hroot)] at hdiff
    cases hdiff

theorem luf_path_compression_preserves_affine_diff
    (st : LufState) (env : Nat → Int) (fuel x a b : Nat)
    (hsound : st.Sound env) :
    let st' := st.compress fuel x
    st'.Sound env ∧
    (∀ d, st'.diff fuel a b = some d → env a - env b = d) := by
  intro st'
  have hsound' : st'.Sound env := by
    intro v
    change env v = env (if v = x then (st.findFuel fuel x).1 else st.parent v) +
      (if v = x then (st.findFuel fuel x).2 else st.delta v)
    by_cases hv : v = x
    · subst hv
      rw [ite_eq_left_of_eq_true _ _ (eq_true rfl), ite_eq_left_of_eq_true _ _ (eq_true rfl)]
      exact luf_findFuel_sound st env hsound fuel v
    · rw [ite_eq_right_of_eq_false _ _ (eq_false hv), ite_eq_right_of_eq_false _ _ (eq_false hv)]
      exact hsound v
  exact ⟨hsound', fun d hd => luf_diff_sound st' env fuel a b d hsound' hd⟩

structure RHSlot where
  key : Nat
  psl : Nat
  deriving DecidableEq, Repr

def rhBackshift : List (Option RHSlot) → List (Option RHSlot)
  | [] => []
  | [_] => [none]
  | _ :: none :: rest => none :: none :: rest
  | _ :: some s :: rest =>
    if s.psl = 0 then
      none :: some s :: rest
    else
      some { s with psl := s.psl - 1 } :: rhBackshift (some s :: rest)

def rhProbeLookup (k : Nat) : Nat → List (Option RHSlot) → Bool
  | _, [] => false
  | _, none :: _ => false
  | dist, some s :: rest =>
    if s.psl < dist then false
    else if s.key = k then true
    else rhProbeLookup k (dist + 1) rest

def rhTaggedView (tag : Nat → UInt8) (key : Nat) : Nat → List (Option RHSlot) → Option RHSlot
  | _, [] => none
  | _, none :: _ => none
  | dist, some slot :: rest =>
    if slot.psl < dist then none
    else if tag slot.key = tag key ∧ slot.key = key then some slot
    else rhTaggedView tag key (dist + 1) rest

theorem tagged_view_matches_probe (tag : Nat → UInt8) (key : Nat)
    (before after : RHSlot → List UInt8) (dist : Nat) (slots : List (Option RHSlot))
    (frozen : ∀ s, some s ∈ slots → before s = after s) :
    (rhTaggedView tag key dist slots).isSome = rhProbeLookup key dist slots ∧
    ∀ s, rhTaggedView tag key dist slots = some s →
      some s ∈ slots ∧ s.key = key ∧ before s = after s := by
  induction slots generalizing dist with
  | nil => exact ⟨rfl, fun _ h => by cases h⟩
  | cons head rest ih =>
    cases head with
    | none => exact ⟨rfl, fun _ h => by cases h⟩
    | some slot =>
      rw [rhTaggedView, rhProbeLookup]
      by_cases stop : slot.psl < dist
      · rw [ite_eq_left stop, ite_eq_left stop]
        exact ⟨rfl, fun _ h => by cases h⟩
      rw [ite_eq_right stop, ite_eq_right stop]
      by_cases equal : slot.key = key
      · have hit : tag slot.key = tag key ∧ slot.key = key := ⟨congrArg tag equal, equal⟩
        rw [ite_eq_left hit, ite_eq_left equal]
        refine ⟨rfl, ?_⟩
        intro s found
        cases found
        exact ⟨List.Mem.head _, equal, frozen slot (List.Mem.head _)⟩
      · have miss : ¬(tag slot.key = tag key ∧ slot.key = key) := fun h => equal h.2
        rw [ite_eq_right miss, ite_eq_right equal]
        have tail := ih (dist + 1) (fun s h => frozen s (List.Mem.tail _ h))
        refine ⟨tail.1, ?_⟩
        intro s found
        have h := tail.2 s found
        exact ⟨List.Mem.tail _ h.1, h.2⟩

def rhContainsKey (k : Nat) : List (Option RHSlot) → Prop
  | [] => False
  | none :: rest => rhContainsKey k rest
  | some s :: rest => s.key = k ∨ rhContainsKey k rest

theorem rhBackshift_preserves_other_true :
    ∀ (rest : List (Option RHSlot)) (del : RHSlot) (k d : Nat),
      del.key ≠ k →
      rhProbeLookup k d (some del :: rest) = true →
      rhProbeLookup k d (rhBackshift (some del :: rest)) = true
  | [], del, k, d, hne, hlook => by
    change (if del.psl < d then false else if del.key = k then true else false) = true at hlook
    by_cases hlt : del.psl < d
    · rw [ite_eq_left_of_eq_true _ _ (eq_true hlt)] at hlook
      cases hlook
    · rw [ite_eq_right_of_eq_false _ _ (eq_false hlt)] at hlook
      rw [ite_eq_right_of_eq_false _ _ (eq_false hne)] at hlook
      cases hlook
  | none :: tail, del, k, d, hne, hlook => by
    change (if del.psl < d then false else if del.key = k then true else false) = true at hlook
    by_cases hlt : del.psl < d
    · rw [ite_eq_left_of_eq_true _ _ (eq_true hlt)] at hlook
      cases hlook
    · rw [ite_eq_right_of_eq_false _ _ (eq_false hlt)] at hlook
      rw [ite_eq_right_of_eq_false _ _ (eq_false hne)] at hlook
      cases hlook
  | some s :: tail, del, k, d, hne, hlook => by
    have hnext : rhProbeLookup k (d + 1) (some s :: tail) = true := by
      change (if del.psl < d then false
              else if del.key = k then true
              else rhProbeLookup k (d + 1) (some s :: tail)) = true at hlook
      by_cases hlt : del.psl < d
      · rw [ite_eq_left_of_eq_true _ _ (eq_true hlt)] at hlook
        cases hlook
      · rw [ite_eq_right_of_eq_false _ _ (eq_false hlt)] at hlook
        rw [ite_eq_right_of_eq_false _ _ (eq_false hne)] at hlook
        exact hlook
    have hsge : ¬ (s.psl < d + 1) := by
      intro hbad
      change (if s.psl < d + 1 then false
              else if s.key = k then true
              else rhProbeLookup k (d + 2) tail) = true at hnext
      rw [ite_eq_left_of_eq_true _ _ (eq_true hbad)] at hnext
      cases hnext
    have hs_pos : s.psl ≠ 0 := by
      intro hz
      apply hsge
      rw [hz]
      exact Nat.zero_lt_succ d
    have hdec_nlt : ¬ (s.psl - 1 < d) := by
      intro hlt2
      apply hsge
      have hge1 : 1 ≤ s.psl := Nat.pos_of_ne_zero hs_pos
      have hadd := Nat.add_lt_add_right hlt2 1
      rw [Nat.sub_add_cancel hge1] at hadd
      exact hadd
    change rhProbeLookup k d
      (if s.psl = 0 then none :: some s :: tail
       else some { s with psl := s.psl - 1 } :: rhBackshift (some s :: tail)) = true
    rw [ite_eq_right_of_eq_false _ _ (eq_false hs_pos)]
    change (if s.psl - 1 < d then false
            else if s.key = k then true
            else rhProbeLookup k (d + 1) (rhBackshift (some s :: tail))) = true
    rw [ite_eq_right_of_eq_false _ _ (eq_false hdec_nlt)]
    by_cases hsk : s.key = k
    · rw [ite_eq_left_of_eq_true _ _ (eq_true hsk)]
    · rw [ite_eq_right_of_eq_false _ _ (eq_false hsk)]
      exact rhBackshift_preserves_other_true tail s k (d + 1) hsk hnext

theorem rhBackshift_subset_rest :
    ∀ (rest : List (Option RHSlot)) (del : RHSlot) (k : Nat),
      rhContainsKey k (rhBackshift (some del :: rest)) →
      rhContainsKey k rest
  | [], _, _, h => by
    cases h
  | none :: tail, _, _, h => by
    exact h
  | some s :: tail, del, k, h => by
    change rhContainsKey k
      (if s.psl = 0 then none :: some s :: tail
       else some { s with psl := s.psl - 1 } :: rhBackshift (some s :: tail)) at h
    by_cases hz : s.psl = 0
    · rw [ite_eq_left_of_eq_true _ _ (eq_true hz)] at h
      exact h
    · rw [ite_eq_right_of_eq_false _ _ (eq_false hz)] at h
      cases h with
      | inl heq => exact Or.inl heq
      | inr htail => exact Or.inr (rhBackshift_subset_rest tail s k htail)

theorem rhProbeLookup_implies_contains :
    ∀ (xs : List (Option RHSlot)) (k d : Nat),
      rhProbeLookup k d xs = true → rhContainsKey k xs
  | [], _, _, h => by cases h
  | none :: _, _, _, h => by cases h
  | some s :: rest, k, d, h => by
    change (if s.psl < d then false
            else if s.key = k then true
            else rhProbeLookup k (d + 1) rest) = true at h
    by_cases hlt : s.psl < d
    · rw [ite_eq_left_of_eq_true _ _ (eq_true hlt)] at h
      cases h
    · rw [ite_eq_right_of_eq_false _ _ (eq_false hlt)] at h
      by_cases hsk : s.key = k
      · exact Or.inl hsk
      · rw [ite_eq_right_of_eq_false _ _ (eq_false hsk)] at h
        exact Or.inr (rhProbeLookup_implies_contains rest k (d + 1) h)

theorem robin_hood_backshift_preserves_lookup
    (del : RHSlot) (rest : List (Option RHSlot)) (d : Nat)
    (huniq : ¬ rhContainsKey del.key rest) :
    let after := rhBackshift (some del :: rest)
    rhProbeLookup del.key d after = false ∧
    (∀ k, k ≠ del.key →
      rhProbeLookup k d (some del :: rest) = true →
      rhProbeLookup k d after = true) := by
  intro after
  refine ⟨?_, ?_⟩
  · cases hres : rhProbeLookup del.key d after with
    | false => rfl
    | true =>
      have hc := rhProbeLookup_implies_contains after del.key d hres
      exact absurd (rhBackshift_subset_rest rest del del.key hc) huniq
  · intro k hne hlook
    exact rhBackshift_preserves_other_true rest del k d (fun h => hne h.symm) hlook

structure VfsEntry where
  pending : List Nat
  durable : Option (List Nat)
  dirty : Bool
  deriving DecidableEq, Repr

abbrev Vfs := Nat → Option VfsEntry

def Vfs.writeFile (v : Vfs) (p : Nat) (data : List Nat) : Vfs :=
  fun q =>
    if q = p then
      match v p with
      | none => some { pending := data, durable := none, dirty := true }
      | some e => some { e with pending := data, dirty := true }
    else v q

def Vfs.fsyncFile (v : Vfs) (p : Nat) : Vfs :=
  fun q =>
    if q = p then
      match v p with
      | none => none
      | some e => some { pending := e.pending, durable := some e.pending, dirty := false }
    else v q

def Vfs.atomicRename (v : Vfs) (src dst : Nat) : Vfs :=
  fun q =>
    if q = dst then v src
    else if q = src then none
    else v q

def Vfs.crashRecover (v : Vfs) (tearLen : Nat → Nat) : Vfs :=
  fun q =>
    match v q with
    | none => none
    | some e =>
      if e.dirty then
        match e.durable with
        | some d => some { pending := d, durable := some d, dirty := false }
        | none =>
          if tearLen q > 0 then
            let t := e.pending.take (tearLen q)
            some { pending := t, durable := some t, dirty := false }
          else none
      else
        match e.durable with
        | some d => some { pending := d, durable := some d, dirty := false }
        | none => none

theorem atomic_rename_preserves_durable_snapshot
    (v : Vfs) (src dst : Nat) (oldSnap newSnap : List Nat) (tearLen : Nat → Nat)
    (hne : dst ≠ src)
    (hold : v dst = some { pending := oldSnap, durable := some oldSnap, dirty := false }) :
    let v1 := v.writeFile src newSnap
    let v2 := v1.fsyncFile src
    let v3 := v2.atomicRename src dst
    v1.crashRecover tearLen dst =
      some { pending := oldSnap, durable := some oldSnap, dirty := false } ∧
    v2.crashRecover tearLen dst =
      some { pending := oldSnap, durable := some oldSnap, dirty := false } ∧
    v3.crashRecover tearLen dst =
      some { pending := newSnap, durable := some newSnap, dirty := false } := by
  intro v1 v2 v3
  have hv1_dst : v1 dst = some { pending := oldSnap, durable := some oldSnap, dirty := false } := by
    change (if dst = src then _ else v dst) = _
    rw [ite_eq_right_of_eq_false _ _ (eq_false hne)]
    exact hold
  have hv2_dst : v2 dst = some { pending := oldSnap, durable := some oldSnap, dirty := false } := by
    change (if dst = src then _ else v1 dst) = _
    rw [ite_eq_right_of_eq_false _ _ (eq_false hne)]
    exact hv1_dst
  have hv1_src : ∃ d, v1 src = some { pending := newSnap, durable := d, dirty := true } := by
    change ∃ d, (if src = src then
      match v src with
      | none => some { pending := newSnap, durable := none, dirty := true }
      | some e => some { e with pending := newSnap, dirty := true }
      else v src) = _
    rw [ite_eq_left_of_eq_true _ _ (eq_true rfl)]
    cases hvs : v src with
    | none => exact ⟨none, rfl⟩
    | some e => exact ⟨e.durable, rfl⟩
  have hv2_src : v2 src = some { pending := newSnap, durable := some newSnap, dirty := false } := by
    rcases hv1_src with ⟨d, h1⟩
    change (if src = src then
      match v1 src with
      | none => none
      | some e => some { pending := e.pending, durable := some e.pending, dirty := false }
      else v1 src) = _
    rw [ite_eq_left_of_eq_true _ _ (eq_true rfl), h1]
  have hv3_dst : v3 dst = some { pending := newSnap, durable := some newSnap, dirty := false } := by
    change (if dst = dst then v2 src else if dst = src then none else v2 dst) = _
    rw [ite_eq_left_of_eq_true _ _ (eq_true rfl)]
    exact hv2_src
  refine ⟨?_, ?_, ?_⟩
  · unfold Vfs.crashRecover
    rw [hv1_dst]
    rfl
  · unfold Vfs.crashRecover
    rw [hv2_dst]
    rfl
  · unfold Vfs.crashRecover
    rw [hv3_dst]
    rfl

inductive SsoBytes where
  | inline (len : Nat) (hle : len ≤ 23)
  | heap (ptr : Loc) (len : Nat)
  deriving DecidableEq, Repr

def SsoBytes.empty : SsoBytes :=
  .inline 0 (by decide)

def SsoBytes.liveAllocs : SsoBytes → Nat
  | .inline _ _ => 0
  | .heap _ _ => 1

def SsoBytes.moveOut (b : SsoBytes) : SsoBytes × SsoBytes :=
  (b, SsoBytes.empty)

def SsoBytes.drop (b : SsoBytes) (s : Store) : SsoBytes × Store :=
  match b with
  | .inline _ _ => (SsoBytes.empty, s)
  | .heap l _ => (SsoBytes.empty, s.freeLoc l)

def SsoBytes.ownedLocs : SsoBytes → List Loc
  | .inline _ _ => []
  | .heap l _ => [l]

structure SsoAssignment where
  src : SsoBytes
  dst : SsoBytes
  store : Store

def SsoBytes.overwrite (b dst : SsoBytes) (s : Store) : SsoAssignment :=
  let moved := b.moveOut
  { src := moved.2, dst := moved.1, store := (dst.drop s).2 }

def SsoAssignment.unwind (a : SsoAssignment) (rest : List Loc) : Store × List Loc :=
  unwindWithTrace a.store [] (a.dst.ownedLocs ++ a.src.ownedLocs ++ rest)

def SsoBytes.OverwriteUnwindSafe (b : SsoBytes) (s : Store) : Prop :=
  ∀ (dst : SsoBytes) (rest : List Loc),
    let a := b.overwrite dst s
    let out := a.unwind rest
    let owned := dst.ownedLocs ++ (b.ownedLocs ++ rest)
    a.src = SsoBytes.empty ∧ a.dst = b ∧
    (∀ l r p, l ∈ dst.ownedLocs → s l = some { region := r, state := .alive p } →
      a.store l = some { region := r, state := .freed }) ∧
    (∀ l, l ∉ dst.ownedLocs → a.store l = s l) ∧
    out.2 = b.ownedLocs ++ rest ∧
    (∀ l r p, l ∈ owned → s l = some { region := r, state := .alive p } →
      out.1 l = some { region := r, state := .freed }) ∧
    (∀ l, l ∉ owned → out.1 l = s l)

private theorem unwind_frees_in_region (stack : List Loc) (s : Store) (l : Loc) (r : Reg)
    (hm : l ∈ stack) (st : SlotState) (hs : s l = some { region := r, state := st }) :
    unwindCleanups s stack l = some { region := r, state := .freed } := by
  induction stack generalizing s st with
  | nil => cases hm
  | cons target rest ih =>
    by_cases heq : l = target
    · subst target
      exact unwindCleanups_preserves_freed rest _ l r (by simp [Store.freeLoc, hs])
    · exact ih (s.freeLoc target) (List.mem_cons.mp hm |>.resolve_left heq) st
        ((freeLoc_preserves_other s target l heq).trans hs)

private theorem sso_overwrite_unwind (b : SsoBytes) (s : Store) : b.OverwriteUnwindSafe s := by
  intro dst rest
  let a := b.overwrite dst s
  let owned := dst.ownedLocs ++ (b.ownedLocs ++ rest)
  have hdrop : a.store = unwindCleanups s dst.ownedLocs := by cases dst <;> rfl
  have hout : a.unwind rest = (unwindCleanups s owned, b.ownedLocs ++ rest) := by
    unfold SsoAssignment.unwind
    rw [unwindWithTrace_acc]
    let stack := (b.ownedLocs ++ []) ++ rest
    change (unwindCleanups a.store stack, stack) = _
    dsimp only [stack]
    rw [List.append_nil, hdrop]
    cases dst <;> rfl
  refine ⟨rfl, rfl, ?_, ?_, congrArg Prod.snd hout, ?_, ?_⟩
  · intro l r p hm hs
    change a.store l = _
    rw [hdrop]
    exact unwind_frees_in_region _ s l r hm (.alive p) hs
  · intro l hn
    change a.store l = _
    rw [hdrop]
    exact unwindCleanups_preserves_outer _ s l hn
  · intro l r p hm hs
    change (a.unwind rest).1 l = _
    rw [hout]
    exact unwind_frees_in_region _ s l r hm (.alive p) hs
  · intro l hn
    change (a.unwind rest).1 l = _
    rw [hout]
    exact unwindCleanups_preserves_outer _ s l hn

theorem sso_move_drop_zero_leak (b : SsoBytes) (s : Store)
    (hlive : ∀ l len, b = .heap l len → ∃ r p, s l = some { region := r, state := .alive p }) :
    let moved := b.moveOut
    let afterSrcDrop := moved.2.drop s
    let afterDstDrop := moved.1.drop afterSrcDrop.2
    let afterSecondDrop := afterDstDrop.1.drop afterDstDrop.2
    moved.2.liveAllocs = 0 ∧
    afterSrcDrop.2 = s ∧
    afterDstDrop.1.liveAllocs = 0 ∧
    afterSecondDrop = afterDstDrop ∧
    (∀ l len, b = .heap l len →
      (∃ r, afterDstDrop.2 l = some { region := r, state := .freed }) ∧
      (∀ other, other ≠ l → afterDstDrop.2 other = s other)) ∧
    b.OverwriteUnwindSafe s := by
  have hsafe := sso_overwrite_unwind b s
  cases b with
  | inline len hle =>
    refine ⟨rfl, rfl, rfl, rfl, ?_, hsafe⟩
    intro l n h
    cases h
  | heap ptr len =>
    refine ⟨rfl, rfl, rfl, rfl, ?_, hsafe⟩
    intro l n heq
    injection heq with hl _
    subst hl
    rcases hlive ptr len rfl with ⟨r, p, hsl⟩
    refine ⟨⟨r, ?_⟩, ?_⟩
    · unfold SsoBytes.moveOut SsoBytes.drop SsoBytes.empty Store.freeLoc
      simp [hsl]
    · intro other hne
      unfold SsoBytes.moveOut SsoBytes.drop SsoBytes.empty Store.freeLoc
      simp [hne]

structure LoopFrame where
  loopDepth : Nat
  managed : List Loc
  unmanagedLive : List Loc
  deriving DecidableEq, Repr

def LoopFrame.r201Checked (f : LoopFrame) : Bool :=
  f.unmanagedLive.isEmpty

def Store.WellTrackedInLoop (s : Store) (f : LoopFrame) : Prop :=
  ∀ l r p, s l = some { region := r, state := .alive p } → r ≥ f.loopDepth →
    l ∈ f.managed ∨ l ∈ f.unmanagedLive

def unwindLoopToBase (s : Store) (outerStack loopAllocs : List Loc) :
    Store × List Loc × List Loc :=
  let fullStack := pushCleanups outerStack loopAllocs
  let localCount := loopAllocs.length
  let localSlice := fullStack.take localCount
  let remStack := fullStack.drop localCount
  let res := unwindWithTrace s [] localSlice
  (res.1, res.2, remStack)

theorem loop_break_preserves_lifo_cleanup
    (s : Store)
    (outerStack loopAllocs : List Loc)
    (f : LoopFrame)
    (hfman : f.managed = loopAllocs.reverse)
    (htrack : s.WellTrackedInLoop f)
    (hr201 : f.r201Checked = true)
    (hlocal : ∀ l, l ∈ loopAllocs → ∃ r p, s l = some { region := r, state := .alive p } ∧ r ≥ f.loopDepth) :
    let out := unwindLoopToBase s outerStack loopAllocs
    out.2.1 = loopAllocs.reverse ∧
    out.2.2 = outerStack ∧
    (∀ l r p, r ≥ f.loopDepth → out.1 l ≠ some { region := r, state := .alive p }) ∧
    (∀ outer r st, s outer = some { region := r, state := st } → r < f.loopDepth →
      out.1 outer = some { region := r, state := st }) := by
  have hpush : pushCleanups outerStack loopAllocs = loopAllocs.reverse ++ outerStack :=
    pushCleanups_acc outerStack loopAllocs
  have hlen : loopAllocs.reverse.length = loopAllocs.length := List.length_reverse
  have htake : (pushCleanups outerStack loopAllocs).take loopAllocs.length = loopAllocs.reverse := by
    rw [hpush, ← hlen, List.take_left]
  have hdrop : (pushCleanups outerStack loopAllocs).drop loopAllocs.length = outerStack := by
    rw [hpush, ← hlen, List.drop_left]
  have hman_local :
      ∀ l, l ∈ f.managed → ∃ r p, s l = some { region := r, state := .alive p } ∧ r ≥ f.loopDepth := by
    intro l hm
    rw [hfman] at hm
    exact hlocal l (List.mem_reverse.mp hm)
  have hiso :
      let iso : IsolateFrame :=
        { isoDepth := f.loopDepth, managed := f.managed, unmanagedLive := f.unmanagedLive }
      let sAfter := unwindCleanups s iso.managed
      (∀ l r p, r ≥ iso.isoDepth → sAfter l ≠ some { region := r, state := .alive p }) ∧
      (∀ outer r st, s outer = some { region := r, state := st } → r < iso.isoDepth →
        sAfter outer = some { region := r, state := st }) :=
    isolate_well_typed_zero_live_leaks s
      { isoDepth := f.loopDepth, managed := f.managed, unmanagedLive := f.unmanagedLive }
      htrack hr201 hman_local
  refine ⟨?_, ?_, ?_, ?_⟩
  · unfold unwindLoopToBase
    dsimp only
    rw [htake, unwindWithTrace_acc]
    simp
  · unfold unwindLoopToBase
    dsimp only
    rw [hdrop]
  · unfold unwindLoopToBase
    dsimp only
    rw [htake, unwindWithTrace_acc, ← hfman]
    exact hiso.1
  · unfold unwindLoopToBase
    dsimp only
    rw [htake, unwindWithTrace_acc, ← hfman]
    exact hiso.2

structure Ieee64 where
  sign : Bool
  exp : Nat
  mant : Nat
  deriving DecidableEq, Repr

def Ieee64.Valid (x : Ieee64) : Prop :=
  x.exp < 2048 ∧ x.mant < 4503599627370496

def Ieee64.isNaN (x : Ieee64) : Bool :=
  decide (x.exp = 2047 ∧ x.mant > 0)

def Ieee64.isZero (x : Ieee64) : Bool :=
  decide (x.exp = 0 ∧ x.mant = 0)

def Ieee64.canon (x : Ieee64) : Ieee64 :=
  if x.isNaN then { sign := false, exp := 2047, mant := 2251799813685248 }
  else if x.isZero then { sign := false, exp := 0, mant := 0 }
  else x

def Ieee64.magKey (x : Ieee64) : Nat :=
  x.exp * 4503599627370496 + x.mant

def Ieee64.orderKey (x : Ieee64) : Nat :=
  let c := x.canon
  if c.sign then 9223372036854775807 - c.magKey
  else 9223372036854775808 + c.magKey

def Ieee64.totalEq (a b : Ieee64) : Bool :=
  decide (a.orderKey = b.orderKey)

def Ieee64.totalLe (a b : Ieee64) : Prop :=
  a.orderKey ≤ b.orderKey

def Ieee64.totalCmp (a b : Ieee64) : Ordering :=
  if a.orderKey < b.orderKey then Ordering.lt
  else if b.orderKey < a.orderKey then Ordering.gt
  else Ordering.eq

theorem ieee64_canon_valid (x : Ieee64) (hv : x.Valid) : x.canon.Valid := by
  unfold Ieee64.canon Ieee64.Valid
  split
  · decide
  · split
    · decide
    · exact hv

theorem ieee64_mag_bound (e m : Nat) (he : e < 2048) (hm : m < 4503599627370496) :
    e * 4503599627370496 + m ≤ 9223372036854775807 := by
  have h1 : e ≤ 2047 := Nat.le_of_lt_succ he
  have h2 : e * 4503599627370496 ≤ 2047 * 4503599627370496 := Nat.mul_le_mul_right _ h1
  have h3 : m ≤ 4503599627370495 := Nat.le_of_lt_succ hm
  exact Nat.add_le_add h2 h3

theorem ieee64_mag_inj (ea ma eb mb : Nat)
    (hma : ma < 4503599627370496) (hmb : mb < 4503599627370496)
    (heq : ea * 4503599627370496 + ma = eb * 4503599627370496 + mb) :
    ea = eb ∧ ma = mb := by
  have he : ea = eb := by
    rcases Nat.lt_trichotomy ea eb with hlt | heq' | hgt
    · have h1 : ea * 4503599627370496 + ma < (ea + 1) * 4503599627370496 := by
        rw [Nat.succ_mul]
        exact Nat.add_lt_add_left hma _
      have h2 : (ea + 1) * 4503599627370496 ≤ eb * 4503599627370496 :=
        Nat.mul_le_mul_right _ hlt
      have h3 : eb * 4503599627370496 ≤ eb * 4503599627370496 + mb := Nat.le_add_right _ _
      exact absurd heq (Nat.ne_of_lt (Nat.lt_of_lt_of_le h1 (Nat.le_trans h2 h3)))
    · exact heq'
    · have h1 : eb * 4503599627370496 + mb < (eb + 1) * 4503599627370496 := by
        rw [Nat.succ_mul]
        exact Nat.add_lt_add_left hmb _
      have h2 : (eb + 1) * 4503599627370496 ≤ ea * 4503599627370496 :=
        Nat.mul_le_mul_right _ hgt
      have h3 : ea * 4503599627370496 ≤ ea * 4503599627370496 + ma := Nat.le_add_right _ _
      exact absurd heq.symm (Nat.ne_of_lt (Nat.lt_of_lt_of_le h1 (Nat.le_trans h2 h3)))
  subst he
  exact ⟨rfl, Nat.add_left_cancel heq⟩

theorem nat_sub_inj (k x y : Nat) (hx : x ≤ k) (hy : y ≤ k) (h : k - x = k - y) : x = y := by
  have h1 : k = (k - y) + x := by
    have h0 : (k - x) + x = (k - y) + x := congrArg (· + x) h
    rw [Nat.sub_add_cancel hx] at h0
    exact h0
  have h2 : (k - y) + y = k := Nat.sub_add_cancel hy
  exact (Nat.add_left_cancel (h2.trans h1)).symm

theorem ieee64_orderKey_injective_on_canon
    (a b : Ieee64) (hva : a.Valid) (hvb : b.Valid)
    (heq : a.orderKey = b.orderKey) :
    a.canon = b.canon := by
  have hca : a.canon.Valid := ieee64_canon_valid a hva
  have hcb : b.canon.Valid := ieee64_canon_valid b hvb
  rcases hca with ⟨hea, hma⟩
  rcases hcb with ⟨heb, hmb⟩
  unfold Ieee64.orderKey Ieee64.magKey at heq
  generalize a.canon = ca at heq hea hma ⊢
  generalize b.canon = cb at heq heb hmb ⊢
  cases ca with
  | mk sa ea ma =>
    cases cb with
    | mk sb eb mb =>
      cases sa <;> cases sb
      · simp at heq
        rcases ieee64_mag_inj ea ma eb mb hma hmb heq with ⟨rfl, rfl⟩
        rfl
      · simp at heq
        have hlt : 9223372036854775807 - (eb * 4503599627370496 + mb) <
            9223372036854775808 + (ea * 4503599627370496 + ma) :=
          Nat.lt_of_le_of_lt (Nat.sub_le _ _)
            (Nat.lt_of_lt_of_le (Nat.lt_succ_self _) (Nat.le_add_right _ _))
        exact absurd heq (Nat.ne_of_gt hlt)
      · simp at heq
        have hlt : 9223372036854775807 - (ea * 4503599627370496 + ma) <
            9223372036854775808 + (eb * 4503599627370496 + mb) :=
          Nat.lt_of_le_of_lt (Nat.sub_le _ _)
            (Nat.lt_of_lt_of_le (Nat.lt_succ_self _) (Nat.le_add_right _ _))
        exact absurd heq (Nat.ne_of_lt hlt)
      · simp at heq
        have hba := ieee64_mag_bound ea ma hea hma
        have hbb := ieee64_mag_bound eb mb heb hmb
        have hmag : ea * 4503599627370496 + ma = eb * 4503599627370496 + mb :=
          nat_sub_inj 9223372036854775807 _ _ hba hbb heq
        rcases ieee64_mag_inj ea ma eb mb hma hmb hmag with ⟨rfl, rfl⟩
        rfl

theorem float_total_order_sound
    (a b c : Ieee64)
    (hva : a.Valid) (hvb : b.Valid) :
    a.totalLe a ∧
    (a.totalLe b → b.totalLe c → a.totalLe c) ∧
    (a.totalLe b ∨ b.totalLe a) ∧
    (a.totalLe b → b.totalLe a → a.canon = b.canon) ∧
    (({ sign := true, exp := 0, mant := 0 } : Ieee64).orderKey =
      ({ sign := false, exp := 0, mant := 0 } : Ieee64).orderKey) ∧
    (∀ x y : Ieee64, x.isNaN = true → y.isNaN = true →
      x.orderKey = y.orderKey ∧
      ({ sign := false, exp := 2047, mant := 0 } : Ieee64).orderKey < x.orderKey) ∧
    ((a.totalEq b = true ↔ a.totalCmp b = .eq) ∧
      (a.totalEq b = true → a.orderKey = b.orderKey)) := by
  refine ⟨Nat.le_refl _, fun h1 h2 => Nat.le_trans h1 h2, Nat.le_total _ _, ?_, rfl, ?_, ?_⟩
  · intro h1 h2
    exact ieee64_orderKey_injective_on_canon a b hva hvb (Nat.le_antisymm h1 h2)
  · intro x y hx hy
    have hkx : x.orderKey = 9223372036854775808 + (2047 * 4503599627370496 + 2251799813685248) := by
      unfold Ieee64.orderKey Ieee64.canon Ieee64.magKey
      simp [hx]
    have hky : y.orderKey = 9223372036854775808 + (2047 * 4503599627370496 + 2251799813685248) := by
      unfold Ieee64.orderKey Ieee64.canon Ieee64.magKey
      simp [hy]
    rw [hkx, hky]
    refine ⟨rfl, ?_⟩
    decide
  · refine ⟨?_, ?_⟩
    · unfold Ieee64.totalEq Ieee64.totalCmp
      simp only [decide_eq_true_eq]
      constructor
      · intro heq
        rw [heq]
        simp
      · intro hcmp
        split at hcmp
        · cases hcmp
        · split at hcmp
          · cases hcmp
          · exact Nat.le_antisymm (Nat.le_of_not_lt ‹¬b.orderKey < a.orderKey›)
              (Nat.le_of_not_lt ‹¬a.orderKey < b.orderKey›)
    · unfold Ieee64.totalEq
      exact of_decide_eq_true

structure CaptureRef where
  frameDepth : Nat
  slotId : Nat
  isMut : Bool
deriving DecidableEq, Repr

structure LocalClosure where
  originDepth : Nat
  captures : List CaptureRef
  capMask : Nat
  mayPanic : Bool
deriving DecidableEq, Repr

def CaptureRef.liveAt (activeDepth : Nat) (r : CaptureRef) : Prop :=
  r.frameDepth ≤ activeDepth

def LocalClosure.capturesWithin (c : LocalClosure) : Prop :=
  ∀ r, r ∈ c.captures → r.frameDepth ≤ c.originDepth

def LocalClosure.nonEscapingAt (c : LocalClosure) (callDepth : Nat) : Prop :=
  c.originDepth ≤ callDepth

def LocalClosure.allCapturesLive (activeDepth : Nat) (c : LocalClosure) : Prop :=
  ∀ r, r ∈ c.captures → r.liveAt activeDepth

def LocalClosure.effectsValid
    (c : LocalClosure) (callerCaps : Nat) (paramAllowsPanic : Bool) : Prop :=
  (c.capMask &&& callerCaps) = c.capMask ∧
  (c.mayPanic = true → paramAllowsPanic = true)

def LocalClosure.disjointFromMut (c : LocalClosure) (target : CaptureRef) : Prop :=
  ∀ r, r ∈ c.captures → r.frameDepth ≠ target.frameDepth ∨ r.slotId ≠ target.slotId

theorem non_escaping_closure_frame_sound
    (c : LocalClosure)
    (callDepth calleeDepth callerCaps : Nat)
    (paramAllowsPanic : Bool)
    (mutTarget : CaptureRef)
    (hcap : c.capturesWithin)
    (hnesc : c.nonEscapingAt callDepth)
    (hcall : callDepth ≤ calleeDepth)
    (heff : c.effectsValid callerCaps paramAllowsPanic)
    (hdisj : c.disjointFromMut mutTarget) :
    c.allCapturesLive calleeDepth ∧
    c.allCapturesLive callDepth ∧
    (paramAllowsPanic = false → c.mayPanic = false) ∧
    (c.capMask &&& callerCaps) = c.capMask ∧
    (∀ r, r ∈ c.captures →
      ¬(r.frameDepth = mutTarget.frameDepth ∧ r.slotId = mutTarget.slotId)) ∧
    (∀ (origin deeper : List Nat) (r : CaptureRef), r ∈ c.captures →
      c.originDepth < origin.length →
      ∃ id, origin[r.frameDepth]? = some id ∧ (origin ++ deeper)[r.frameDepth]? = some id ∧
        ∀ (later : List Nat) (other : Nat), later[r.frameDepth]? = some other → other ≠ id →
          later[r.frameDepth]? ≠ some id) := by
  refine ⟨?_, ?_, ?_, heff.1, ?_, ?_⟩
  · intro r hr
    exact Nat.le_trans (hcap r hr) (Nat.le_trans hnesc hcall)
  · intro r hr
    exact Nat.le_trans (hcap r hr) hnesc
  · intro hnp
    cases hp : c.mayPanic
    · rfl
    · have hcontra := heff.2 hp
      rw [hnp] at hcontra
      cases hcontra
  · intro r hr hpair
    rcases hdisj r hr with hfd | hsid
    · exact hfd hpair.1
    · exact hsid hpair.2
  · intro origin deeper r hr hd
    have h := Nat.lt_of_le_of_lt (hcap r hr) hd
    have lookup : origin[r.frameDepth]? = some origin[r.frameDepth] :=
      List.getElem?_eq_some_iff.mpr ⟨h, rfl⟩
    refine ⟨_, lookup, (List.getElem?_append_left h).trans lookup, ?_⟩
    intro later other hother hne same
    exact hne (Option.some.inj (hother.symm.trans same))

inductive PathSeg where
  | name (id : Nat)
  | dot
  | parent
  | absRoot
  | symlink (target : List Nat)
deriving DecidableEq, Repr

def PathSeg.isSafeName : PathSeg → Bool
  | .name _ => true
  | _ => false

def dirCapAccept : List PathSeg → Bool
  | [] => true
  | s :: rest => s.isSafeName && dirCapAccept rest

def resolvePath (cur : List Nat) : List PathSeg → Option (List Nat)
  | [] => some cur
  | .name id :: rest => resolvePath (cur ++ [id]) rest
  | .dot :: rest => resolvePath cur rest
  | .parent :: rest => resolvePath cur.dropLast rest
  | .absRoot :: rest => resolvePath [] rest
  | .symlink target :: rest => resolvePath target rest

def confinedSteps (base cur : List Nat) : List PathSeg → Prop
  | [] => ∃ tail, cur = base ++ tail
  | s :: rest =>
    (∃ tail, cur = base ++ tail) ∧
    match s with
    | .name id => confinedSteps base (cur ++ [id]) rest
    | .dot => confinedSteps base cur rest
    | .parent => confinedSteps base cur.dropLast rest
    | .absRoot => confinedSteps base [] rest
    | .symlink target => confinedSteps base target rest

theorem dir_cap_accept_walk_confined
    (base tail : List Nat) (segs : List PathSeg)
    (hacc : dirCapAccept segs = true) :
    (∃ out ext, resolvePath (base ++ tail) segs = some out ∧ out = base ++ ext) ∧
    confinedSteps base (base ++ tail) segs := by
  induction segs generalizing tail with
  | nil =>
    exact ⟨⟨base ++ tail, tail, rfl, rfl⟩, ⟨tail, rfl⟩⟩
  | cons s rest ih =>
    cases s with
    | name id =>
      have hrest : dirCapAccept rest = true := by
        unfold dirCapAccept PathSeg.isSafeName at hacc
        simpa using hacc
      have hstep := ih (tail ++ [id]) hrest
      have hassoc : base ++ tail ++ [id] = base ++ (tail ++ [id]) :=
        List.append_assoc base tail [id]
      constructor
      · rcases hstep.1 with ⟨out, ext, hres, hout⟩
        refine ⟨out, ext, ?_, hout⟩
        change resolvePath (base ++ tail ++ [id]) rest = some out
        rw [hassoc]
        exact hres
      · refine ⟨⟨tail, rfl⟩, ?_⟩
        change confinedSteps base (base ++ tail ++ [id]) rest
        rw [hassoc]
        exact hstep.2
    | dot =>
      unfold dirCapAccept PathSeg.isSafeName at hacc
      cases hacc
    | parent =>
      unfold dirCapAccept PathSeg.isSafeName at hacc
      cases hacc
    | absRoot =>
      unfold dirCapAccept PathSeg.isSafeName at hacc
      cases hacc
    | symlink target =>
      unfold dirCapAccept PathSeg.isSafeName at hacc
      cases hacc

theorem dir_cap_rejects_unsafe
    (segs : List PathSeg) (s : PathSeg)
    (hmem : s ∈ segs) (hbad : s.isSafeName = false) :
    dirCapAccept segs = false := by
  induction segs with
  | nil => cases hmem
  | cons x rest ih =>
    unfold dirCapAccept
    cases hmem with
    | head =>
      rw [hbad]
      rfl
    | tail _ htl =>
      rw [ih htl]
      cases x.isSafeName <;> rfl

theorem dir_cap_path_confinement
    (base : List Nat) (segs : List PathSeg) :
    (dirCapAccept segs = true →
      (∃ out ext, resolvePath base segs = some out ∧
        out = base ++ ext ∧ base.length ≤ out.length) ∧
      confinedSteps base base segs) ∧
    (∀ s, s ∈ segs →
      (s = .parent ∨ s = .absRoot ∨ (∃ tgt, s = .symlink tgt)) →
      dirCapAccept segs = false) := by
  constructor
  · intro hacc
    have hw := dir_cap_accept_walk_confined base [] segs hacc
    rw [List.append_nil] at hw
    rcases hw.1 with ⟨out, ext, hres, hout⟩
    refine ⟨⟨out, ext, hres, hout, ?_⟩, hw.2⟩
    rw [hout, List.length_append]
    exact Nat.le_add_right base.length ext.length
  · intro s hmem hkind
    have hbad : s.isSafeName = false := by
      rcases hkind with rfl | rfl | ⟨tgt, rfl⟩ <;> rfl
    exact dir_cap_rejects_unsafe segs s hmem hbad

def Ieee64.canonNaN (x : Ieee64) : Ieee64 :=
  if x.isNaN then { sign := false, exp := 2047, mant := 2251799813685248 }
  else x

theorem ieee64_canonNaN_idemp (x : Ieee64) : x.canonNaN.canonNaN = x.canonNaN := by
  unfold Ieee64.canonNaN
  cases h : x.isNaN
  · simp [h]
  · simp only [↓reduceIte]
    decide

theorem ieee64_canon_of_canonNaN (x : Ieee64) : x.canonNaN.canon = x.canon := by
  unfold Ieee64.canonNaN Ieee64.canon
  cases h : x.isNaN
  · simp [h]
  · simp only [↓reduceIte]
    decide

inductive FpExpr where
  | lit (v : Ieee64)
  | unary (op : Ieee64 → Ieee64) (e : FpExpr)
  | binary (op : Ieee64 → Ieee64 → Ieee64) (a b : FpExpr)
  | ternary (op : Ieee64 → Ieee64 → Ieee64 → Ieee64) (a b c : FpExpr)

def FpExpr.NaNInvariant : FpExpr → Prop
  | .lit _ => True
  | .unary op e =>
    (∀ x y : Ieee64, x.canonNaN = y.canonNaN → (op x).canonNaN = (op y).canonNaN) ∧
    e.NaNInvariant
  | .binary op a b =>
    (∀ x₁ x₂ y₁ y₂ : Ieee64,
      x₁.canonNaN = x₂.canonNaN → y₁.canonNaN = y₂.canonNaN →
      (op x₁ y₁).canonNaN = (op x₂ y₂).canonNaN) ∧
    a.NaNInvariant ∧ b.NaNInvariant
  | .ternary op a b c =>
    (∀ x₁ x₂ y₁ y₂ z₁ z₂ : Ieee64,
      x₁.canonNaN = x₂.canonNaN → y₁.canonNaN = y₂.canonNaN → z₁.canonNaN = z₂.canonNaN →
      (op x₁ y₁ z₁).canonNaN = (op x₂ y₂ z₂).canonNaN) ∧
    a.NaNInvariant ∧ b.NaNInvariant ∧ c.NaNInvariant

def FpExpr.evalRaw : FpExpr → Ieee64
  | .lit v => v
  | .unary op e => op e.evalRaw
  | .binary op a b => op a.evalRaw b.evalRaw
  | .ternary op a b c => op a.evalRaw b.evalRaw c.evalRaw

def FpExpr.evalPerOp : FpExpr → Ieee64
  | .lit v => v.canonNaN
  | .unary op e => (op e.evalPerOp).canonNaN
  | .binary op a b => (op a.evalPerOp b.evalPerOp).canonNaN
  | .ternary op a b c => (op a.evalPerOp b.evalPerOp c.evalPerOp).canonNaN

theorem fp_eval_boundary_canon_core (e : FpExpr) (hinv : e.NaNInvariant) :
    e.evalRaw.canonNaN = e.evalPerOp.canonNaN := by
  induction e with
  | lit v =>
    exact (ieee64_canonNaN_idemp v).symm
  | unary op a iha =>
    rcases hinv with ⟨hop, ha⟩
    have h1 := iha ha
    change (op a.evalRaw).canonNaN = (op a.evalPerOp).canonNaN.canonNaN
    rw [ieee64_canonNaN_idemp]
    exact hop a.evalRaw a.evalPerOp h1
  | binary op a b iha ihb =>
    rcases hinv with ⟨hop, ha, hb⟩
    have h1 := iha ha
    have h2 := ihb hb
    change (op a.evalRaw b.evalRaw).canonNaN = (op a.evalPerOp b.evalPerOp).canonNaN.canonNaN
    rw [ieee64_canonNaN_idemp]
    exact hop a.evalRaw a.evalPerOp b.evalRaw b.evalPerOp h1 h2
  | ternary op a b c iha ihb ihc =>
    rcases hinv with ⟨hop, ha, hb, hc⟩
    have h1 := iha ha
    have h2 := ihb hb
    have h3 := ihc hc
    change (op a.evalRaw b.evalRaw c.evalRaw).canonNaN =
      (op a.evalPerOp b.evalPerOp c.evalPerOp).canonNaN.canonNaN
    rw [ieee64_canonNaN_idemp]
    exact hop a.evalRaw a.evalPerOp b.evalRaw b.evalPerOp c.evalRaw c.evalPerOp h1 h2 h3

theorem fp_sign_change_boundary (f : Bool → Bool) (x : Ieee64) :
    ({ x with sign := f x.sign } : Ieee64).canonNaN =
      ({ x.canonNaN with sign := f x.canonNaN.sign } : Ieee64).canonNaN := by
  by_cases h : x.exp = 2047 ∧ x.mant > 0 <;> simp [Ieee64.canonNaN, Ieee64.isNaN, h]

theorem float_boundary_canon_equiv (e : FpExpr) (hinv : e.NaNInvariant) :
    e.evalRaw.canonNaN = e.evalPerOp.canonNaN ∧
    e.evalRaw.canon = e.evalPerOp.canon ∧
    e.evalRaw.orderKey = e.evalPerOp.orderKey ∧
    (∀ f : Bool → Bool,
      (FpExpr.unary (fun x => { x with sign := f x.sign }) e).NaNInvariant) := by
  have hcn := fp_eval_boundary_canon_core e hinv
  have hc : e.evalRaw.canon = e.evalPerOp.canon := by
    rw [← ieee64_canon_of_canonNaN e.evalRaw, ← ieee64_canon_of_canonNaN e.evalPerOp, hcn]
  have hok : e.evalRaw.orderKey = e.evalPerOp.orderKey := by
    unfold Ieee64.orderKey
    rw [hc]
  refine ⟨hcn, hc, hok, ?_⟩
  intro f
  refine ⟨?_, hinv⟩
  intro x y h
  rw [fp_sign_change_boundary f x, fp_sign_change_boundary f y, h]


inductive FiberScopePhase where
  | open
  | joining
  | joined
  | exited

inductive ScopedFiberPhase where
  | ready (home : Option Nat)
  | running (worker : Nat)
  | parked (worker : Nat)

inductive ScopedFiberPhase.Step : ScopedFiberPhase → ScopedFiberPhase → Prop where
  | dispatch (w : Nat) : Step (.ready none) (.running w)
  | resume (w : Nat) : Step (.ready (some w)) (.running w)
  | park (w : Nat) : Step (.running w) (.parked w)
  | wake (w : Nat) : Step (.parked w) (.ready (some w))

structure ScopedFiber where
  id : Nat
  borrows : List Nat
  owned : List Nat
  phase : ScopedFiberPhase

structure FiberScopeState where
  parent : FiberScopePhase
  outerFrames : List Nat
  innerFrames : List Nat
  availableOwned : List Nat
  pending : Nat
  active : List ScopedFiber
  started : List Nat
  completed : List Nat

def FiberScopeState.start (frames owned : List Nat) : FiberScopeState :=
  ⟨.open, frames, [], owned, 0, [], [], []⟩

def natNotIn (xs : List Nat) (x : Nat) : Bool :=
  match xs with
  | [] => true
  | y :: ys => if y = x then false else natNotIn ys x

private theorem natNotIn_true_imp_not_mem (xs : List Nat) (x : Nat)
    (h : natNotIn xs x = true) : x ∉ xs := by
  induction xs with
  | nil => intro hm; cases hm
  | cons y ys ih =>
    intro hm
    unfold natNotIn at h
    split at h
    · cases h
    · next hne =>
      rcases List.mem_cons.mp hm with rfl | hmem
      · exact hne rfl
      · exact ih h hmem

def filterNats (p : Nat → Bool) : List Nat → List Nat
  | [] => []
  | x :: xs => if p x then x :: filterNats p xs else filterNats p xs

private theorem filterNats_mem (p : Nat → Bool) (xs : List Nat) (x : Nat)
    (h : x ∈ filterNats p xs) : x ∈ xs ∧ p x = true := by
  induction xs with
  | nil => cases h
  | cons y ys ih =>
    unfold filterNats at h
    cases hp : p y
    · rw [hp] at h
      have ⟨hm, ht⟩ := ih h
      exact ⟨List.mem_cons_of_mem y hm, ht⟩
    · rw [hp] at h
      rcases List.mem_cons.mp h with rfl | hmem
      · exact ⟨List.mem_cons_self .., hp⟩
      · have ⟨hm, ht⟩ := ih hmem
        exact ⟨List.mem_cons_of_mem y hm, ht⟩

def natListUnique : List Nat → Prop
  | [] => True
  | x :: xs => x ∉ xs ∧ natListUnique xs

def FiberScopeState.ownedDisjoint (s : FiberScopeState) : Prop :=
  (∀ f, f ∈ s.active → natListUnique f.owned) ∧
  (∀ f r, f ∈ s.active → r ∈ f.owned → r ∉ s.availableOwned) ∧
  (∀ f g r, f ∈ s.active → g ∈ s.active → f.id ≠ g.id → r ∈ f.owned → r ∉ g.owned)

inductive FiberScopeStep : FiberScopeState → FiberScopeState → Prop where
  | pushInner {s : FiberScopeState} (openScope : s.parent = .open) (frame : Nat) :
      FiberScopeStep s { s with innerFrames := frame :: s.innerFrames }
  | popInner {s : FiberScopeState} {frame : Nat} {rest : List Nat}
      (openScope : s.parent = .open) (eq : s.innerFrames = frame :: rest) :
      FiberScopeStep s { s with innerFrames := rest }
  | spawn {s : FiberScopeState} {borrows owned : List Nat}
      (openScope : s.parent = .open)
      (live : ∀ frame, frame ∈ borrows → frame ∈ s.outerFrames)
      (hasOwned : ∀ r, r ∈ owned → r ∈ s.availableOwned)
      (nodupOwned : natListUnique owned) :
      FiberScopeStep s { s with
        availableOwned := filterNats (natNotIn owned) s.availableOwned
        pending := s.pending + 1
        active := ⟨s.started.length, borrows, owned, .ready none⟩ :: s.active
        started := s.started.length :: s.started }
  | schedule {s : FiberScopeState} {before after : List ScopedFiber}
      {f : ScopedFiber} {phase : ScopedFiberPhase}
      (decompose : s.active = before ++ f :: after)
      (step : ScopedFiberPhase.Step f.phase phase) :
      FiberScopeStep s { s with active := before ++ { f with phase } :: after }
  | finish {s : FiberScopeState} {before after : List ScopedFiber} {f : ScopedFiber}
      {worker : Nat} (decompose : s.active = before ++ f :: after)
      (running : f.phase = .running worker) :
      FiberScopeStep s { s with
        pending := s.pending - 1
        active := before ++ after
        completed := f.id :: s.completed }
  | beginJoin {s : FiberScopeState} (openScope : s.parent = .open)
      (innerClosed : s.innerFrames = []) :
      FiberScopeStep s { s with parent := .joining }
  | joined {s : FiberScopeState} (joining : s.parent = .joining) (empty : s.pending = 0) :
      FiberScopeStep s { s with parent := .joined }
  | unwind {s : FiberScopeState} (joined : s.parent = .joined) (count : Nat) :
      FiberScopeStep s { s with parent := .exited, outerFrames := s.outerFrames.drop count }

inductive FiberScopeReachable (frames owned : List Nat) : FiberScopeState → Prop where
  | start : FiberScopeReachable frames owned (.start frames owned)
  | step {s t : FiberScopeState} :
      FiberScopeReachable frames owned s → FiberScopeStep s t →
      FiberScopeReachable frames owned t

def FiberScopeState.Sound (s : FiberScopeState) : Prop :=
  s.pending = s.active.length ∧
  (∀ f, f ∈ s.active → ∀ frame, frame ∈ f.borrows → frame ∈ s.outerFrames) ∧
  (∀ f, f ∈ s.active → f.id < s.started.length) ∧
  (∀ id, id ∈ s.started → (∃ f, f ∈ s.active ∧ f.id = id) ∨ id ∈ s.completed) ∧
  s.ownedDisjoint ∧
  (s.parent = .joined ∨ s.parent = .exited → s.pending = 0)

private theorem fiber_scope_step_sound {s t : FiberScopeState}
    (hs : s.Sound) (transition : FiberScopeStep s t) : t.Sound := by
  rcases hs with ⟨hn, hlive, hlt, htracked, ⟨hnodup, hdisjAvail, hdisjPair⟩, hclosed⟩
  cases transition with
  | pushInner _ _ =>
    exact ⟨hn, hlive, hlt, htracked, ⟨hnodup, hdisjAvail, hdisjPair⟩, hclosed⟩
  | popInner _ _ =>
    exact ⟨hn, hlive, hlt, htracked, ⟨hnodup, hdisjAvail, hdisjPair⟩, hclosed⟩
  | @spawn borrows owned hopen hborrow hhas hnd =>
    refine ⟨by simp [hn], ?_, ?_, ?_, ⟨?_, ?_, ?_⟩, ?_⟩
    · intro f h
      rcases List.mem_cons.mp h with rfl | h
      · exact hborrow
      · exact hlive _ h
    · intro f h
      rcases List.mem_cons.mp h with rfl | h
      · exact Nat.lt_succ_self _
      · exact Nat.lt_succ_of_lt (hlt _ h)
    · intro id h
      rcases List.mem_cons.mp h with rfl | h
      · exact Or.inl ⟨_, List.mem_cons_self .., rfl⟩
      · rcases htracked _ h with ⟨f, hf, hid⟩ | hd
        · exact Or.inl ⟨f, List.mem_cons_of_mem _ hf, hid⟩
        · exact Or.inr hd
    · intro f h
      rcases List.mem_cons.mp h with rfl | h
      · exact hnd
      · exact hnodup _ h
    · intro f r h hr hmem
      have hf := filterNats_mem (natNotIn owned) s.availableOwned r hmem
      rcases List.mem_cons.mp h with rfl | h
      · exact natNotIn_true_imp_not_mem owned r hf.2 hr
      · exact hdisjAvail f r h hr hf.1
    · intro f g r hf hg hne hrf hrg
      rcases List.mem_cons.mp hf with rfl | hf
      · rcases List.mem_cons.mp hg with rfl | hg
        · exact hne rfl
        · exact hdisjAvail g r hg hrg (hhas r hrf)
      · rcases List.mem_cons.mp hg with rfl | hg
        · exact hdisjAvail f r hf hrf (hhas r hrg)
        · exact hdisjPair f g r hf hg hne hrf hrg
    · intro closed
      rcases closed with h | h <;> cases hopen.symm.trans h
  | @schedule before after original phase heq _ =>
    have mem_orig : ∀ f, f ∈ before ++ { original with phase } :: after →
        ∃ orig, orig ∈ s.active ∧ orig.id = f.id ∧ orig.borrows = f.borrows ∧
          orig.owned = f.owned := by
      intro f hf
      rcases List.mem_append.mp hf with hb | ha
      · exact ⟨f, heq.symm ▸ List.mem_append_left _ hb, rfl, rfl, rfl⟩
      · rcases List.mem_cons.mp ha with rfl | ha
        · exact ⟨original, heq.symm ▸ List.mem_append_right _ (List.mem_cons_self ..),
            rfl, rfl, rfl⟩
        · exact ⟨f, heq.symm ▸ List.mem_append_right _ (List.mem_cons_of_mem _ ha),
            rfl, rfl, rfl⟩
    refine ⟨?_, ?_, ?_, ?_, ⟨?_, ?_, ?_⟩, hclosed⟩
    · simpa only [heq, List.length_append, List.length_cons] using hn
    · intro f hf
      rcases mem_orig f hf with ⟨o, ho, _, hb, _⟩
      exact hb ▸ hlive o ho
    · intro f hf
      rcases mem_orig f hf with ⟨o, ho, hid, _, _⟩
      exact hid ▸ hlt o ho
    · intro id h
      rcases htracked id h with ⟨f, hf, hid⟩ | hd
      · rcases List.mem_append.mp (heq ▸ hf) with hb | ha
        · exact Or.inl ⟨_, List.mem_append_left _ hb, hid⟩
        · rcases List.mem_cons.mp ha with rfl | ha
          · exact Or.inl ⟨_, List.mem_append_right _ (List.mem_cons_self ..), hid⟩
          · exact Or.inl ⟨_, List.mem_append_right _ (List.mem_cons_of_mem _ ha), hid⟩
      · exact Or.inr hd
    · intro f hf
      rcases mem_orig f hf with ⟨o, ho, _, _, ho_own⟩
      exact ho_own ▸ hnodup o ho
    · intro f r hf hr
      rcases mem_orig f hf with ⟨o, ho, _, _, ho_own⟩
      exact hdisjAvail o r ho (ho_own ▸ hr)
    · intro f g r hf hg hne hrf hrg
      rcases mem_orig f hf with ⟨of, hof, hidf, _, hownf⟩
      rcases mem_orig g hg with ⟨og, hog, hidg, _, howng⟩
      exact hdisjPair of og r hof hog (by rw [hidf, hidg]; exact hne)
        (hownf ▸ hrf) (howng ▸ hrg)
  | @finish before after _ _ heq _ =>
    have mem_sub : ∀ f, f ∈ before ++ after → f ∈ s.active := by
      intro f hf
      rcases List.mem_append.mp hf with hb | ha
      · exact heq.symm ▸ List.mem_append_left _ hb
      · exact heq.symm ▸ List.mem_append_right _ (List.mem_cons_of_mem _ ha)
    refine ⟨?_, ?_, ?_, ?_, ⟨?_, ?_, ?_⟩, ?_⟩
    · simp only [hn, heq, List.length_append, List.length_cons, ← Nat.add_assoc,
                 Nat.add_sub_cancel]
    · intro f hf; exact hlive f (mem_sub f hf)
    · intro f hf; exact hlt f (mem_sub f hf)
    · intro id h
      rcases htracked id h with ⟨f, hf, hid⟩ | hd
      · rcases List.mem_append.mp (heq ▸ hf) with hb | ha
        · exact Or.inl ⟨_, List.mem_append_left _ hb, hid⟩
        · rcases List.mem_cons.mp ha with rfl | ha
          · exact Or.inr (List.mem_cons.mpr (Or.inl hid.symm))
          · exact Or.inl ⟨_, List.mem_append_right _ ha, hid⟩
      · exact Or.inr (List.mem_cons_of_mem _ hd)
    · intro f hf; exact hnodup f (mem_sub f hf)
    · intro f r hf hr; exact hdisjAvail f r (mem_sub f hf) hr
    · intro f g r hf hg hne; exact hdisjPair f g r (mem_sub f hf) (mem_sub g hg) hne
    · intro h; simp [hclosed h]
  | beginJoin _ _ =>
    refine ⟨hn, hlive, hlt, htracked, ⟨hnodup, hdisjAvail, hdisjPair⟩, ?_⟩
    intro closed
    rcases closed with h | h <;> cases h
  | joined _ he =>
    exact ⟨hn, hlive, hlt, htracked, ⟨hnodup, hdisjAvail, hdisjPair⟩, fun _ => he⟩
  | unwind hj _ =>
    have hz := hclosed (Or.inl hj)
    have hempty := List.length_eq_zero_iff.mp (hn.symm.trans hz)
    refine ⟨hn, ?_, hlt, htracked, ⟨hnodup, hdisjAvail, hdisjPair⟩, fun _ => hz⟩
    intro f hf
    exact False.elim (List.not_mem_nil (hempty ▸ hf))

private theorem reachable_fiber_scope_sound {frames owned : List Nat} {s : FiberScopeState}
    (reachable : FiberScopeReachable frames owned s) : s.Sound := by
  induction reachable with
  | start =>
    refine ⟨rfl, ?_, ?_, ?_, ⟨?_, ?_, ?_⟩, fun _ => rfl⟩
    · intro _ hf; exact False.elim (List.not_mem_nil hf)
    · intro _ hf; exact False.elim (List.not_mem_nil hf)
    · intro _ hi; exact False.elim (List.not_mem_nil hi)
    · intro _ hf; exact False.elim (List.not_mem_nil hf)
    · intro _ _ hf; exact False.elim (List.not_mem_nil hf)
    · intro _ _ _ hf; exact False.elim (List.not_mem_nil hf)
  | step _ transition ih => exact fiber_scope_step_sound ih transition

private theorem tracked_fibers_all_completed {s : FiberScopeState}
    (hs : s.Sound) (closed : s.parent = .joined ∨ s.parent = .exited) :
    s.active = [] ∧ ∀ id, id ∈ s.started → id ∈ s.completed := by
  obtain ⟨hn, _, _, htracked, _, hclosed⟩ := hs
  have hempty := List.length_eq_zero_iff.mp (hn.symm.trans (hclosed closed))
  refine ⟨hempty, ?_⟩
  intro id h
  rcases htracked id h with ⟨f, hf, _⟩ | hc
  · exact False.elim (List.not_mem_nil (hempty ▸ hf))
  · exact hc

theorem mn_fiber_scope_join_no_dangling_borrow
    {frames owned : List Nat} {s : FiberScopeState}
    (reachable : FiberScopeReachable frames owned s) :
    (∀ f, f ∈ s.active → ∀ frame, frame ∈ f.borrows → frame ∈ s.outerFrames) ∧
    s.ownedDisjoint ∧
    (s.parent = .joined ∨ s.parent = .exited →
      s.active = [] ∧ ∀ id, id ∈ s.started → id ∈ s.completed) ∧
    (∀ t, FiberScopeStep s t → ∀ frame, frame ∈ s.outerFrames → frame ∉ t.outerFrames →
      ∀ id, id ∈ s.started → id ∈ s.completed) := by
  have hs := reachable_fiber_scope_sound reachable
  refine ⟨hs.2.1, hs.2.2.2.2.1, tracked_fibers_all_completed hs, ?_⟩
  intro t transition frame live popped
  cases transition with
  | unwind hj _ => exact (tracked_fibers_all_completed hs (Or.inl hj)).2
  | pushInner | popInner | spawn | schedule | finish | beginJoin | joined =>
    exact False.elim (popped live)

structure CallbackTarget where
  code : Nat
  captures : Nat
  envId : Nat

inductive CallbackRoute where
  | indirect (slot : Nat)
  | direct (target : CallbackTarget)

def CallbackRoute.resolve (bindings : Nat → CallbackTarget) : CallbackRoute → CallbackTarget
  | .indirect slot => bindings slot
  | .direct target => target

def CallbackRoute.specialize (known : Nat → Option CallbackTarget) :
    CallbackRoute → CallbackRoute
  | .indirect slot =>
      match known slot with
      | none => .indirect slot
      | some target => .direct target
  | .direct target => .direct target

theorem callback_resolve_specialize
    (bindings : Nat → CallbackTarget) (known : Nat → Option CallbackTarget)
    (sound : ∀ slot target, known slot = some target → bindings slot = target)
    (route : CallbackRoute) :
    (route.specialize known).resolve bindings = route.resolve bindings := by
  cases route with
  | direct target => rfl
  | indirect slot =>
    cases h : known slot with
    | none => simp only [CallbackRoute.specialize, h, CallbackRoute.resolve]
    | some target =>
      simp only [CallbackRoute.specialize, h, CallbackRoute.resolve]
      exact (sound slot target h).symm

structure CallbackSite where
  route : CallbackRoute
  operand : Nat

def CallbackSite.specialize (known : Nat → Option CallbackTarget) (site : CallbackSite) :
    CallbackSite :=
  { route := site.route.specialize known, operand := site.operand }

def specializeWithBudget (known : Nat → Option CallbackTarget) :
    Nat → List CallbackSite → List CallbackSite
  | _, [] => []
  | 0, sites => sites
  | budget + 1, site :: rest =>
      site.specialize known :: specializeWithBudget known budget rest

def invokeCallbackStep {State Env Arg Value Err : Type}
    (target : CallbackTarget) (env : Env) (operand : Nat)
    (evalArg : Nat → State → Except Err Arg × State)
    (invoke : CallbackTarget → Env → Arg → State → Except Err Value × State)
    (resume : State → Except Err (List Value) × State)
    (st : State) : Except Err (List Value) × State :=
  match evalArg operand st with
  | (.error err, next) => (.error err, next)
  | (.ok arg, next) =>
    match invoke target env arg next with
    | (.error err, final) => (.error err, final)
    | (.ok value, changed) =>
      match resume changed with
      | (.error err, final) => (.error err, final)
      | (.ok values, final) => (.ok (value :: values), final)

def invokeCallbacks {State Env Arg Value Err : Type}
    (bindings : Nat → CallbackTarget)
    (envs : Nat → Env)
    (evalArg : Nat → State → Except Err Arg × State)
    (invoke : CallbackTarget → Env → Arg → State → Except Err Value × State)
    (sites : List CallbackSite) : State → Except Err (List Value) × State :=
  sites.foldr (fun site next =>
    let target := site.route.resolve bindings
    invokeCallbackStep target (envs target.envId) site.operand evalArg invoke next)
    (fun st => (.ok [], st))

theorem closure_specialization_preserves_semantics {State Env Arg Value Err : Type}
    (bindings : Nat → CallbackTarget) (envs : Nat → Env)
    (known : Nat → Option CallbackTarget)
    (sound : ∀ slot target, known slot = some target → bindings slot = target)
    (evalArg : Nat → State → Except Err Arg × State)
    (invoke : CallbackTarget → Env → Arg → State → Except Err Value × State)
    (budget : Nat) (sites : List CallbackSite) (st : State) :
    invokeCallbacks bindings envs evalArg invoke
        (specializeWithBudget known budget sites) st =
      invokeCallbacks bindings envs evalArg invoke sites st := by
  induction sites generalizing budget st with
  | nil => cases budget <;> rfl
  | cons site rest ih =>
    cases budget with
    | zero => rfl
    | succ rem =>
      change invokeCallbackStep ((site.route.specialize known).resolve bindings)
          (envs ((site.route.specialize known).resolve bindings).envId)
          site.operand evalArg invoke
          (invokeCallbacks bindings envs evalArg invoke
            (specializeWithBudget known rem rest)) st =
        invokeCallbackStep (site.route.resolve bindings)
          (envs (site.route.resolve bindings).envId)
          site.operand evalArg invoke
          (invokeCallbacks bindings envs evalArg invoke rest) st
      rw [callback_resolve_specialize bindings known sound]
      unfold invokeCallbackStep
      cases evalArg site.operand st with
      | mk result next =>
        cases result with
        | error err => rfl
        | ok arg =>
          dsimp only
          cases invoke (site.route.resolve bindings)
              (envs (site.route.resolve bindings).envId) arg next with
          | mk output changed =>
            cases output with
            | error err => rfl
            | ok value =>
              dsimp only
              rw [ih rem changed]

inductive SignalKind where
  | hup
  | sigint
  | sigterm
  deriving DecidableEq

structure SignalMask where
  hup : Bool
  sigint : Bool
  sigterm : Bool
  deriving DecidableEq

def SignalMask.empty : SignalMask :=
  ⟨false, false, false⟩

def SignalMask.any (m : SignalMask) : Bool :=
  m.hup || m.sigint || m.sigterm

def SignalMask.contains (m : SignalMask) : SignalKind → Bool
  | .hup => m.hup
  | .sigint => m.sigint
  | .sigterm => m.sigterm

def SignalMask.set (m : SignalMask) : SignalKind → SignalMask
  | .hup => { m with hup := true }
  | .sigint => { m with sigint := true }
  | .sigterm => { m with sigterm := true }

def SignalMask.clear (m : SignalMask) : SignalKind → SignalMask
  | .hup => { m with hup := false }
  | .sigint => { m with sigint := false }
  | .sigterm => { m with sigterm := false }

structure SignalPipeState where
  enabled : SignalMask
  pending : SignalMask
  bytes : Nat
  writers : Nat
  readers : Nat

inductive SignalPipeStep (capacity : Nat) : SignalPipeState → SignalPipeState → Prop where
  | listen (s : SignalPipeState) (sig : SignalKind) :
      SignalPipeStep capacity s { s with enabled := s.enabled.set sig }
  | publish (s : SignalPipeState) (sig : SignalKind) (en : s.enabled.contains sig = true) :
      SignalPipeStep capacity s
        { s with pending := s.pending.set sig, writers := s.writers + 1 }
  | notify (s : SignalPipeState) (active : s.writers > 0) :
      SignalPipeStep capacity s
        { s with bytes := min capacity (s.bytes + 1), writers := s.writers - 1 }
  | drain (s : SignalPipeState) :
      SignalPipeStep capacity s { s with bytes := 0, readers := s.readers + 1 }
  | pop (s : SignalPipeState) (active : s.readers > 0) (sig : SignalKind)
      (has : s.pending.contains sig = true) :
      SignalPipeStep capacity s
        { s with
          pending := s.pending.clear sig
          readers := s.readers - 1
          writers := if (s.pending.clear sig).any then s.writers + 1 else s.writers }
  | pollEmpty (s : SignalPipeState) (active : s.readers > 0) (empty : s.pending.any = false) :
      SignalPipeStep capacity s { s with readers := s.readers - 1 }

inductive SignalPipeReachable (capacity : Nat) : SignalPipeState → Prop where
  | initial : SignalPipeReachable capacity ⟨.empty, .empty, 0, 0, 0⟩
  | next {s t : SignalPipeState} :
      SignalPipeReachable capacity s → SignalPipeStep capacity s t →
      SignalPipeReachable capacity t

def SignalPipeState.wakeAccounted (s : SignalPipeState) : Prop :=
  s.pending.any = true → 0 < s.bytes ∨ 0 < s.writers ∨ 0 < s.readers

theorem signal_self_pipe_wake_sound (capacity : Nat) (positive : capacity > 0)
    (s : SignalPipeState) (reachable : SignalPipeReachable capacity s) :
    s.wakeAccounted ∧
      (s.pending.any = true → s.writers = 0 → s.readers = 0 → 0 < s.bytes) := by
  have accounted : s.wakeAccounted := by
    induction reachable with
    | initial => intro never; cases never
    | next previous step ih =>
      cases step with
      | listen _ => exact ih
      | publish _ _ =>
        intro _
        exact Or.inr (Or.inl (Nat.succ_pos _))
      | notify _ =>
        intro _
        exact Or.inl (Nat.lt_min.mpr ⟨positive, Nat.succ_pos _⟩)
      | drain =>
        intro _
        exact Or.inr (Or.inr (Nat.succ_pos _))
      | pop _ sig _ =>
        intro hrest
        simp only [hrest, ↓reduceIte]
        exact Or.inr (Or.inl (Nat.succ_pos _))
      | pollEmpty _ empty =>
        intro never
        rw [empty] at never
        cases never
  refine ⟨accounted, ?_⟩
  intro pending stopped idle
  rcases accounted pending with token | writer | reader
  · exact token
  · rw [stopped] at writer
    exact False.elim (Nat.lt_irrefl _ writer)
  · rw [idle] at reader
    exact False.elim (Nat.lt_irrefl _ reader)

def INT64_MIN : Int := -9223372036854775808

def INT64_MAX : Int := 9223372036854775807

def fitsI64 (x : Int) : Prop :=
  INT64_MIN ≤ x ∧ x ≤ INT64_MAX

def fitsI64Bool (x : Int) : Bool :=
  decide (INT64_MIN ≤ x ∧ x ≤ INT64_MAX)

inductive WuffsOp where
  | add
  | sub
  | subRel
  | subLuf
  | mul
  | neg
  deriving DecidableEq

structure LufEdge where
  lhs : Nat
  rhs : Nat
  delta : Int
  deriving DecidableEq

def lufChainValid (src dst : Nat) : List LufEdge → Bool
  | [] => src == dst
  | e :: rest => (e.lhs == src) && lufChainValid e.rhs dst rest

def lufChainSum : List LufEdge → Int
  | [] => 0
  | e :: rest => e.delta + lufChainSum rest

def lufEdgesHold (env : Nat → Int) : List LufEdge → Prop
  | [] => True
  | e :: rest => env e.lhs - env e.rhs = e.delta ∧ lufEdgesHold env rest

inductive IndexWitnessMode where
  | interval
  | relDirect
  | lufRel
  | transRel
  deriving DecidableEq

inductive SubsliceOrdMode where
  | interval
  | sameVar
  | luf
  | rel
  | endIsLenDirect
  | endIsLenLuf
  | endIsLenTrans
  deriving DecidableEq

inductive SubsliceHiMode where
  | interval
  | endIsLen
  | relDirect
  | lufRel
  | transRel
  deriving DecidableEq

inductive WuffsCert where
  | arithSafe
      (op : WuffsOp)
      (aLo aHi bLo bHi : Int)
      (lhsVar rhsVar : Nat)
      (lufEdges : List LufEdge)
  | widthFits
      (vLo vHi wLo wHi : Int)
  | indexBounds
      (iLo iHi lenLo : Int)
      (mode : IndexWitnessMode)
      (idxVar anchorVar : Nat)
      (exprOff relOff transGap : Int)
      (lufEdges : List LufEdge)
  | subsliceBounds
      (sLo sHi eLo eHi lenLo needLen : Int)
      (ordMode : SubsliceOrdMode)
      (hiMode : SubsliceHiMode)
      (sVar eVar ordAnchorVar hiAnchorVar : Nat)
      (sOff eOff ordRelOff hiRelOff : Int)
      (ordLufEdges hiLufEdges : List LufEdge)
  deriving DecidableEq

def checkArith (op : WuffsOp) (aLo aHi bLo bHi : Int)
    (lhsVar rhsVar : Nat) (edges : List LufEdge) : Bool :=
  match op with
  | .add =>
      decide (aLo ≤ aHi ∧ bLo ≤ bHi) &&
      fitsI64Bool (aLo + bLo) && fitsI64Bool (aHi + bHi)
  | .sub =>
      decide (aLo ≤ aHi ∧ bLo ≤ bHi) &&
      fitsI64Bool (aLo - bHi) && fitsI64Bool (aHi - bLo)
  | .subRel =>
      decide (aLo ≤ aHi ∧ bLo ≤ bHi ∧ aHi - bLo ≤ INT64_MAX)
  | .subLuf =>
      lufChainValid lhsVar rhsVar edges &&
      fitsI64Bool (lufChainSum edges)
  | .mul =>
      decide (aLo ≤ aHi ∧ bLo ≤ bHi) &&
      fitsI64Bool (aLo * bLo) && fitsI64Bool (aLo * bHi) &&
      fitsI64Bool (aHi * bLo) && fitsI64Bool (aHi * bHi)
  | .neg =>
      decide (aLo ≤ aHi) &&
      fitsI64Bool (-aHi) && fitsI64Bool (-aLo)

def checkWidth (vLo vHi wLo wHi : Int) : Bool :=
  decide (vLo ≤ vHi ∧ wLo ≤ vLo ∧ vHi ≤ wHi)

def checkIndex (iLo iHi lenLo : Int) (mode : IndexWitnessMode)
    (idxVar anchorVar : Nat) (exprOff relOff transGap : Int)
    (edges : List LufEdge) : Bool :=
  decide (0 ≤ iLo ∧ iLo ≤ iHi) &&
  match mode with
  | .interval => decide (iHi < lenLo)
  | .relDirect => decide (exprOff < relOff)
  | .lufRel =>
      lufChainValid idxVar anchorVar edges &&
      decide (lufChainSum edges + exprOff < relOff)
  | .transRel => decide (exprOff < transGap + relOff)

def checkSubsliceOrd (sHi eLo needLen : Int) (ordMode : SubsliceOrdMode)
    (sVar eVar ordAnchorVar : Nat) (sOff eOff ordRelOff : Int)
    (ordEdges : List LufEdge) : Bool :=
  match ordMode with
  | .interval => decide (needLen ≤ eLo - sHi)
  | .sameVar => decide (sVar = eVar ∧ needLen ≤ eOff - sOff)
  | .luf =>
      lufChainValid eVar sVar ordEdges &&
      decide (needLen ≤ lufChainSum ordEdges + eOff - sOff)
  | .rel => decide (sOff = 0 ∧ eOff = 0 ∧ needLen ≤ 0)
  | .endIsLenDirect => decide (sOff ≤ ordRelOff ∧ needLen ≤ 0)
  | .endIsLenLuf =>
      lufChainValid sVar ordAnchorVar ordEdges &&
      decide (lufChainSum ordEdges + sOff ≤ ordRelOff ∧ needLen ≤ 0)
  | .endIsLenTrans => decide (sOff ≤ 0 ∧ 0 ≤ ordRelOff ∧ needLen ≤ 0)

def checkSubsliceHi (eHi lenLo : Int) (hiMode : SubsliceHiMode)
    (eVar hiAnchorVar : Nat) (eOff hiRelOff : Int)
    (hiEdges : List LufEdge) : Bool :=
  match hiMode with
  | .interval => decide (eHi ≤ lenLo)
  | .endIsLen => true
  | .relDirect => decide (eOff ≤ hiRelOff)
  | .lufRel =>
      lufChainValid eVar hiAnchorVar hiEdges &&
      decide (lufChainSum hiEdges + eOff ≤ hiRelOff)
  | .transRel => decide (eOff ≤ 0 ∧ 0 ≤ hiRelOff)

def checkSubslice (sLo sHi eLo eHi lenLo needLen : Int)
    (ordMode : SubsliceOrdMode) (hiMode : SubsliceHiMode)
    (sVar eVar ordAnchorVar hiAnchorVar : Nat)
    (sOff eOff ordRelOff hiRelOff : Int)
    (ordEdges hiEdges : List LufEdge) : Bool :=
  decide (0 ≤ sLo ∧ sLo ≤ sHi ∧ eLo ≤ eHi ∧ 0 ≤ needLen) &&
  checkSubsliceOrd sHi eLo needLen ordMode sVar eVar ordAnchorVar
    sOff eOff ordRelOff ordEdges &&
  checkSubsliceHi eHi lenLo hiMode eVar hiAnchorVar eOff hiRelOff hiEdges

def WuffsCert.check : WuffsCert → Bool
  | .arithSafe op aLo aHi bLo bHi lhsVar rhsVar edges =>
      checkArith op aLo aHi bLo bHi lhsVar rhsVar edges
  | .widthFits vLo vHi wLo wHi =>
      checkWidth vLo vHi wLo wHi
  | .indexBounds iLo iHi lenLo mode idxVar anchorVar exprOff relOff transGap edges =>
      checkIndex iLo iHi lenLo mode idxVar anchorVar exprOff relOff transGap edges
  | .subsliceBounds sLo sHi eLo eHi lenLo needLen ordMode hiMode
      sVar eVar ordAnchorVar hiAnchorVar sOff eOff ordRelOff hiRelOff ordEdges hiEdges =>
      checkSubslice sLo sHi eLo eHi lenLo needLen ordMode hiMode
        sVar eVar ordAnchorVar hiAnchorVar sOff eOff ordRelOff hiRelOff ordEdges hiEdges

def arithPremise (op : WuffsOp) (aLo aHi bLo bHi a b : Int)
    (env : Nat → Int) (lhsVar rhsVar : Nat) (edges : List LufEdge) : Prop :=
  (aLo ≤ a ∧ a ≤ aHi) ∧ (bLo ≤ b ∧ b ≤ bHi) ∧
    match op with
    | .subRel => b ≤ a
    | .subLuf => a = env lhsVar ∧ b = env rhsVar ∧ lufEdgesHold env edges
    | _ => True

def arithResult (op : WuffsOp) (a b : Int) : Int :=
  match op with
  | .add => a + b
  | .sub => a - b
  | .subRel => a - b
  | .subLuf => a - b
  | .mul => a * b
  | .neg => -a

def indexPremise (iLo iHi lenLo idx len : Int) (mode : IndexWitnessMode)
    (env : Nat → Int) (idxVar anchorVar : Nat)
    (exprOff relOff transGap : Int) (edges : List LufEdge) : Prop :=
  (iLo ≤ idx ∧ idx ≤ iHi) ∧ lenLo ≤ len ∧
    match mode with
    | .interval => True
    | .relDirect => idx = env idxVar + exprOff ∧ env idxVar + relOff ≤ len
    | .lufRel =>
        idx = env idxVar + exprOff ∧
        lufEdgesHold env edges ∧
        env anchorVar + relOff ≤ len
    | .transRel =>
        idx = env idxVar + exprOff ∧
        env idxVar + transGap ≤ env anchorVar ∧
        env anchorVar + relOff ≤ len

def subsliceOrdPremise (s e len : Int) (ordMode : SubsliceOrdMode)
    (env : Nat → Int) (sVar eVar ordAnchorVar : Nat)
    (sOff eOff ordRelOff : Int) (ordEdges : List LufEdge) : Prop :=
  match ordMode with
  | .interval => True
  | .sameVar => s = env sVar + sOff ∧ e = env eVar + eOff
  | .luf =>
      s = env sVar + sOff ∧ e = env eVar + eOff ∧ lufEdgesHold env ordEdges
  | .rel =>
      s = env sVar + sOff ∧ e = env eVar + eOff ∧ env sVar ≤ env eVar
  | .endIsLenDirect =>
      e = len ∧ s = env sVar + sOff ∧ env sVar + ordRelOff ≤ len
  | .endIsLenLuf =>
      e = len ∧ s = env sVar + sOff ∧ lufEdgesHold env ordEdges ∧
      env ordAnchorVar + ordRelOff ≤ len
  | .endIsLenTrans =>
      e = len ∧ s = env sVar + sOff ∧ env sVar ≤ env ordAnchorVar ∧
      env ordAnchorVar + ordRelOff ≤ len

def subsliceHiPremise (e len : Int) (hiMode : SubsliceHiMode)
    (env : Nat → Int) (eVar hiAnchorVar : Nat)
    (eOff hiRelOff : Int) (hiEdges : List LufEdge) : Prop :=
  match hiMode with
  | .interval => True
  | .endIsLen => e = len
  | .relDirect => e = env eVar + eOff ∧ env eVar + hiRelOff ≤ len
  | .lufRel =>
      e = env eVar + eOff ∧ lufEdgesHold env hiEdges ∧
      env hiAnchorVar + hiRelOff ≤ len
  | .transRel =>
      e = env eVar + eOff ∧ env eVar ≤ env hiAnchorVar ∧
      env hiAnchorVar + hiRelOff ≤ len

def subslicePremise (sLo sHi eLo eHi lenLo s e len : Int)
    (ordMode : SubsliceOrdMode) (hiMode : SubsliceHiMode)
    (env : Nat → Int) (sVar eVar ordAnchorVar hiAnchorVar : Nat)
    (sOff eOff ordRelOff hiRelOff : Int)
    (ordEdges hiEdges : List LufEdge) : Prop :=
  (sLo ≤ s ∧ s ≤ sHi) ∧ (eLo ≤ e ∧ e ≤ eHi) ∧ lenLo ≤ len ∧
  subsliceOrdPremise s e len ordMode env sVar eVar ordAnchorVar
    sOff eOff ordRelOff ordEdges ∧
  subsliceHiPremise e len hiMode env eVar hiAnchorVar eOff hiRelOff hiEdges

private theorem fitsI64Bool_sound (x : Int) (h : fitsI64Bool x = true) : fitsI64 x := by
  unfold fitsI64Bool at h
  unfold fitsI64
  exact of_decide_eq_true h

private theorem luf_chain_telescope (env : Nat → Int) (src dst : Nat) (edges : List LufEdge)
    (hvalid : lufChainValid src dst edges = true)
    (hhold : lufEdgesHold env edges) :
    env src - env dst = lufChainSum edges := by
  induction edges generalizing src with
  | nil =>
    have heq : src = dst := Nat.eq_of_beq_eq_true hvalid
    subst heq
    exact Int.sub_self (env src)
  | cons e rest ih =>
    simp only [lufChainValid, Bool.and_eq_true] at hvalid
    rcases hvalid with ⟨hlhs, hrest⟩
    have heq : e.lhs = src := Nat.eq_of_beq_eq_true hlhs
    rcases hhold with ⟨hedge, hrestHold⟩
    have htail := ih e.rhs hrest hrestHold
    simp only [lufChainSum]
    rw [heq] at hedge
    rw [← hedge, ← htail]
    rw [Int.sub_eq_add_neg, Int.sub_eq_add_neg, Int.sub_eq_add_neg,
        Int.add_assoc, ← Int.add_assoc (-env e.rhs), Int.add_left_neg, Int.zero_add]

private theorem eq_add_of_sub_eq {a b d : Int} (h : a - b = d) : a = b + d := by
  rw [← h, Int.add_comm, Int.sub_add_cancel]

private theorem sub_add_sub_add (x y p q : Int) :
    (x + p) - (y + q) = (x - y) + p - q := by
  rw [Int.sub_eq_add_neg, Int.sub_eq_add_neg, Int.sub_eq_add_neg, Int.neg_add,
      Int.add_assoc, Int.add_assoc, Int.add_comm p (-y + -q), Int.add_assoc,
      Int.add_comm (-q) p, ← Int.add_assoc (-y), ← Int.add_assoc,
      ← Int.add_assoc x (-y) p, Int.add_assoc (x + -y) p (-q)]

private theorem int_sub_le_sub {a b c d : Int} (h1 : a ≤ b) (h2 : c ≤ d) :
    a - d ≤ b - c := by
  rw [Int.sub_eq_add_neg, Int.sub_eq_add_neg]
  exact Int.add_le_add h1 (Int.neg_le_neg h2)

private theorem mul_in_range_left (x yLo yHi y lo hi : Int)
    (hy : yLo ≤ y ∧ y ≤ yHi)
    (h1 : lo ≤ x * yLo ∧ x * yLo ≤ hi)
    (h2 : lo ≤ x * yHi ∧ x * yHi ≤ hi) :
    lo ≤ x * y ∧ x * y ≤ hi := by
  if hx : 0 ≤ x then
    have hlo : x * yLo ≤ x * y := Int.mul_le_mul_of_nonneg_left hy.1 hx
    have hhi : x * y ≤ x * yHi := Int.mul_le_mul_of_nonneg_left hy.2 hx
    exact ⟨Int.le_trans h1.1 hlo, Int.le_trans hhi h2.2⟩
  else
    have hnx : x ≤ 0 := Int.le_of_lt (Int.lt_of_not_ge hx)
    have hlo : x * yHi ≤ x * y := Int.mul_le_mul_of_nonpos_left hnx hy.2
    have hhi : x * y ≤ x * yLo := Int.mul_le_mul_of_nonpos_left hnx hy.1
    exact ⟨Int.le_trans h2.1 hlo, Int.le_trans hhi h1.2⟩

private theorem mul_in_range_right (xLo xHi x y lo hi : Int)
    (hx : xLo ≤ x ∧ x ≤ xHi)
    (h1 : lo ≤ xLo * y ∧ xLo * y ≤ hi)
    (h2 : lo ≤ xHi * y ∧ xHi * y ≤ hi) :
    lo ≤ x * y ∧ x * y ≤ hi := by
  have h1' : lo ≤ y * xLo ∧ y * xLo ≤ hi := by
    rw [Int.mul_comm y xLo]
    exact h1
  have h2' : lo ≤ y * xHi ∧ y * xHi ≤ hi := by
    rw [Int.mul_comm y xHi]
    exact h2
  have h := mul_in_range_left y xLo xHi x lo hi hx h1' h2'
  rw [Int.mul_comm y x] at h
  exact h

theorem wuffs_cert_arith_sound (op : WuffsOp) (aLo aHi bLo bHi a b : Int)
    (env : Nat → Int) (lhsVar rhsVar : Nat) (edges : List LufEdge)
    (hcheck : WuffsCert.check (.arithSafe op aLo aHi bLo bHi lhsVar rhsVar edges) = true)
    (hprem : arithPremise op aLo aHi bLo bHi a b env lhsVar rhsVar edges) :
    fitsI64 (arithResult op a b) := by
  rcases hprem with ⟨ha, hb, hside⟩
  cases op with
  | add =>
    simp only [WuffsCert.check, checkArith, Bool.and_eq_true, decide_eq_true_eq] at hcheck
    rcases hcheck with ⟨⟨_, hlo⟩, hhi⟩
    have h1 := fitsI64Bool_sound _ hlo
    have h2 := fitsI64Bool_sound _ hhi
    simp only [arithResult, fitsI64]
    exact ⟨Int.le_trans h1.1 (Int.add_le_add ha.1 hb.1),
           Int.le_trans (Int.add_le_add ha.2 hb.2) h2.2⟩
  | sub =>
    simp only [WuffsCert.check, checkArith, Bool.and_eq_true, decide_eq_true_eq] at hcheck
    rcases hcheck with ⟨⟨_, hlo⟩, hhi⟩
    have h1 := fitsI64Bool_sound _ hlo
    have h2 := fitsI64Bool_sound _ hhi
    simp only [arithResult, fitsI64]
    exact ⟨Int.le_trans h1.1 (int_sub_le_sub ha.1 hb.2),
           Int.le_trans (int_sub_le_sub ha.2 hb.1) h2.2⟩
  | subRel =>
    simp only [WuffsCert.check, checkArith, decide_eq_true_eq] at hcheck
    rcases hcheck with ⟨_, _, htop⟩
    dsimp only at hside
    have hmin0 : INT64_MIN ≤ 0 := by decide
    have hnonneg : 0 ≤ a - b := Int.sub_nonneg.mpr hside
    simp only [arithResult, fitsI64]
    exact ⟨Int.le_trans hmin0 hnonneg,
           Int.le_trans (int_sub_le_sub ha.2 hb.1) htop⟩
  | subLuf =>
    simp only [WuffsCert.check, checkArith, Bool.and_eq_true] at hcheck
    rcases hcheck with ⟨hvalid, hfits⟩
    rcases hside with ⟨rfl, rfl, hhold⟩
    have htel := luf_chain_telescope env lhsVar rhsVar edges hvalid hhold
    have hf := fitsI64Bool_sound _ hfits
    simp only [arithResult]
    rw [htel]
    exact hf
  | mul =>
    simp only [WuffsCert.check, checkArith, Bool.and_eq_true, decide_eq_true_eq] at hcheck
    rcases hcheck with ⟨⟨⟨⟨_, hll⟩, hlh⟩, hhl⟩, hhh⟩
    have c1 := fitsI64Bool_sound _ hll
    have c2 := fitsI64Bool_sound _ hlh
    have c3 := fitsI64Bool_sound _ hhl
    have c4 := fitsI64Bool_sound _ hhh
    have hblo := mul_in_range_right aLo aHi a bLo INT64_MIN INT64_MAX ha c1 c3
    have hbhi := mul_in_range_right aLo aHi a bHi INT64_MIN INT64_MAX ha c2 c4
    simp only [arithResult, fitsI64]
    exact mul_in_range_left a bLo bHi b INT64_MIN INT64_MAX hb hblo hbhi
  | neg =>
    simp only [WuffsCert.check, checkArith, Bool.and_eq_true, decide_eq_true_eq] at hcheck
    rcases hcheck with ⟨⟨_, hlo⟩, hhi⟩
    have h1 := fitsI64Bool_sound _ hlo
    have h2 := fitsI64Bool_sound _ hhi
    simp only [arithResult, fitsI64]
    exact ⟨Int.le_trans h1.1 (Int.neg_le_neg ha.2),
           Int.le_trans (Int.neg_le_neg ha.1) h2.2⟩

theorem wuffs_cert_width_and_index_sound
    (vLo vHi wLo wHi v : Int)
    (iLo iHi lenLo idx len : Int)
    (mode : IndexWitnessMode) (env : Nat → Int)
    (idxVar anchorVar : Nat) (exprOff relOff transGap : Int)
    (edges : List LufEdge) :
    (WuffsCert.check (.widthFits vLo vHi wLo wHi) = true →
      vLo ≤ v → v ≤ vHi → wLo ≤ v ∧ v ≤ wHi) ∧
    (WuffsCert.check
        (.indexBounds iLo iHi lenLo mode idxVar anchorVar exprOff relOff transGap edges) = true →
      indexPremise iLo iHi lenLo idx len mode env idxVar anchorVar
        exprOff relOff transGap edges →
      0 ≤ idx ∧ idx < len) := by
  constructor
  · intro hcheck hlo hhi
    simp only [WuffsCert.check, checkWidth, decide_eq_true_eq] at hcheck
    exact ⟨Int.le_trans hcheck.2.1 hlo, Int.le_trans hhi hcheck.2.2⟩
  · intro hcheck hprem
    rcases hprem with ⟨hi, hlen, hside⟩
    simp only [WuffsCert.check, checkIndex, Bool.and_eq_true, decide_eq_true_eq] at hcheck
    rcases hcheck with ⟨⟨hzero, _⟩, hmode⟩
    refine ⟨Int.le_trans hzero hi.1, ?_⟩
    cases mode with
    | interval =>
      simp only [decide_eq_true_eq] at hmode
      exact Int.lt_of_lt_of_le (Int.lt_of_le_of_lt hi.2 hmode) hlen
    | relDirect =>
      simp only [decide_eq_true_eq] at hmode
      rcases hside with ⟨hidx, hbound⟩
      rw [hidx]
      exact Int.lt_of_lt_of_le (Int.add_lt_add_left hmode (env idxVar)) hbound
    | lufRel =>
      simp only [Bool.and_eq_true, decide_eq_true_eq] at hmode
      rcases hmode with ⟨hvalid, hlt⟩
      rcases hside with ⟨hidx, hhold, hbound⟩
      have htel := luf_chain_telescope env idxVar anchorVar edges hvalid hhold
      have hvar := eq_add_of_sub_eq htel
      rw [hidx, hvar, Int.add_assoc]
      exact Int.lt_of_lt_of_le (Int.add_lt_add_left hlt (env anchorVar)) hbound
    | transRel =>
      simp only [decide_eq_true_eq] at hmode
      rcases hside with ⟨hidx, hstep, hbound⟩
      rw [hidx]
      have h1 : env idxVar + exprOff < env idxVar + (transGap + relOff) :=
        Int.add_lt_add_left hmode (env idxVar)
      rw [← Int.add_assoc] at h1
      have h2 : (env idxVar + transGap) + relOff ≤ env anchorVar + relOff :=
        Int.add_le_add_right hstep relOff
      exact Int.lt_of_lt_of_le (Int.lt_of_lt_of_le h1 h2) hbound

theorem wuffs_cert_subslice_luf_sound
    (sLo sHi eLo eHi lenLo needLen s e len : Int)
    (ordMode : SubsliceOrdMode) (hiMode : SubsliceHiMode)
    (env : Nat → Int) (sVar eVar ordAnchorVar hiAnchorVar : Nat)
    (sOff eOff ordRelOff hiRelOff : Int)
    (ordEdges hiEdges : List LufEdge)
    (hcheck : WuffsCert.check
      (.subsliceBounds sLo sHi eLo eHi lenLo needLen ordMode hiMode
        sVar eVar ordAnchorVar hiAnchorVar sOff eOff ordRelOff hiRelOff
        ordEdges hiEdges) = true)
    (hprem : subslicePremise sLo sHi eLo eHi lenLo s e len ordMode hiMode
      env sVar eVar ordAnchorVar hiAnchorVar sOff eOff ordRelOff hiRelOff
      ordEdges hiEdges) :
    0 ≤ s ∧ s ≤ e ∧ e ≤ len ∧ needLen ≤ e - s := by
  rcases hprem with ⟨hs, he, hlen, hordPrem, hhiPrem⟩
  simp only [WuffsCert.check, checkSubslice, Bool.and_eq_true, decide_eq_true_eq] at hcheck
  rcases hcheck with ⟨⟨⟨hzero, _, _, hneed⟩, hordChk⟩, hhiChk⟩
  have hneedSat : needLen ≤ e - s := by
    cases ordMode with
    | interval =>
      simp only [checkSubsliceOrd, decide_eq_true_eq] at hordChk
      exact Int.le_trans hordChk (int_sub_le_sub he.1 hs.2)
    | sameVar =>
      simp only [checkSubsliceOrd, decide_eq_true_eq] at hordChk
      rcases hordChk with ⟨heq, hdiff⟩
      dsimp only [subsliceOrdPremise] at hordPrem
      rcases hordPrem with ⟨hsEq, heEq⟩
      subst heq
      rw [hsEq, heEq, sub_add_sub_add, Int.sub_self, Int.zero_add]
      exact hdiff
    | luf =>
      simp only [checkSubsliceOrd, Bool.and_eq_true, decide_eq_true_eq] at hordChk
      rcases hordChk with ⟨hvalid, hdiff⟩
      dsimp only [subsliceOrdPremise] at hordPrem
      rcases hordPrem with ⟨hsEq, heEq, hhold⟩
      have htel := luf_chain_telescope env eVar sVar ordEdges hvalid hhold
      rw [hsEq, heEq, sub_add_sub_add, htel]
      exact hdiff
    | rel =>
      simp only [checkSubsliceOrd, decide_eq_true_eq] at hordChk
      rcases hordChk with ⟨hs0, he0, hneed0⟩
      dsimp only [subsliceOrdPremise] at hordPrem
      rcases hordPrem with ⟨hsEq, heEq, hle⟩
      rw [hsEq, heEq, hs0, he0, Int.add_zero, Int.add_zero]
      exact Int.le_trans hneed0 (Int.sub_nonneg.mpr hle)
    | endIsLenDirect =>
      simp only [checkSubsliceOrd, decide_eq_true_eq] at hordChk
      rcases hordChk with ⟨hoff, hneed0⟩
      dsimp only [subsliceOrdPremise] at hordPrem
      rcases hordPrem with ⟨heLen, hsEq, hbound⟩
      have hsLe : s ≤ e := by
        rw [hsEq, heLen]
        exact Int.le_trans (Int.add_le_add_left hoff (env sVar)) hbound
      exact Int.le_trans hneed0 (Int.sub_nonneg.mpr hsLe)
    | endIsLenLuf =>
      simp only [checkSubsliceOrd, Bool.and_eq_true, decide_eq_true_eq] at hordChk
      rcases hordChk with ⟨hvalid, hdiff, hneed0⟩
      dsimp only [subsliceOrdPremise] at hordPrem
      rcases hordPrem with ⟨heLen, hsEq, hhold, hbound⟩
      have htel := luf_chain_telescope env sVar ordAnchorVar ordEdges hvalid hhold
      have hvar := eq_add_of_sub_eq htel
      have hsLe : s ≤ e := by
        rw [hsEq, hvar, Int.add_assoc, heLen]
        exact Int.le_trans (Int.add_le_add_left hdiff (env ordAnchorVar)) hbound
      exact Int.le_trans hneed0 (Int.sub_nonneg.mpr hsLe)
    | endIsLenTrans =>
      simp only [checkSubsliceOrd, decide_eq_true_eq] at hordChk
      rcases hordChk with ⟨hs0, hr0, hneed0⟩
      dsimp only [subsliceOrdPremise] at hordPrem
      rcases hordPrem with ⟨heLen, hsEq, hstep, hbound⟩
      have h1 : env sVar + sOff ≤ env sVar + 0 := Int.add_le_add_left hs0 (env sVar)
      rw [Int.add_zero] at h1
      have h2 : env ordAnchorVar + 0 ≤ env ordAnchorVar + ordRelOff :=
        Int.add_le_add_left hr0 (env ordAnchorVar)
      rw [Int.add_zero] at h2
      have hsLe : s ≤ e := by
        rw [hsEq, heLen]
        exact Int.le_trans h1 (Int.le_trans hstep (Int.le_trans h2 hbound))
      exact Int.le_trans hneed0 (Int.sub_nonneg.mpr hsLe)
  have hhiSat : e ≤ len := by
    cases hiMode with
    | interval =>
      simp only [checkSubsliceHi, decide_eq_true_eq] at hhiChk
      exact Int.le_trans (Int.le_trans he.2 hhiChk) hlen
    | endIsLen =>
      dsimp only [subsliceHiPremise] at hhiPrem
      rw [hhiPrem]
      exact Int.le_refl len
    | relDirect =>
      simp only [checkSubsliceHi, decide_eq_true_eq] at hhiChk
      dsimp only [subsliceHiPremise] at hhiPrem
      rcases hhiPrem with ⟨heEq, hbound⟩
      rw [heEq]
      exact Int.le_trans (Int.add_le_add_left hhiChk (env eVar)) hbound
    | lufRel =>
      simp only [checkSubsliceHi, Bool.and_eq_true, decide_eq_true_eq] at hhiChk
      rcases hhiChk with ⟨hvalid, hboundChk⟩
      dsimp only [subsliceHiPremise] at hhiPrem
      rcases hhiPrem with ⟨heEq, hhold, hbound⟩
      have htel := luf_chain_telescope env eVar hiAnchorVar hiEdges hvalid hhold
      have hvar := eq_add_of_sub_eq htel
      rw [heEq, hvar, Int.add_assoc]
      exact Int.le_trans (Int.add_le_add_left hboundChk (env hiAnchorVar)) hbound
    | transRel =>
      simp only [checkSubsliceHi, decide_eq_true_eq] at hhiChk
      rcases hhiChk with ⟨he0, hr0⟩
      dsimp only [subsliceHiPremise] at hhiPrem
      rcases hhiPrem with ⟨heEq, hstep, hbound⟩
      have h1 : env eVar + eOff ≤ env eVar + 0 := Int.add_le_add_left he0 (env eVar)
      rw [Int.add_zero] at h1
      have h2 : env hiAnchorVar + 0 ≤ env hiAnchorVar + hiRelOff :=
        Int.add_le_add_left hr0 (env hiAnchorVar)
      rw [Int.add_zero] at h2
      rw [heEq]
      exact Int.le_trans h1 (Int.le_trans hstep (Int.le_trans h2 hbound))
  have hsLeE : s ≤ e := Int.sub_nonneg.mp (Int.le_trans hneed hneedSat)
  exact ⟨Int.le_trans hzero hs.1, hsLeE, hhiSat, hneedSat⟩

inductive OwnedTree where
  | movedZero : OwnedTree
  | leafHeap : Loc → OwnedTree
  | container : Loc → List OwnedTree → OwnedTree

def OwnedTree.ownedLocs : OwnedTree → List Loc
  | .movedZero => []
  | .leafHeap l => [l]
  | .container buf kids =>
    let rec go : List OwnedTree → List Loc
      | [] => [buf]
      | c :: cs => OwnedTree.ownedLocs c ++ go cs
    go kids

def dropOwnedTree : OwnedTree → Store → OwnedTree × Store
  | .movedZero, s => (.movedZero, s)
  | .leafHeap l, s => (.movedZero, s.freeLoc l)
  | .container buf kids, s =>
    let rec go : List OwnedTree → Store → Store
      | [], cur => cur.freeLoc buf
      | c :: cs, cur => go cs (dropOwnedTree c cur).2
    (.movedZero, go kids s)

def moveOwnedTree (t : OwnedTree) : OwnedTree × OwnedTree :=
  (t, .movedZero)

def deferTrampolineClose (t : OwnedTree) (s : Store) : OwnedTree × Store :=
  let moved := moveOwnedTree t
  (moved.2, (dropOwnedTree moved.1 s).2)

private theorem unwindCleanups_append :
    ∀ (xs ys : List Loc) (s : Store),
      unwindCleanups s (xs ++ ys) = unwindCleanups (unwindCleanups s xs) ys
  | [], _, _ => rfl
  | x :: rest, ys, s => unwindCleanups_append rest ys (s.freeLoc x)

private theorem dropOwnedTree_eq_unwind :
    ∀ (t : OwnedTree) (s : Store),
      dropOwnedTree t s = (.movedZero, unwindCleanups s t.ownedLocs)
  | .movedZero, _ => rfl
  | .leafHeap _, _ => rfl
  | .container buf kids, s => by
    unfold dropOwnedTree OwnedTree.ownedLocs
    congr 1
    let rec goEq : ∀ (ks : List OwnedTree) (cur : Store),
        dropOwnedTree.go buf ks cur = unwindCleanups cur (OwnedTree.ownedLocs.go buf ks)
      | [], _ => rfl
      | c :: cs, cur => by
        unfold dropOwnedTree.go OwnedTree.ownedLocs.go
        rw [dropOwnedTree_eq_unwind c cur, goEq cs, unwindCleanups_append]
    exact goEq kids s

theorem owned_nested_drop_frees_all_zero_leak (t : OwnedTree) (s : Store) :
    let moved := moveOwnedTree t
    let afterSrc := dropOwnedTree moved.2 s
    let afterDst := dropOwnedTree moved.1 afterSrc.2
    moved.2 = .movedZero ∧
    afterSrc.2 = s ∧
    afterDst.1 = .movedZero ∧
    afterDst.1.ownedLocs = [] ∧
    (∀ l r p, l ∈ t.ownedLocs → s l = some { region := r, state := .alive p } →
      afterDst.2 l = some { region := r, state := .freed }) ∧
    (∀ l, l ∉ t.ownedLocs → afterDst.2 l = s l) := by
  have heq : dropOwnedTree t s = (.movedZero, unwindCleanups s t.ownedLocs) :=
    dropOwnedTree_eq_unwind t s
  refine ⟨rfl, rfl, ?_, ?_, ?_, ?_⟩
  · change (dropOwnedTree t s).1 = .movedZero
    rw [heq]
  · change (dropOwnedTree t s).1.ownedLocs = []
    rw [heq]
    rfl
  · intro l r p hm hs
    change (dropOwnedTree t s).2 l = _
    rw [heq]
    exact unwind_frees_in_region t.ownedLocs s l r hm (.alive p) hs
  · intro l hn
    change (dropOwnedTree t s).2 l = _
    rw [heq]
    exact unwindCleanups_preserves_outer t.ownedLocs s l hn

theorem owned_defer_then_autodrop_idempotent (t : OwnedTree) (s : Store) :
    let afterCloser := deferTrampolineClose t s
    let afterAutoDrop := dropOwnedTree afterCloser.1 afterCloser.2
    afterCloser.1 = .movedZero ∧
    afterAutoDrop = afterCloser ∧
    (∀ l r p, l ∈ t.ownedLocs → s l = some { region := r, state := .alive p } →
      afterAutoDrop.2 l = some { region := r, state := .freed }) ∧
    (∀ l, l ∉ t.ownedLocs → afterAutoDrop.2 l = s l) := by
  have heq : dropOwnedTree t s = (.movedZero, unwindCleanups s t.ownedLocs) :=
    dropOwnedTree_eq_unwind t s
  refine ⟨rfl, rfl, ?_, ?_⟩
  · intro l r p hm hs
    change (dropOwnedTree t s).2 l = _
    rw [heq]
    exact unwind_frees_in_region t.ownedLocs s l r hm (.alive p) hs
  · intro l hn
    change (dropOwnedTree t s).2 l = _
    rw [heq]
    exact unwindCleanups_preserves_outer t.ownedLocs s l hn

def fitsBoundsBool (x wLo wHi : Int) : Bool :=
  decide (wLo ≤ x ∧ x ≤ wHi)

def checkBoundedArith (op : WuffsOp) (aLo aHi bLo bHi wLo wHi : Int) : Bool :=
  match op with
  | .add =>
      decide (aLo ≤ aHi ∧ bLo ≤ bHi) &&
      fitsBoundsBool (aLo + bLo) wLo wHi && fitsBoundsBool (aHi + bHi) wLo wHi
  | .sub =>
      decide (aLo ≤ aHi ∧ bLo ≤ bHi) &&
      fitsBoundsBool (aLo - bHi) wLo wHi && fitsBoundsBool (aHi - bLo) wLo wHi
  | .subRel =>
      decide (aLo ≤ aHi ∧ bLo ≤ bHi ∧ wLo ≤ 0 ∧ aHi - bLo ≤ wHi)
  | .subLuf =>
      false
  | .mul =>
      decide (aLo ≤ aHi ∧ bLo ≤ bHi) &&
      fitsBoundsBool (aLo * bLo) wLo wHi && fitsBoundsBool (aLo * bHi) wLo wHi &&
      fitsBoundsBool (aHi * bLo) wLo wHi && fitsBoundsBool (aHi * bHi) wLo wHi
  | .neg =>
      decide (aLo ≤ aHi) &&
      fitsBoundsBool (-aHi) wLo wHi && fitsBoundsBool (-aLo) wLo wHi

def boundedArithPremise (op : WuffsOp) (aLo aHi bLo bHi a b : Int) : Prop :=
  (aLo ≤ a ∧ a ≤ aHi) ∧ (bLo ≤ b ∧ b ≤ bHi) ∧
    match op with
    | .subRel => b ≤ a
    | _ => True

private theorem fitsBoundsBool_sound (x wLo wHi : Int)
    (h : fitsBoundsBool x wLo wHi = true) :
    wLo ≤ x ∧ x ≤ wHi := by
  unfold fitsBoundsBool at h
  exact of_decide_eq_true h

theorem wuffs_cert_bounded_arith_sound (op : WuffsOp) (aLo aHi bLo bHi wLo wHi a b : Int)
    (hcheck : checkBoundedArith op aLo aHi bLo bHi wLo wHi = true)
    (hprem : boundedArithPremise op aLo aHi bLo bHi a b) :
    wLo ≤ arithResult op a b ∧ arithResult op a b ≤ wHi := by
  rcases hprem with ⟨ha, hb, hside⟩
  cases op with
  | add =>
    simp only [checkBoundedArith, Bool.and_eq_true, decide_eq_true_eq] at hcheck
    rcases hcheck with ⟨⟨_, hlo⟩, hhi⟩
    have h1 := fitsBoundsBool_sound _ _ _ hlo
    have h2 := fitsBoundsBool_sound _ _ _ hhi
    simp only [arithResult]
    exact ⟨Int.le_trans h1.1 (Int.add_le_add ha.1 hb.1),
           Int.le_trans (Int.add_le_add ha.2 hb.2) h2.2⟩
  | sub =>
    simp only [checkBoundedArith, Bool.and_eq_true, decide_eq_true_eq] at hcheck
    rcases hcheck with ⟨⟨_, hlo⟩, hhi⟩
    have h1 := fitsBoundsBool_sound _ _ _ hlo
    have h2 := fitsBoundsBool_sound _ _ _ hhi
    simp only [arithResult]
    exact ⟨Int.le_trans h1.1 (int_sub_le_sub ha.1 hb.2),
           Int.le_trans (int_sub_le_sub ha.2 hb.1) h2.2⟩
  | subRel =>
    simp only [checkBoundedArith, decide_eq_true_eq] at hcheck
    rcases hcheck with ⟨_, _, hwlo, htop⟩
    dsimp only at hside
    have hnonneg : 0 ≤ a - b := Int.sub_nonneg.mpr hside
    simp only [arithResult]
    exact ⟨Int.le_trans hwlo hnonneg,
           Int.le_trans (int_sub_le_sub ha.2 hb.1) htop⟩
  | subLuf =>
    cases hcheck
  | mul =>
    simp only [checkBoundedArith, Bool.and_eq_true, decide_eq_true_eq] at hcheck
    rcases hcheck with ⟨⟨⟨⟨_, hll⟩, hlh⟩, hhl⟩, hhh⟩
    have c1 := fitsBoundsBool_sound _ _ _ hll
    have c2 := fitsBoundsBool_sound _ _ _ hlh
    have c3 := fitsBoundsBool_sound _ _ _ hhl
    have c4 := fitsBoundsBool_sound _ _ _ hhh
    have hblo := mul_in_range_right aLo aHi a bLo wLo wHi ha c1 c3
    have hbhi := mul_in_range_right aLo aHi a bHi wLo wHi ha c2 c4
    simp only [arithResult]
    exact mul_in_range_left a bLo bHi b wLo wHi hb hblo hbhi
  | neg =>
    simp only [checkBoundedArith, Bool.and_eq_true, decide_eq_true_eq] at hcheck
    rcases hcheck with ⟨⟨_, hlo⟩, hhi⟩
    have h1 := fitsBoundsBool_sound _ _ _ hlo
    have h2 := fitsBoundsBool_sound _ _ _ hhi
    simp only [arithResult]
    exact ⟨Int.le_trans h1.1 (Int.neg_le_neg ha.2),
           Int.le_trans (Int.neg_le_neg ha.1) h2.2⟩

structure Ieee32 where
  sign : Bool
  exp : Nat
  mant : Nat
  deriving DecidableEq, Repr

def Ieee32.Valid (x : Ieee32) : Prop :=
  x.exp < 256 ∧ x.mant < 8388608

def Ieee32.isNaN (x : Ieee32) : Bool :=
  decide (x.exp = 255 ∧ x.mant > 0)

def Ieee32.isZero (x : Ieee32) : Bool :=
  decide (x.exp = 0 ∧ x.mant = 0)

def Ieee32.canonNaN (x : Ieee32) : Ieee32 :=
  if x.isNaN then { sign := false, exp := 255, mant := 4194304 } else x

def Ieee32.canon (x : Ieee32) : Ieee32 :=
  if x.isNaN then { sign := false, exp := 255, mant := 4194304 }
  else if x.isZero then { sign := false, exp := 0, mant := 0 }
  else x

def Ieee32.magKey (x : Ieee32) : Nat :=
  x.exp * 8388608 + x.mant

def Ieee32.orderKey (x : Ieee32) : Nat :=
  let c := x.canon
  if c.sign then 2147483647 - c.magKey
  else 2147483648 + c.magKey

def Ieee32.totalEq (a b : Ieee32) : Bool :=
  decide (a.orderKey = b.orderKey)

def Ieee32.totalLe (a b : Ieee32) : Prop :=
  a.orderKey ≤ b.orderKey

def Ieee32.totalCmp (a b : Ieee32) : Ordering :=
  if a.orderKey < b.orderKey then Ordering.lt
  else if b.orderKey < a.orderKey then Ordering.gt
  else Ordering.eq

theorem f32_canon_idempotent (x : Ieee32) :
    x.canonNaN.canonNaN = x.canonNaN ∧
    x.canon.canon = x.canon ∧
    (x.isNaN = true → x.canonNaN = { sign := false, exp := 255, mant := 4194304 } ∧
      x.canonNaN.magKey = 2143289344) ∧
    (x.Valid → x.canon.Valid) := by
  refine ⟨?_, ?_, ?_, ?_⟩
  · unfold Ieee32.canonNaN
    split
    · decide
    · simp
  · unfold Ieee32.canon
    split
    · decide
    · split
      · decide
      · simp
  · intro hnan
    unfold Ieee32.canonNaN Ieee32.magKey
    simp [hnan]
  · intro hv
    unfold Ieee32.canon Ieee32.Valid
    split
    · decide
    · split
      · decide
      · exact hv

private theorem ieee32_mag_bound (e m : Nat) (he : e < 256) (hm : m < 8388608) :
    e * 8388608 + m ≤ 2147483647 := by
  have h1 : e ≤ 255 := Nat.le_of_lt_succ he
  have h2 : e * 8388608 ≤ 255 * 8388608 := Nat.mul_le_mul_right _ h1
  have h3 : m ≤ 8388607 := Nat.le_of_lt_succ hm
  exact Nat.add_le_add h2 h3

private theorem ieee32_mag_inj (ea ma eb mb : Nat)
    (hma : ma < 8388608) (hmb : mb < 8388608)
    (heq : ea * 8388608 + ma = eb * 8388608 + mb) :
    ea = eb ∧ ma = mb := by
  have he : ea = eb := by
    rcases Nat.lt_trichotomy ea eb with hlt | heq' | hgt
    · have h1 : ea * 8388608 + ma < (ea + 1) * 8388608 := by
        rw [Nat.succ_mul]
        exact Nat.add_lt_add_left hma _
      have h2 : (ea + 1) * 8388608 ≤ eb * 8388608 := Nat.mul_le_mul_right _ hlt
      have h3 : eb * 8388608 ≤ eb * 8388608 + mb := Nat.le_add_right _ _
      exact absurd heq (Nat.ne_of_lt (Nat.lt_of_lt_of_le h1 (Nat.le_trans h2 h3)))
    · exact heq'
    · have h1 : eb * 8388608 + mb < (eb + 1) * 8388608 := by
        rw [Nat.succ_mul]
        exact Nat.add_lt_add_left hmb _
      have h2 : (eb + 1) * 8388608 ≤ ea * 8388608 := Nat.mul_le_mul_right _ hgt
      have h3 : ea * 8388608 ≤ ea * 8388608 + ma := Nat.le_add_right _ _
      exact absurd heq.symm (Nat.ne_of_lt (Nat.lt_of_lt_of_le h1 (Nat.le_trans h2 h3)))
  subst he
  exact ⟨rfl, Nat.add_left_cancel heq⟩

private theorem ieee32_orderKey_injective_on_canon
    (a b : Ieee32) (hva : a.Valid) (hvb : b.Valid)
    (heq : a.orderKey = b.orderKey) :
    a.canon = b.canon := by
  have hca : a.canon.Valid := (f32_canon_idempotent a).2.2.2 hva
  have hcb : b.canon.Valid := (f32_canon_idempotent b).2.2.2 hvb
  rcases hca with ⟨hea, hma⟩
  rcases hcb with ⟨heb, hmb⟩
  unfold Ieee32.orderKey Ieee32.magKey at heq
  generalize a.canon = ca at heq hea hma ⊢
  generalize b.canon = cb at heq heb hmb ⊢
  cases ca with
  | mk sa ea ma =>
    cases cb with
    | mk sb eb mb =>
      cases sa <;> cases sb
      · simp at heq
        rcases ieee32_mag_inj ea ma eb mb hma hmb heq with ⟨rfl, rfl⟩
        rfl
      · simp at heq
        have hlt : 2147483647 - (eb * 8388608 + mb) < 2147483648 + (ea * 8388608 + ma) :=
          Nat.lt_of_le_of_lt (Nat.sub_le _ _)
            (Nat.lt_of_lt_of_le (Nat.lt_succ_self _) (Nat.le_add_right _ _))
        exact absurd heq (Nat.ne_of_gt hlt)
      · simp at heq
        have hlt : 2147483647 - (ea * 8388608 + ma) < 2147483648 + (eb * 8388608 + mb) :=
          Nat.lt_of_le_of_lt (Nat.sub_le _ _)
            (Nat.lt_of_lt_of_le (Nat.lt_succ_self _) (Nat.le_add_right _ _))
        exact absurd heq (Nat.ne_of_lt hlt)
      · simp at heq
        have hba := ieee32_mag_bound ea ma hea hma
        have hbb := ieee32_mag_bound eb mb heb hmb
        have hmag : ea * 8388608 + ma = eb * 8388608 + mb :=
          nat_sub_inj 2147483647 _ _ hba hbb heq
        rcases ieee32_mag_inj ea ma eb mb hma hmb hmag with ⟨rfl, rfl⟩
        rfl

theorem f32_order_key_laws
    (a b c : Ieee32)
    (hva : a.Valid) (hvb : b.Valid) :
    a.totalLe a ∧
    (a.totalLe b → b.totalLe c → a.totalLe c) ∧
    (a.totalLe b ∨ b.totalLe a) ∧
    (a.totalLe b → b.totalLe a → a.canon = b.canon) ∧
    (({ sign := true, exp := 0, mant := 0 } : Ieee32).orderKey =
      ({ sign := false, exp := 0, mant := 0 } : Ieee32).orderKey) ∧
    (∀ x y : Ieee32, x.isNaN = true → y.isNaN = true →
      x.orderKey = y.orderKey ∧
      ({ sign := false, exp := 255, mant := 0 } : Ieee32).orderKey < x.orderKey) ∧
    ((a.totalEq b = true ↔ a.totalCmp b = .eq) ∧
      (a.totalEq b = true → a.orderKey = b.orderKey)) := by
  refine ⟨Nat.le_refl _, fun h1 h2 => Nat.le_trans h1 h2, Nat.le_total _ _, ?_, rfl, ?_, ?_⟩
  · intro h1 h2
    exact ieee32_orderKey_injective_on_canon a b hva hvb (Nat.le_antisymm h1 h2)
  · intro x y hx hy
    have hkx : x.orderKey = 2147483648 + (255 * 8388608 + 4194304) := by
      unfold Ieee32.orderKey Ieee32.canon Ieee32.magKey
      simp [hx]
    have hky : y.orderKey = 2147483648 + (255 * 8388608 + 4194304) := by
      unfold Ieee32.orderKey Ieee32.canon Ieee32.magKey
      simp [hy]
    rw [hkx, hky]
    refine ⟨rfl, ?_⟩
    decide
  · refine ⟨?_, ?_⟩
    · unfold Ieee32.totalEq Ieee32.totalCmp
      simp only [decide_eq_true_eq]
      constructor
      · intro heq
        rw [heq]
        simp
      · intro hcmp
        split at hcmp
        · cases hcmp
        · split at hcmp
          · cases hcmp
          · exact Nat.le_antisymm (Nat.le_of_not_lt ‹¬b.orderKey < a.orderKey›)
              (Nat.le_of_not_lt ‹¬a.orderKey < b.orderKey›)
    · unfold Ieee32.totalEq
      exact of_decide_eq_true

theorem fixed_array_bounds_sound
    (n : Nat) (iLo iHi idx : Int)
    (mode : IndexWitnessMode) (env : Nat → Int)
    (idxVar anchorVar : Nat) (exprOff relOff transGap : Int)
    (edges : List LufEdge)
    (sLo sHi eLo eHi needLen s e : Int)
    (ordMode : SubsliceOrdMode) (hiMode : SubsliceHiMode)
    (sVar eVar ordAnchorVar hiAnchorVar : Nat)
    (sOff eOff ordRelOff hiRelOff : Int)
    (ordEdges hiEdges : List LufEdge) :
    (WuffsCert.check
        (.indexBounds iLo iHi (Int.ofNat n) mode idxVar anchorVar
          exprOff relOff transGap edges) = true →
      indexPremise iLo iHi (Int.ofNat n) idx (Int.ofNat n) mode env idxVar anchorVar
        exprOff relOff transGap edges →
      0 ≤ idx ∧ idx < Int.ofNat n) ∧
    (WuffsCert.check
        (.subsliceBounds sLo sHi eLo eHi (Int.ofNat n) needLen ordMode hiMode
          sVar eVar ordAnchorVar hiAnchorVar sOff eOff ordRelOff hiRelOff
          ordEdges hiEdges) = true →
      subslicePremise sLo sHi eLo eHi (Int.ofNat n) s e (Int.ofNat n) ordMode hiMode
        env sVar eVar ordAnchorVar hiAnchorVar sOff eOff ordRelOff hiRelOff
        ordEdges hiEdges →
      0 ≤ s ∧ s ≤ e ∧ e ≤ Int.ofNat n ∧ needLen ≤ e - s) := by
  refine ⟨?_, ?_⟩
  · exact (wuffs_cert_width_and_index_sound 0 0 0 0 0 iLo iHi (Int.ofNat n) idx (Int.ofNat n)
      mode env idxVar anchorVar exprOff relOff transGap edges).2
  · intro hchk hprem
    exact wuffs_cert_subslice_luf_sound sLo sHi eLo eHi (Int.ofNat n) needLen s e (Int.ofNat n)
      ordMode hiMode env sVar eVar ordAnchorVar hiAnchorVar sOff eOff ordRelOff hiRelOff
      ordEdges hiEdges hchk hprem

end RainCore
