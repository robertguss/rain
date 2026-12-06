# Rain

**An agent-first, formally verified native systems programming language — designed, spiked, and built in the open from day one.**

> **Status: Phase 2 Active (M2.0 & M2.1 Complete).**
> Phase 0's four empirical spikes ([`spikes/`](spikes/README.md)), Phase 1's foundation, M2.0's Rain TigerStyle compiler hygiene ([`docs/STYLE.md`](docs/STYLE.md)), and M2.1's call-site-inferred lexical regions (`Bytes`, `Slice(r)`, `Arena(T)`, `Handle(T, r)`, explicit division) are live and verified by [`tests/run_all.py`](tests/run_all.py).

## Quickstart & Verification

```bash
python3 tests/run_all.py
python3 tools/rain.py run examples/http_slice.rain
python3 tools/rain.py run examples/arena_graph.rain
python3 tools/rain.py run --release examples/linear_ledger.rain
python3 tools/rain.py check --json examples/panic_free_math.rain
```

All build artifacts live exclusively in `~/.cache/rain` (or `$RAIN_CACHE_DIR`) under a strict LRU cap — **0 bytes** are ever written into the repository.

---

## Core Architecture (Validated in Phase 0, Locked in Phase 1)

- **Memory & Views without `'a` lifetime soup:** Flat `read`/`inout`/`take` mutable value semantics + opt-in call-site-inferred lexical regions separating interior pointer views (`Slice(r)`) from arena handles (`Handle(T, r)`) + strict linear resources (`with [var] x = ... close close_fn(take x)` and exhaustive `let Name { ... } = x` destructuring).
- **Safe, Uncolored Concurrency:** Deadlock-free Behaviour-Oriented Concurrency (`Cown(T)` + `when`), structured `scope { spawn ... }` fork-join parallelism, and zero-coloring lexical effects (`with Net, Alloc, Panic` — omitting `Panic` statically proves panic-freedom).
- **Sub-Second Builds & Zero Repo Disk Bloat:** Clean C17 emission (`clang -O0` dev / `-O3 -flto=thin` release) behind one global content-addressed LRU cache (`~/.cache/rain`) with interface-hash cutoff — **0 bytes** of `target/` artifacts in project repositories and release speed matching `rustc --release`.
- **Formally Verified Foundations:** Unambiguous Bison IELR(1) grammar (`%expect 0`, 0 shift/reduce and 0 reduce/reduce conflicts), zero-`sorry` Lean `v4.36.0` soundness proofs protected by anti-cheating `KernelCheck` baseline locks, and exhaustive TLA+ TLC scheduler models.

---

## Repository Map

- **[`docs/CHARTER.md`](docs/CHARTER.md)** — Governing constitution and the six locked architectural decisions.
- **[`docs/ROADMAP.md`](docs/ROADMAP.md)** — Ordered Phases 0–5 with concrete deliverables and exit gates.
- **[`docs/REFERENCE.md`](docs/REFERENCE.md)** — Rain v0.1 syntax, type taxonomy, region/linearity/concurrency rules, and diagnostic contract.
- **[`docs/STYLE.md`](docs/STYLE.md)** — Rain TigerStyle engineering, assertion, arena, and function-cap rules.
- **[`docs/research/`](docs/research/)** — Cited 2024–2026 research archive (memory safety, concurrency/effects, fast compilation/caching, and `formal-papers`/`CSLib`).
- **[`docs/decisions/000-mission-and-spike-plan.md`](docs/decisions/000-mission-and-spike-plan.md)** — Original Phase 0 decision record and alternatives evaluated.
- **[`spikes/README.md`](spikes/README.md)** — Complete public Phase 0 empirical spike lab (all 4 spikes verified and reproducible).
- **[`grammar/`](grammar/)** — GNU Bison 3.8+ IELR(1) conflict-free grammar and acceptance/rejection fixtures (Phase 1 M1.1).
- **[`formal/`](formal/)** — Hardened Lean 4 core soundness proofs and `KernelCheck` anti-cheating audit (Phase 1 M1.2).
- **[`src/`](src/)** + **[`tools/rain.py`](tools/rain.py)** — Zero-dependency C17 Stage-0 `rainc` compiler + global LRU cache CLI driver (Phase 1 M1.3).
- **[`examples/`](examples/)** — Native runnable Rain programs (`fibonacci.rain`, `linear_ledger.rain`, `panic_free_math.rain`, `http_slice.rain`, `arena_graph.rain`).
- **[`tests/run_all.py`](tests/run_all.py)** — End-to-end verification suite (grammar, Lean + tamper checks, ASan/UBSan `rainc` + native binaries, dev/ThinLTO release execution, 40 safety/JSON cases, LRU eviction, Rain TigerStyle lint, zero-comment & zero-bloat audits).
- **[`AGENTS.md`](AGENTS.md)** — Working rules and verification bar for AI agents contributing to Rain.
