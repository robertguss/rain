# Research 04: Lean 4 Formal Verification Infrastructure (`formal-papers` & `CSLib`)

An audit of Google DeepMind's newly released **[`google-deepmind/formal-papers`](https://github.com/google-deepmind/formal-papers)** (note: plural) and its upstream Computer Science library **[`leanprover/cslib`](https://github.com/leanprover/cslib)**, evaluating what is directly useful for Rain's Lean 4 formalization strategy.

---

## 1. What `google-deepmind/formal-papers` Actually Is

- **Scale & toolchain:** An Apache-2.0 collection of ~4,000 autonomously formalized Lean 4 papers per year (`formal-papers-2024`: 3,957; `formal-papers-2025`: 3,933; `formal-papers-2026`: 4,000), built on a shared library (`PaperLib`) pinned to **Lean `v4.36.0`** (exact match with Rain's local toolchain) on top of `mathlib4`, `TauCeti`, `cslib`, and `cslib-frontier` ([`formal-papers`](https://github.com/google-deepmind/formal-papers), [`formalization.yaml`](https://github.com/google-deepmind/formal-papers/blob/main/formalization.yaml)).
- **Explicit honesty caveat ("Expect Mistakes"):** The repo warns clearly that while every proof is kernel-checked with `0 sorry`, definitions and theorem statements were autonomously generated and can oversimplify or diverge from informal papers, and `@[megatheorem]` declarations wrap unproved literature pillars as private axioms. Every imported definition must be audited before relying on it.

---

## 2. Four Concrete Treasures Directly Relevant to Rain

### 1. Anti-Cheating Lean 4 Verification Pipeline (`scripts/`)
Their verification tooling is directly applicable to an agent-authored formally verified language like Rain:
- **`scripts/KernelCheck.lean`:** Inspects compiled `.olean` kernel objects to reject `import all`, compiler overrides (`@[csimp]`, `@[extern]`, `@[implemented_by]`), `unsafe` declarations, `initialize`/`@[init]` hooks, newly minted axioms (`--forbid-new-axioms`), and **public theorem signature weakening (`--baseline <Mod> <Base.lean>`)** — preventing an AI agent from "passing" a proof by weakening the theorem statement.
- **`scripts/Axioms.lean`:** Audits every module for duplicate declarations and transitive axiom compliance (`propext`, `Classical.choice`, `Quot.sound`).
- **`scripts/ModuleSystem.lean` & `lakefile.toml` hardening:** Enforces `warn.sorry = true`, `warningAsError = true`, `weak.linter.sorryStatement = true`, `autoImplicit = false`, and an **empty root `module` file with `globs`** so parallel agents never contend on one central import file.
- **`@[megatheorem]` transparency pattern:** Any temporarily unproved assumption is isolated behind a kernel-visible private axiom tracked by `Axioms.lean` and `formalization.yaml`, automatically dropping out of downstream theorems once discharged.

### 2. `PaperLib` Modules Directly Matching Rain's Core Semantics (Apache-2.0, Lean `v4.36.0`)
- **`PaperLib/Logic/Substructural/SeparationAlgebra.lean`:** Cancellative partial commutative monoids (`PartialCommMonoid`, `IsCancellativePCM`), finite-map heap separation algebra (`instPartialCommMonoidFinmap`), **`TombstoneCell` for explicit deallocation tracking**, and shallow-embedded separation logic connectives (`sepEmp`, `sepPure`, `sepConj`, `sepWand`, `sepIterStar`) with algebraic laws proved.
- **`PaperLib/Computability/Distributed/Linearizability.lean` (+ `StackLinearizability.lean`):** Formal concurrent execution histories, real-time precedence, transitive `happensBeforeOn`, sequential soundness, and `HistoryLinearizable` — directly useful for proving Rain's BoC `Cown` runtime is linearizable in Lean 4.
- **`PaperLib/Computability/LambdaCalculus/ConcurrentGV/` & `TypeTheory/SessionType/`:** Mechanized linear session-typed concurrent lambda calculus (`Conf`, `ConfStep`, `Types`, `Typing`) and session types.
- **`PaperLib/Logic/LinearLogic/` & `Logic/TransitionSystem/` & `Logic/Temporal/`:** Linear/affine logic (`IMELL`, `MALL`, `AffineAlgebra`), `RegularSafety`, `SimulationLogic`, and `LTLCTLModelChecking`.

### 3. Upstream `leanprover/cslib` (`v4.36.0`) — The Spine for Formalizing Programming Languages
Documented in *"Computer Science as Infrastructure: the Spine of the Lean Computer Science Library (CSLib)"* ([arXiv:2602.15078](https://arxiv.org/html/2602.15078), [cslib.io](https://www.cslib.io/), [`leanprover/cslib`](https://github.com/leanprover/cslib)):
- Reusable `ReductionSystem` and `LTS` (labelled transition system) structures with automatic multistep reduction, reachability, confluence, and `calc`-compatible notation.
- `Bisimilarity`, `TraceEq`, `HasContext`, `Congruence`, and computable `HasFresh` + locally nameless variable binding with the `free_union` elaborator.
- Prioritizes **computable definitions** so Lean specifications can serve as executable reference oracles for differential testing against Rain's compiler/runtime.

---

## 3. Pragmatic Adoption Plan for Rain (Avoid Premature Bloat)

- **During Phase 0 (Spikes 1–4):** Keep spike `.lean` files **zero-dependency** so they typecheck in < 1 second without downloading multi-gigabyte Mathlib/PaperLib `.olean` caches. Apply the hygiene rules immediately (`autoImplicit = false`, `warningAsError`, zero `sorry`, `#print axioms` audit).
- **Starting in Phase 1 (Rain's Real `formal/` Core):**
  1. Adopt **`KernelCheck.lean`-style baseline signature locks + `Axioms.lean` auditing** as a hard CI gate so agents can never weaken Rain's soundness theorems or sneak `@[implemented_by]`/`unsafe` overrides.
  2. Build Rain's operational semantics on **`leanprover/cslib`** (`ReductionSystem`, `LTS`, locally nameless binders, computable `HasFresh`) so Rain's Lean core doubles as an executable differential-testing oracle.
  3. Selectively audit and reuse (or adapt cleanly) **`PaperLib`'s `SeparationAlgebra` (`TombstoneCell`)** for Rain's region/arena heap model and **`Distributed/Linearizability`** for Rain's BoC `Cown` concurrency proof.
