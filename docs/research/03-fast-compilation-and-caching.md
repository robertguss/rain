# Research 03: Sub-Second Native Compilation and Zero Disk Bloat

One of Rain's core motivations is eliminating Rust's two biggest daily workflow headaches: **multi-minute compile loops** and **multi-gigabyte per-repo `target/` directories** that quietly fill developers' drives.

---

## 1. Root Causes of Slow Rust Builds & Huge `target/` Directories

Primary compiler analyses identify four architectural causes that Rust is largely stuck with for ecosystem compatibility:

1. **LLVM in the dev/test inner loop:** LLVM excels at `-O3` optimization, not fast unoptimized codegen. Every edit-test cycle pays LLVM's IR lowering and GlobalISel/FastISel costs ([Rust 2026 Fast Builds Roadmap](https://goals.rust-lang.org/2026/roadmap-fast-builds.html)).
2. **Monomorphization explosion across crates and codegen units:** Generic functions are repeatedly monomorphized per crate and per codegen unit, creating accidentally quadratic compile work and ~5–10%+ duplicate machine code, bloating debug build directories to tens of gigabytes ([matklad: Fast Rust Builds](https://matklad.github.io/2021/09/04/fast-rust-builds.html); [Lattimore: Speeding up rustc by being lazy](https://davidlattimore.github.io/posts/2024/06/05/speeding-up-rustc-by-being-lazy.html); [Rust 2026 Polymorphization Goal](https://goals.rust-lang.org/2026/polymorphization.html)).
3. **Proc macros (`syn`/`serde`) and `build.rs` blocking pipelining:** Running procedural macros forces full binary compilation of macro crates before downstream crate metadata can even be computed ([matklad](https://matklad.github.io/2021/09/04/fast-rust-builds.html)).
4. **Per-workspace `target/` directories & duplicated `check`/`build`/`test` work:** Every repo recompiles and stores its own copy of identical dependencies and debug info, and `cargo check`, `cargo build`, and `cargo test` repeat overlapping work ([Rust 2026 Cross-Workspace Cache Goal](https://goals.rust-lang.org/2026/cargo-cross-workspace-cache.html); [Rust 2026 Fast Builds Roadmap](https://goals.rust-lang.org/2026/roadmap-fast-builds.html)).

---

## 2. Proven 2025–2026 Architectural Solutions

Rain can solve all four by construction from day one:

### 1. Dual-Tier Native Codegen (Instant Dev + Optimizing Release)
- **Dev / Test tier:** Never run LLVM `-O0` in the edit loop. Candidates to benchmark in Spike 3:
  - **TPDE** ([arXiv:2505.22610, May 2025](https://arxiv.org/pdf/2505.22610); [TPDE-LLVM Docs](https://docs.tpde.org/tpde-llvm-main.html)): Single-pass adaptable backend targeting x86-64 and AArch64; compiles **8–24× faster than LLVM `-O0`** (geomean 18.96× on AArch64!) and **4–5× faster than Cranelift** with near-LLVM-`-O0` runtime performance.
  - **Cranelift:** Mature pure-Rust fast codegen backend.
  - **Direct self-hosted x86-64 / AArch64 + incremental linker:** Zig's 2026 self-hosted incremental compilation + new linker rebuilds the entire Zig compiler itself in **~230–290 ms** ([Zig 2026 Devlog](https://zig.divio.city/devlog/2026/), [Zig #21165](https://github.com/ziglang/zig/issues/21165)).
- **Release tier (`--release`):** Lower Rain's clean typed SSA IR to LLVM (or C/clang `-O3`) so shipping binaries match or beat `rustc -O3` and `clang -O3`.

### 2. Zero Per-Repo `target/` Directories: One Global Content-Addressed LRU Cache
- Store compiled function stencils, IR artifacts, and linked executables in **one global cache** (e.g., `~/.cache/rain`) with a **hard configurable size cap and automatic LRU eviction** — leaving **0 bytes** of build artifacts inside project repositories.
- **Function-level stencil caching:** Inspired by **[Plenty's Cranelift stencil cache](https://cjrh.info/plenty/design/toolchain/02-architecture/cache.html)**, cache each compiled function's relocatable machine-code stencil keyed by content hash of its lowered IR, target, and compiler version. Two completely separate projects using identical stdlib/generic stencils share one cached entry automatically.
- **Unified query pipeline:** `rain check`, `rain test`, and `rain build` share the exact same incremental cache and never redo frontend work.

### 3. Language-Level Compile-Speed Discipline
- **Zero `build.rs` and zero procedural macros:** Compiler-known derives, layout reflection, and checked serialization eliminate `syn`-shaped serial bottlenecks and build-time supply-chain attacks in one stroke.
- **Polymorphic dev codegen ("monomorphic data, polymorphic code"):** Share compiled code across generic instantiations during dev/test builds, specializing aggressively only for `--release` ([Rust 2026 Polymorphization Goal](https://goals.rust-lang.org/2026/polymorphization.html)).
- **Wide, clean module dependency graphs:** Separate module interfaces from implementations so body edits never invalidate downstream type checking.
