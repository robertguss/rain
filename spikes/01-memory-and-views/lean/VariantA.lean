namespace RainSpike1A

abbrev Loc := Nat

inductive Ty where
  | int : Ty
  | lin : Ty
  | view : Ty
  deriving DecidableEq, Repr

def Ty.isLocal : Ty → Bool
  | .view => true
  | .int => false
  | .lin => false

def Ty.isLinear : Ty → Bool
  | .lin => true
  | .int => false
  | .view => false

inductive SlotState where
  | alive : Nat → SlotState
  | freed : SlotState
  deriving DecidableEq, Repr

abbrev Store := Loc → Option SlotState

def Store.update (s : Store) (l : Loc) (st : SlotState) : Store :=
  fun k => if k = l then some st else s k

inductive Val where
  | vint : Nat → Val
  | vlin : Loc → Val
  | vview : Loc → Val
  deriving DecidableEq, Repr

inductive HasValType (s : Store) : Val → Ty → Prop where
  | int (n : Nat) : HasValType s (.vint n) .int
  | lin (l : Loc) (payload : Nat) (h : s l = some (.alive payload)) :
      HasValType s (.vlin l) .lin
  | view (l : Loc) (payload : Nat) (h : s l = some (.alive payload)) :
      HasValType s (.vview l) .view

inductive ReturnOk (s : Store) : Val → Ty → Prop where
  | ok (v : Val) (t : Ty) (ht : HasValType s v t) (hnonlocal : t.isLocal = false) :
      ReturnOk s v t

theorem return_never_escapes_local
    {s : Store} {v : Val} {t : Ty}
    (hr : ReturnOk s v t) :
    ∀ l, v ≠ .vview l := by
  cases hr with
  | ok ht hnonlocal =>
    cases ht with
    | int =>
      intro l h
      cases h
    | lin _ _ =>
      intro l h
      cases h
    | view _ _ =>
      simp [Ty.isLocal] at hnonlocal

theorem local_view_deref_safe
    {s : Store} {l : Loc}
    (ht : HasValType s (.vview l) .view) :
    ∃ payload, s l = some (.alive payload) := by
  match ht with
  | .view _ payload h => exact ⟨payload, h⟩

inductive Expr where
  | val : Val → Expr
  | derefView : Loc → Expr
  | consumeLin : Loc → Expr
  | retFrame : Expr → Expr
  deriving DecidableEq, Repr

inductive HasExprType (s : Store) : List Loc → Expr → Ty → List Loc → Prop where
  | valInt (n : Nat) (linIn : List Loc) :
      HasExprType s linIn (.val (.vint n)) .int linIn
  | valLin (l : Loc) (payload : Nat) (rest : List Loc)
      (halive : s l = some (.alive payload)) :
      HasExprType s (l :: rest) (.val (.vlin l)) .lin rest
  | valView (l : Loc) (payload : Nat) (linIn : List Loc)
      (halive : s l = some (.alive payload)) :
      HasExprType s linIn (.val (.vview l)) .view linIn
  | derefView (l : Loc) (payload : Nat) (linIn : List Loc)
      (halive : s l = some (.alive payload)) :
      HasExprType s linIn (.derefView l) .int linIn
  | consumeLin (l : Loc) (payload : Nat) (rest : List Loc)
      (halive : s l = some (.alive payload)) :
      HasExprType s (l :: rest) (.consumeLin l) .int rest
  | retFrame (e : Expr) (t : Ty) (linIn : List Loc)
      (he : HasExprType s linIn e t [])
      (hnonlocal : t.isLocal = false) :
      HasExprType s linIn (.retFrame e) t []

inductive Step : Store → Expr → Store → Expr → Prop where
  | deref (s : Store) (l : Loc) (payload : Nat)
      (h : s l = some (.alive payload)) :
      Step s (.derefView l) s (.val (.vint payload))
  | consume (s : Store) (l : Loc) (payload : Nat)
      (h : s l = some (.alive payload)) :
      Step s (.consumeLin l) (s.update l .freed) (.val (.vint payload))
  | retCong (s s' : Store) (e e' : Expr)
      (hs : Step s e s' e') :
      Step s (.retFrame e) s' (.retFrame e')
  | retVal (s : Store) (v : Val) :
      Step s (.retFrame (.val v)) s (.val v)

theorem step_deref_never_stuck
    {s : Store} {linIn linOut : List Loc} {l : Loc} {t : Ty}
    (ht : HasExprType s linIn (.derefView l) t linOut) :
    ∃ payload, Step s (.derefView l) s (.val (.vint payload)) := by
  match ht with
  | .derefView _ payload _ halive =>
    exact ⟨payload, Step.deref s l payload halive⟩

theorem consume_frees_linear_without_leak
    {s : Store} {l : Loc} {t : Ty} {linOut : List Loc}
    (ht : HasExprType s [l] (.consumeLin l) t linOut) :
    linOut = [] ∧ ∃ payload, Step s (.consumeLin l) (s.update l .freed) (.val (.vint payload)) ∧
      (s.update l .freed) l = some .freed := by
  match ht with
  | .consumeLin _ payload _ halive =>
    refine ⟨rfl, payload, Step.consume s l payload halive, ?_⟩
    simp [Store.update]

theorem frame_return_preserves_no_leak_and_nonlocal
    {s : Store} {e : Expr} {t : Ty} {linIn linOut : List Loc}
    (ht : HasExprType s linIn (.retFrame e) t linOut) :
    linOut = [] ∧ t.isLocal = false := by
  match ht with
  | .retFrame _ _ _ _ hnonlocal =>
    exact ⟨rfl, hnonlocal⟩

theorem preservation
    {s s' : Store} {e e' : Expr} {t : Ty} {linIn linOut : List Loc}
    (hs : Step s e s' e')
    (ht : HasExprType s linIn e t linOut) :
    ∃ linMid, HasExprType s' linMid e' t linOut := by
  match hs, ht with
  | .deref _ _ payload _, .derefView _ _ _ _ =>
    exact ⟨linIn, HasExprType.valInt payload linIn⟩
  | .consume _ _ payload _, .consumeLin _ _ _ _ =>
    exact ⟨linOut, HasExprType.valInt payload linOut⟩
  | .retVal _ _, .retFrame _ _ _ he _ =>
    exact ⟨linIn, he⟩
  | .retCong _ _ _ inner' hinner, .retFrame _ _ _ he hnonlocal =>
    rcases preservation hinner he with ⟨linMid, he'⟩
    exact ⟨linMid, HasExprType.retFrame inner' t linMid he' hnonlocal⟩

end RainSpike1A
