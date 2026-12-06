# Spike 1 Report: Memory, Views, Arenas, and Lean 4 Soundness

**Command to reproduce everything:**
```sh
python3 spikes/01-memory-and-views/run_spike.py
```

---

## 1. What We Tested

We built two runnable static checkers (`checker_a.py` and `checker_b.py`), wrote the exact same **3 versatile systems workloads** in both variants, tested **22 negative safety-violation programs** (10 in A, 12 in B), ran a **differential wrong-arena test**, and mechanized **zero-`sorry` Lean 4.36.0 soundness proofs** for both cores (`lean/VariantA.lean` and `lean/VariantB.lean`):

- **Variant A — MVS + One-Bit `local` View Structs + Isolated Arenas + Strict Linear Resources**
  - Parameter modes (`read`, `inout`, `take`), zero region parameters, one-bit `local` view structs (`RequestView`, `Slice`) that flow *down* calls and never escape returns/globals/threads, explicit `Arena(T)` + `Handle(T)`, and `with ... close` linear scoping.
- **Variant B — Lightweight Lexical Region Borrows (Austral / OOPSLA 2025 BoCa style)**
  - Explicit lexical `borrow` / `borrow_mut` scopes creating regions `r`, region-parameterized functions/structs (`fn parse_request[r](...) -> RequestView(r)`), region-branded arena handles (`Handle(Node, r)`), automatic call-site `MutRef` reborrowing, and `with ... close` linear scoping.

---

## 2. Empirical Results

All **6 positive workloads**, **22 negative safety tests**, and **8 Lean 4 theorems (0 `sorry`, constructive / `propext` only)** passed cleanly.

| Metric | Variant A (`MVS + local + Arenas`) | Variant B (`Lexical Regions`) | Winner / Takeaway |
| --- | --- | --- | --- |
| **Static checker size** | 448 LOC | 468 LOC | Essentially tied |
| **Lean 4 core proof size** | 153 LOC (4 theorems, 0 `sorry`) | 127 LOC (4 theorems, 0 `sorry`) | Essentially tied (region depth `r < depth` proved cleaner than expected) |
| **Workload 1 (HTTP parser + ring buffer)** | 386 tokens / **19** annotations | 429 tokens / **56** annotations | **Variant A** (2.95× less annotation noise; zero nested `borrow` blocks) |
| **Workload 2 (KV transfer + thread send)** | 345 tokens / **16** annotations | 333 tokens / **20** annotations | **Variant A** (no pre-declared `var out` dance around `borrow_mut` blocks) |
| **Workload 3 (Cyclic task-DAG + log)** | 364 tokens / **18** annotations | 435 tokens / **38** annotations | **Variant A** (2.11× less annotation noise) |
| **Total workload annotations** | **53** across 1,095 tokens | **114** across 1,197 tokens | **Variant A** (2.15× cleaner surface code) |
| **Zero-copy returned view struct (`parse -> RequestView`)** | No (must return `RequestSpans` offsets and re-slice locally) | **Yes** (`fn parse_request[r](...) -> RequestView(r)`) | **Variant B** |
| **Wrong-arena handle (`Handle` from `a1` used on `a2`)** | **Runtime check required** (compiles cleanly in A!) | **Compile-time error (`B303`)**, mechanized in Lean (`wrong_arena_handle_impossible`) | **Variant B** |
| **Linear leaks (normal exit, `if/else`, `try` early return)** | Compile-time error (`A201`/`A203`) | Compile-time error (`B201`/`B203`) | Tied |
| **Aliasing conflicts (`inout`/`inout`, `inout`/`read`)** | Compile-time error (`A107`) | Compile-time error (`B107`) | Tied |
| **Thread-escape safety (`spawn_send`)** | Compile-time error (`A108`) | Compile-time error (`B110`) | Tied |

---

## 3. Three Surprises We Only Found by Actually Building It

1. **Variant B immediately broke on `w2` and `w3` without automatic `MutRef` reborrowing.**
   - Passing a mutable borrow `l_ref` to two sequential calls (`arena_push`, then `transfer`) failed as use-after-move until we added call-site `MutRef` reborrowing (while preserving same-call alias rejection `B107`). Variant A's `inout` parameter mode handles sequential mutable calls naturally without reborrowing machinery.
2. **Variant B's formal Lean 4 core was *smaller* than expected (127 LOC vs 153 LOC).**
   - Modeling lexical regions as natural-number stack depth (`r < depth`) made proving both `region_pop_preserves_outer_values` and `wrong_arena_handle_impossible` remarkably short and constructive. Meanwhile, Variant A's one-bit `local` view structs still required tracking borrow-dependency sets in the checker.
3. **Why Variant B had 2.15× more annotations — and the synthesis it unlocks:**
   - Nearly all of Variant B's noise came from forcing **nested `borrow x as y in r { ... }` blocks** and **explicit `[r]` call-site arguments** onto ordinary single-call borrows (`w1`'s `serve_once` needed 4 nested borrow scopes!).
   - Meanwhile, Variant A's only two real weaknesses were (a) not being able to return a zero-copy view *up* from a parser helper and (b) needing runtime arena-ID checks for handles.

---

## 4. Candidate Synthesis for Rain's Memory Model

Spike 1 points strongly to a **clean unified model (Variant A+)** rather than pure A or pure B:

- **Default 90% of code uses Variant A's flat call-site modes (`read`, `inout`, `take`)** — zero nested `borrow` blocks, zero `[r]` annotations on ordinary calls, automatic sequential reuse of `inout`.
- **Opt-in inferred regions only where values escape *upward* or brand an arena:**
  - Returning a zero-copy view up from a parser (`fn parse(buf: read[r] Bytes) -> RequestView[r]`) or branding handles (`Handle(Node, r)`) uses the exact lexical region depth semantics we just proved in `lean/VariantB.lean` — with **call-site region inference** so callers still write flat `parse(read raw)` with zero `borrow` nesting!
- **Strict linearity + `with ... close` scoping** works identically across both models and keeps `try` error paths leak-free.
