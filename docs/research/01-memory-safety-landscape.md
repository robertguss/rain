# Research 01: 2024–2026 Memory Safety, Ownership, and AI-Agent Verification Landscape

A complete, cited survey of the memory-safety models, empirical AI-agent verification studies, and red-team failure modes evaluated before locking Rain's design.

---

## 1. The Core Problem

A zero-GC systems language aims to eliminate three classes of bugs while preserving raw native speed and exact memory layout control:

1. **Use-after-free / dangling references:** Accessing memory after its owning allocation has been freed or reallocated.
2. **Data races:** Unsynchronized concurrent read/write or write/write access to shared memory across threads.
3. **Resource leaks & broken protocols:** Failing to close files, release locks, commit/rollback transactions, or free arenas.

Rust prevents (1) and (2) statically via **"Shared XOR Mutable"** plus explicit **`'a` lifetime parameters**, but pays steep costs: viral lifetime syntax, friction on graphs/ASTs/observers, `unsafe` escape hatches, and *affine* types (which allow silent leaks and prevent fallible destructors).

---

## 2. Empirical 2026 Findings on AI Agents Writing Verified Systems Code

Modern PL design for AI authors should be grounded in empirical measurements rather than intuition:

- **Frontier agents can produce real systems proofs when feedback loops are tight:** On **VeruSAGE-Bench** (849 proof tasks across 8 real Rust/Verus OS, storage, and allocator systems), frontier models solved **81%–94%** autonomously — including an OS codebase unpublished before training cutoffs ([VeruSAGE-Bench, 2026](https://arxiv.org/html/2512.18436); [UIUC study, Apr 2026](https://arxiv.org/html/2512.18436v2)).
- **The main bottleneck is dialect/representation confusion, not raw logic:**
  - An **Oct 2026 case study on the Asterinas OS kernel** (1,587 failure episodes across 270 repair traces) found **60% of LLM failures occurred before proof reasoning even began**: 28% syntax/import/parse failures and **32% mode/wrapper confusion** (mixing `exec`/`spec`/`proof` boundaries, `Tracked` wrappers, and reference forms) ([Liu et al., Oct 2026](https://doi.org/10.1145/3832783.3834504)).
  - **AlgoVeri (Feb 2026)** evaluated identical specifications across Dafny, Verus (Rust), and Lean: pass rates dropped sharply under Rust's low-level pointer/syntax ceremony compared to higher-automation uniform representations ([Zhao et al., arXiv:2602.09464](https://arxiv.org/pdf/2602.09464)).
  - A **Spring 2026 Stanford study** on translating `curve25519-dalek` to Verus found **~50% of failures never reached the prover**, failing earlier in parsing, name resolution, or the lifetime checker ([Stanford CS191W, 2026](https://cs191w.stanford.edu/projects/Spring2026/_Mark___Athiri_.pdf)).
- **Existing "agent-first languages" mostly live at the VM/WASM tier:** Catalogues at [agentlanguages.dev](https://agentlanguages.dev/) and [ilo-lang.ai](https://ilo-lang.ai/docs/ecosystem/languages-for-agents/) categorize current efforts into Syntactic (e.g., [Vera](https://veralang.dev/), which deletes variable names in favor of De Bruijn `@T.n` slots — hostile to human readers), Verification ([Kōdo](https://kodo-lang.dev/), [Marv](https://github.com/joaoh82/marv-lang)), and Orchestration. Very few target zero-GC native systems while staying clean for humans to audit.

---

## 3. Survey of 9 Memory-Safety Models (Through Late 2026)

### 1. Mutable Value Semantics + Second-Class Borrows *(Hylo, Mojo, Swift)*
- Values are independent and owned by default. Functions pass arguments as `read` (immutable borrow), `inout` (exclusive in-place mutation), or `take` (move). Because borrows cannot escape into long-lived structs, `'a` lifetime annotations do not exist.
- **Sources:** [Hylo Introduction](https://hylo-lang.org/introduction/), [Mojo Ownership Deep Dive (2024)](https://www.modular.com/blog/deep-dive-into-ownership-in-mojo).
- **Red-team critiques:** [Second-Class References (Borretti)](https://borretti.me/article/second-class-references) and [Ruminating about Mutable Value Semantics (Brandon, 2024)](https://www.scattered-thoughts.net/writing/ruminating-about-mutable-value-semantics/) highlight concrete pain points: you cannot write Rust-style external iterators (`Iter<'a, T>`) or zero-copy borrowed structs (`HttpRequest<'a>`), and you still need explicit `.clone()` when duplicating values.

### 2. Strict Linear Types + Lexical Borrowing *(Austral, OOPSLA 2025 BoCa)*
- Resources must be consumed **exact once** (preventing leaks and enabling checked protocol completion like `close`/`commit`/`rollback`). Lexical `borrow` scopes temporarily lend a linear resource without manually threading return values.
- **Sources:** [Introducing Austral](https://borretti.me/article/introducing-austral) (~700-line linearity checker), [Type Systems for Memory Safety](https://borretti.me/article/type-systems-memory-safety), and *"From Linearity to Borrowing"* (OOPSLA 2025, Wagner, Gierczak, Marshall, Li, Ahmed — [DOI 10.1145/3764117](https://doi.org/10.1145/3764117), [PDF](http://www.ccs.neu.edu/home/amal/papers/borrowing.pdf)), which formalizes the Borrow Calculus (`BoCa`) and Borrow Logic (`BoLo`) proving **both leak-free reclamation and termination**.
- **Red-team critique:** Strict linearity collides with early error returns (`try`/`?`) unless paired with clean `with`/`defer` scoping or applied selectively to resources rather than every plain value.

### 3. Modal Types: Locality, Uniqueness, Portability, Contention *(OxCaml / DRFCaml, 2024–2026)*
- Values carry orthogonal modal axes instead of lifetime parameters: `local` vs `global` (cannot escape the lexical region → safe stack allocation and zero-copy views), `unique` vs `aliased`, `portable` vs `nonportable`, and `uncontended` vs `contended`.
- **Sources:** *"Oxidizing OCaml with Modal Memory Management"* ([ICFP 2024](https://dlnext.acm.org/doi/10.1145/3674642)), *"Data Race Freedom à la Mode"* ([POPL 2025](https://doi.org/10.1145/3704859)), and *"Mode Crossing"* ([Aug 2026](https://doi.org/10.1145/3828681)), mechanized in Rocq/Iris and deployed at Jane Street.
- **Key insight for Rain:** Even adopting **just the single-bit `local` mode** fixes the zero-copy view / slice / parser-struct gap of pure second-class borrows without adding `'a` lifetime variables.

### 4. Isolated Regions & Arenas *(Verona, Spegion ECOOP 2025, Purdue OOPSLA 2026)*
- Groups related objects (graphs, ASTs, request heaps) into isolated regions with $O(1)$ bulk deallocation and lock-free cross-thread transfer.
- **Sources:**
  - **Microsoft Project Verona:** *"Reference Capabilities for Flexible Memory Management"* ([OOPSLA 2023/2024](https://doi.org/10.1145/3622846), [Verona Publications](https://microsoft.github.io/verona/publications.html)) and dynamic region ownership in **Lungfish** ([PLDI 2025](https://dl.acm.org/doi/full/10.1145/3729313)).
  - **Spegion:** *"Implicit and Non-Lexical Regions with Sized Allocations"* ([ECOOP 2025](https://doi.org/10.4230/lipics.ecoop.2025.15)) — non-lexical, splittable regions with compile-time size bounds preventing over-allocation.
  - **When Lifetimes Liberate:** *"A Type System for Arenas with Higher-Order Reachability Tracking"* ([OOPSLA 2026](https://dl.acm.org/doi/full/10.1145/3798254), [arXiv:2509.04253](https://arxiv.org/abs/2509.04253)) — unifies individual heap allocations, lexical stack allocations, and co-allocated shadow arenas under one `Ref[T]` type, proven safe in Rocq (notes open type-inference / avoidance-problem challenges).
- **Red-team critique of Handle-based Arenas:** Typed handles (`Handle(Node)`) introduce the "part-whole conflict" (functions must receive the arena to dereference handles) and catch freed/wrong-arena handle misuse at runtime rather than compile time unless region-branded ([Second-Class References](https://borretti.me/article/second-class-references)).

### 5. Reachability Types & Capture Checking *(Purdue 2024–2025, Scala 3 Capybara 2026)*
- Tracks capture/reachability sets (`^{a, b}`) in types, unifying object-capabilities, closure escapes, separation, and memory safety.
- **Sources:** *Polymorphic Reachability Types* ([POPL 2024](https://dl.acm.org/doi/10.1145/3632856)), *Complete the Cycle* ([OOPSLA 2025](https://dl.acm.org/doi/10.1145/3763172)), *Capture Now, Consume Later* ([arXiv:2510.08939](https://arxiv.org/abs/2510.08939)), and **System Capybara** ([arXiv:2607.09383, July 2026](https://arxiv.org/abs/2607.09383)), whose core calculus is proven sound in **Lean 4** for memory safety and data-race freedom.

### 6. Group Borrowing & Safe Shared Mutability *(Valen 2026, Ante 2025–2026)*
- Relaxes "Shared XOR Mutable" to "No Use-After-Free," allowing multiple aliases to mutate an object while statically forbidding mutations that invalidate inner references.
- **Sources:** [Valen Group Borrowing (Oct 2026)](https://verdagon.dev/blog/valen-group-borrowing), [Group Borrowing Intro (Aug 2025)](https://verdagon.dev/blog/group-borrowing), [Ante Vision & Shared Mutability (2025–2026)](https://antelang.org/blog/vision/), [Ante Memory Management](https://antelang.org/categories/memory-management/).
- **Red-team critique:** Highly experimental as of late 2026 and not yet mechanized in Lean/Rocq.

### 7. Ghost Ownership / Permission Tokens *(GhostCell, VerusBelt PLDI 2026, Creusot CPP 2026)*
- Separates data structure pointers (which may form cycles/graphs) from a zero-byte compile-time permission token that controls read/write access and erases completely at runtime.
- **Sources:** **VerusBelt** — PLDI 2026 Distinguished Paper ([PLDI 2026](https://pldi26.sigplan.org/details/pldi-2026-papers/82/VerusBelt-A-Semantic-Foundation-for-Verus-s-Proof-Oriented-Extensions-to-the-Rust-Ty)), **Ghost Ownership in Creusot** ([CPP/POPL 2026](https://popl26.sigplan.org/details/CPP-2026-papers/3/Using-Ghost-Ownership-to-Verify-Union-Find-and-Persistent-Arrays-in-Rust)), and **Tree Borrows** — PLDI 2025 Distinguished Paper ([PLDI 2025](https://pldi25.sigplan.org/details/pldi-2025-papers/42/Tree-Borrows)).

### 8. Compile-Time Reference Counting + Reuse *(Perceus / Koka / Roc / Lobster)*
- Eliminates ~95% of runtime RC operations statically and recycles dead allocations in place ([Lobster Memory Management](http://aardappel.github.io/lobster/memory_management.html); [2023–2026 Research Substrate](https://tamnd.github.io/brain/research/memory-management/overview/00_research_substrate_2023_2026/)).
- **Note for Rain:** Mo already builds on Perceus. Keeping Rain free of implicit RC headers differentiates Rain sharply and preserves exact raw-struct bare-metal layout.

### 9. Generational References *(Vale / Valen)*
- Detects dangling pointers via generation-counter checks (~10.8% base overhead before region check-elision, approaching 0% in pure regions) ([Vale Memory Safety](https://vale.dev/memory-safe), [Generational References](https://verdagon.dev/blog/generational-references), [Valen Boundary Safety (Oct 2026)](https://verdagon.dev/blog/boundary-memory-safety)).
- **Red-team critique:** Catches use-after-free via runtime traps rather than compile-time rejection.

---

## 4. Refinement Types & SMT Solvers: Crucial Lesson Learned

Tools like **Verus** ([SOSP 2024](https://dl.acm.org/doi/10.1145/3694715.3695952)), **Flux** ([PLDI 2023](https://dl.acm.org/doi/10.1145/3591283)), **Thrust** ([PLDI 2025](https://dl.acm.org/doi/10.1145/3729333)), **RefinedRust** ([PLDI 2024](https://dl.acm.org/doi/full/10.1145/3656422)), and **Flex** ([arXiv:2607.12226, July 2026](https://arxiv.org/abs/2607.12226)) prove bounds, arithmetic, and functional invariants statically.

However, a **PLDI 2025 empirical usability study** ([Usability Barriers for Liquid Types](https://dl.acm.org/doi/full/10.1145/3729327)) documented severe compile-time blowups and opaque Z3 hangs/timeouts in real codebases, and Flex showed a trustworthy Lean CHC solver is currently ~100× slower than Z3.

**Architectural takeaway:** Keep `rain check` and `rain build` 100% deterministic, fast, and Z3-free; keep deeper SMT/Lean proof obligations in an explicit `rain verify` pass.

---

## 5. The 4 Independent Design Dials Being Spiked

| Dial | Scope | Candidates Entering Spike Lab |
| --- | --- | --- |
| **1. Everyday Data & Views** | Structs, slices, parsers, buffers | MVS + one-bit `local` view structs vs. lightweight lexical region borrows (`BoCa`/Austral) |
| **2. Graphs & Bulk Memory** | Caches, DAGs, ASTs, request heaps | Isolated Arenas + typed/generational handles vs. region-scoped real borrows / ghost keys |
| **3. Resource Lifecycles** | Files, sockets, locks, transactions, arenas | Strict linear types with `with`/`defer` sugar vs. selective linearity |
| **4. Extra Safety** | Bounds, overflow, panic-freedom, authority | Zero ambient capabilities, isolated C FFI, checked/effect-tracked `Panic` |
