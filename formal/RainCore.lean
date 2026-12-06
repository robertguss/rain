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

theorem panic_free_multistep_progress
    {r : EffectRow} {e : Expr}
    (ht : HasEffect r e)
    (hnp : r.panic = false) :
    (∃ n, e = .val n) ∨ (∃ e', exprRS.step e e') := by
  induction ht with
  | val _ n =>
    exact Or.inl ⟨n, rfl⟩
  | checkedDiv _ a b =>
    cases b with
    | zero => exact Or.inr ⟨.val 0, ExprStep.checkedDivZero a⟩
    | succ k => exact Or.inr ⟨.val (a / (k + 1)), ExprStep.checkedDivPos a (k + 1) (Nat.succ_pos k)⟩
  | uncheckedDiv _ _ _ hp =>
    rw [hnp] at hp
    cases hp
  | netRead _ fd _ =>
    exact Or.inr ⟨.val fd, ExprStep.netRead fd⟩
  | handleNet _ inner _ ih =>
    cases ih hnp with
    | inl hv =>
      rcases hv with ⟨n, rfl⟩
      exact Or.inr ⟨.val n, ExprStep.handleNetVal n⟩
    | inr hs =>
      rcases hs with ⟨e', hstep⟩
      exact Or.inr ⟨.handleNet e', ExprStep.handleNetStep hstep⟩
  | seq _ e1 e2 _ _ ih1 _ =>
    cases ih1 hnp with
    | inl hv =>
      rcases hv with ⟨n, rfl⟩
      exact Or.inr ⟨e2, ExprStep.seqVal n e2⟩
    | inr hs =>
      rcases hs with ⟨e1', hstep⟩
      exact Or.inr ⟨.seq e1' e2, ExprStep.seqStep e2 hstep⟩

def checkEffectBool (r : EffectRow) : Expr → Bool
  | .val _ => true
  | .checkedDiv _ _ => true
  | .uncheckedDiv _ _ => r.panic
  | .netRead _ => r.net
  | .handleNet e => checkEffectBool (r.add .net) e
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

end RainCore
