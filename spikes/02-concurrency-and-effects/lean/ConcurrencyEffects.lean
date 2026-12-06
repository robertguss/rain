namespace RainSpike2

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

def EffectRow.allow (r : EffectRow) : Effect → Bool
  | .net => r.net
  | .alloc => r.alloc
  | .panic => r.panic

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

end RainSpike2
