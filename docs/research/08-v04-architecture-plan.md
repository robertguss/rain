# Research 08 — Rain v0.4 Architecture Plan (Real Systems Completeness)

**Date:** 2026-12-06  
**Branch:** `feat/rain-v0.4`  
**Objective:** Ground Rain v0.4's five systems-completeness pillars in 2024–2026 PL and systems research: zero-vtable monomorphized traits with decidable coherence, linear Robin Hood `Map(K, V)` / `Set(K)`, unlimited `ByteBuf` I/O + real uncolored `kqueue`/`epoll` reactor, PLDI 2025 Labeled Union-Find Wuffs affine proving, and minimal `rain.toml` + `std/` packages + parallel VOPR (`rain sim --jobs`).

---

## 1. Cited 2024–2026 Research Foundations

1. **Zero-Vtable Static Traits & Decidable Coherence:**
   - D. Racordon, E. Flesselle & C. N. Pham (EPFL / Hylo, Feb 2025), [*On the State of Coherence in the Land of Type Classes*](https://arxiv.org/pdf/2502.20546), *The Art, Science, and Engineering of Programming*, vol. 10, no. 1, 2025.
   - [Austral Language Specification](https://austral-lang.org/spec/spec.html) and [Hylo Language Specification](https://hylo-lang.org/docs/reference/specification/).
   - **Adopted rule:** Static monomorphized traits (`trait Eq`, `trait Hash`, `trait Ord`, plus user traits) invoked explicitly as `Trait.method(...)` (keeping Bison IELR(1) `%expect 0` and uniform `read`/`inout`/`take` modes), at most one `impl Trait for TypeConstructor` per `(Trait, TypeConstructor)` pair, orphan rule (`impl` in `Trait` or `Type` module), zero blanket `impl[T] Trait for T`, and zero dynamic `dyn Trait` vtables (`R315`).
2. **Linear Robin Hood `Map(K, V)` & `Set(K)` with Backward-Shift Deletion:**
   - [Rust `libstd` Robin Hood probe-variance analysis](https://github.com/rust-lang/rust/blob/729d3f07b4a6c558a7e86f1786a6905faddcfea8/src/libstd/collections/hash/map.rs), [Zig backward-shift Robin Hood open addressing](https://gist.github.com/lithdew/1b93e41f6a2c6830f42aa4623c04b74e), and [`robin-table`](https://github.com/didarulilm/robin-table).
   - **Adopted rule:** 100% portable C17 Robin Hood open addressing with backward-shift deletion (zero tombstones, 87.5% load factor, geometric 2x growth with `RAIN_SIM_OOM`), keyed hashing seeded via OS CSPRNG in production and `g_rain_sim_seed` in `-DRAIN_SIM_MODE`, gated by `K: Eq + Hash`.
3. **Unlimited `ByteBuf` I/O & Uncolored `kqueue`/`epoll` Reactor:**
   - Zig `std.Io` ([PR #25592](https://github.com/ziglang/zig/pull/25592), Oct 2025; [LWN Dec 2025](https://lwn.net/Articles/1046084/)), [OCaml 5 Eio](https://github.com/ocaml-multicore/eio/), and [TigerBeetle `io_uring`/`kqueue` abstraction](https://tigerbeetle.com/blog/2022-11-23-a-friendly-abstraction-over-iouring-and-kqueue/).
   - **Adopted rule:** Break the 1 KB `Bytes` I/O cap via `tcp_recv_buf` + `tcp_set_timeout` + atomic `file_rename`/`file_remove`/`file_append_buf`/`file_exists`, and wire a real non-blocking `kqueue` (macOS) / `epoll` (Linux) readiness loop into `handle Net with IoUring` with zero `async`/`await` coloring.
4. **PLDI 2025 Labeled Union-Find for $O(n \cdot \alpha(n))$ Wuffs Affine Bounds Proving:**
   - D. Lesbre, M. Lemerre, H. R. Ait-El-Hara & F. Bobot (**PLDI 2025**), [*Relational Abstractions Based on Labeled Union-Find*](https://binsec.github.io/assets/publications/papers/2025-pldi.pdf); [Wuffs Facts](https://github.com/google/wuffs/blob/main/doc/note/facts.md).
   - **Adopted rule:** Attach `(luf_parent, luf_delta)` over $(\mathbb{Z}, +, 0)$ to `IVar` in `src/interval.c` so `let end = off + hdr_sz; buf[off .. end]` proves `end - off == hdr_sz` and transfers `end <= total` to `off + hdr_sz <= total` in $O(\alpha(n))$ amortized time with zero SMT solver.
5. **Minimal Packages (`rain.toml` + `std/`) & Parallel VOPR (`rain sim --jobs`):**
   - [TigerBeetle VOPR](https://github.com/tigerbeetle/tigerbeetle/blob/main/docs/internals/vopr.md) and Blind v0.3 Agent telemetry ([`07-v03-pressure-test.md`](07-v03-pressure-test.md)).
   - **Adopted rule:** Dotted `import std.Sort` / `import pkg.Mod` + minimal `rain.toml` resolved into the existing global LRU cache (`0` bytes repo bloat), deterministic lowest-failing-seed `rain sim --jobs N`, `sim_is_active() -> Bool`, and rich `rain test --json` failure payloads (`line`, `expected`, `actual`).

---

## 2. Mechanized Lean 4 Theorems Added in v0.4 (`22 -> 25` Locked Theorems)

- **#23 (`v0.4a`):** `RainCore.luf_path_compression_preserves_affine_diff` — proves the additive Labeled Union-Find path-compression recurrence preserves exact integer affine differences `x - y = c`.
- **#24 (`v0.4b`):** `RainCore.robin_hood_backshift_preserves_lookup` — proves the 1-step backward-shift probe-distance reduction invariant on a shifted Robin Hood entry (decrementing `psl` by 1 preserves probe-distance monotonicity).
- **#25 (`v0.4c`):** `RainCore.atomic_rename_preserves_durable_snapshot` — proves crash-recovery over the abstract VFS state transition (unsynced tmp vs synced atomic rename) always recovers either the previous synced WAL or the complete new durable snapshot.
