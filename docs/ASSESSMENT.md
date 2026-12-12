# Rain at the start of v0.9

Engineering assessment of `bb8afffac2f3` on 2026-12-12. These are recommendations. The [Charter](CHARTER.md), [Reference](REFERENCE.md), [Style guide](STYLE.md) and [Roadmap](ROADMAP.md) retain their authority.

For the subsequent changes, measurements and open gates, see the [implementation record](research/v09-implementation.md).

**My recommendation is to keep the v0.9 destination and change what counts as progress toward it.** Give each new compiler feature a program that must work, a closely related program that must fail, and a check of the observable result. The first three priorities are detecting lost writes in simulation, preserving arithmetic meaning during repair and finding disagreements between compilers.

## What I think you are building

The [founding decision](decisions/000-mission-and-spike-plan.md) leaves Rain a distinct job alongside Mo and Dana. An agent should be able to build a native system with predictable resource use, then hand it to a human who can tell where memory lives, what can change, what must close and which operations can fail. A future port of a sibling language would test that proposition. The same design has to work for a packet parser and a storage engine.

That explains several otherwise unusual choices. A reader can see `read`, `inout` and `take` at a call. A signature pays for a region when a view escapes the call. A linear resource creates an obligation even on early return. A compiler diagnostic, the next build and a reproducible failing schedule are all part of the cost of writing a correct program.

The [first blind trial](../spikes/04-agent-convergence/REPORT.md) is the best design precedent in the repo. A graph program needed to mutate an arena with live handles. Treating an index like a pointer made that natural program impossible. The team separated handles from views, kept the move restrictions and reran the original programs. **Keep judging features by how much reasoning they remove from everyday code while preserving a checkable invariant.**

## What has earned confidence

- **Ownership rules have real clients.** [The telemetry node](../examples/workloads/telemetry_node.rain) combines borrowed frames, compact fields, owned JSON, aggregation, persistence and replay. Replay compares records against expected entries and consumes them. That tells us more about useful composition than separate feature demos.
- **The compiler and runtime have different jobs again.** [Stage-0](../src/check.c) checks specialized functions, effects, cleanup and bounds. The [driver](../tools/rain.py) builds module interfaces and links the shared [runtime](../runtime/rain_rt.h). This checkout already has the v0.9-0 extraction, while the CLI reports `0.8.1-dev`. The release Fibonacci gate produced 90 lines of C and a 16,392-byte executable here. Stage-1 still emits its own runtime helpers.
- **The test methods complement each other.** The grammar covers the shipped corpus. The Lean baseline protects theorem statements and definitions. The scheduler models include deliberately broken variants. Native loopback, thread sanitization and deterministic simulation cover different failure modes. The [callback interval tests](../tests/pr5_intervals.py) are especially good at pairing a rejected program with a small change that restores a valid proof.
- **The development loop is credible on a small project.** In a copy of the three-module example, editing a private function body reused two objects. Median edit-to-build was 293 ms across 11 edits with a warm toolchain. This is a local observation during the suite. Measure an installed compiler, cold runtime, large import graph and simultaneous editor requests separately before generalizing.
- **The current containers are a sound place to start optimization.** My differential checks matched Python in both sanitized and release builds. I compared 30,000 mixed map operations over 256 keys with four hash values, including every returned value, length and final lookup. For `sort_by` I compared every output element across 612 cases with a captured XOR key, six input shapes and sizes 0–99, 257 and 4,096. These checks cover integer data. Borrowed views, allocation failures and owned payloads still need their own tests.

## Where I would invest next

### 1. Make a simulated success mean the promised result

The highest-return small change is in [RESP recovery](../examples/workloads/resp_db.rain#L673). Recovering `user:1 = alice` earns 50 points. Absence of `user:2` and presence of `big` earn 25 each. When the client got an acknowledgement and replay succeeded, the [simulation assertion](../examples/workloads/resp_db.rain#L800) accepts any score of at least 50. Both outcomes can pass.

I removed `user:1` from the recovered map in a temporary copy immediately after replay. All five zero-fault simulation seeds passed. I independently required the acknowledgement, successful replay and exactly 50 points and saw all five pass again. Requiring all 100 points under zero faults passed the original and rejected the changed copy on seed one. This demonstrates a weakness in the test. I observed no spontaneous data loss. The native branch already requires the full score.

**Exit gate.** Check the actual acknowledged key and value directly after successful recovery. On failed recovery require a corresponding injected failure. Maintain separate facts for deletion, large values and compaction. Keep a deliberately wrong recovery result that this test must reject. Apply the same method to the [gateway's score range](../examples/workloads/http_gateway.rain#L734). More seeds become valuable once wrong answers reliably fail.

### 2. Make the agent loop preserve intent

The [v0.8 blind trial](research/19-v08-pressure-test.md) built a meaningful gateway and found real documentation issues in seven check iterations. The [18 repair fixtures](../tests/pr8_phase3_repair.py) check useful diagnostic text and then recheck a known edit. Sixteen repair functions ignore the hint argument. Two extract a guard. A green recheck demonstrates a possible compiling repair. It says little about how often a fresh agent will infer the right edit.

A concrete example is R505. Replacing a byte field with `v & 255` makes 256 become 0. That is appropriate for a low-byte operation and wrong for a parser required to reject 256. Both tasks can start with the same compiler error.

**Exit gate.** Give agents matched tasks with hidden behavioral tests. Include rejecting versus truncating, checked versus modular arithmetic, preserving cleanup on early return, and repairing a race without dropping work. Run several fresh attempts per task with a fixed tool budget. Record first correct run, edits, time, diagnostic repetitions and any broadened effects or weakened checks. Keep tasks that require changing an existing project. Prefer structured edits for mechanical fixes and explicit choices for changes of meaning.

### 3. Use the arithmetic prover more, and measure what it actually covers

I counted 406 wrapping arithmetic operators in the 12 standard library modules using the Rain tokenizer. For each, I changed only that operator in a temporary copy, ran Stage-0 and matched arithmetic certificates by line and column.

- **198** replacements produced a certificate at the changed site, including 57 in HTTP, 29 in JSON and 20 in Sort.
- **207** produced R503. This can mean intentional wrapping, missing preconditions or an analysis limitation. It does not establish overflow.
- **One** change in generic `binary_search_by` checked without a matching site certificate. Exercise it through a concrete instantiation before drawing a conclusion.

I then applied the 198 candidates together in temporary module copies. The 17 inline tests passed under ASan/UBSan with leak checking. Lean verified all 386 emitted certificates, up from 177 in the original modules. A generic source location can produce multiple certificates. Each module was checked independently with its normal imports. These candidates still need review for semantic equivalence across callers.

Start with counters, offsets and lengths in [HTTP](../std/http.rain) and [JSON](../std/json.rain). Preserve intentional modular arithmetic, especially in algorithms defined over fixed-width words. For each remaining rejection, reduce it to a small positive and negative pair. This gives the prover a backlog grounded in actual programs.

The [reference](REFERENCE.md#L177) already describes the proof boundary accurately. [Lean](../formal/RainCore.lean#L2927) proves deductions given premises. Stage-0 still supplies facts about control flow, mutation and loops. In a two-module test, checking a helper directly produced one certificate. Checking its importing entry produced an empty list, which verified as 0/0. The [driver](../tools/rain.py#L1466) checks dependencies but requests certificates only for the entry. **Exit gate.** Report the module, specialization and expected sites for each build. Check missing, duplicate and stale evidence against that inventory, with an explicit valid empty case. Extend the [Lean differential oracle](../tests/run_all.py#L2277) beyond its small effect and arithmetic language as new semantics land.

### 4. Define where authority originates and where failure stops

**Capabilities.** A bare `clock_now_ms()` in a function without `Clock` gave R501. A library function with the same signature could install `handle Clock with OsClock` inside its body, and an importing program with no clock effect checked successfully. The [checker](../src/check.c#L2685) restricts installation of the real FFI handler to the entry module. The [reference](REFERENCE.md#L100) also explicitly permits convenience printing without `Stdio`.

The distinction matters for the charter. A caller can see which effects it must supply. It cannot infer every OS facility a dependency may use from the signature alone. I would make real authority originate in the application or an explicitly delegated host, keep mock handlers convenient, and give printing a consistent rule. First document the current contract and inventory uses. Any language change belongs in a reviewed reference update. Test a dependency two imports deep, a callback and a spawned task, with and without a grant.

**Concurrency.** Canonical cown acquisition rules out a class of lock cycles. A program waiting for a condition no writer can satisfy still needs a progress argument. The [fiber model](../formal/tla/RainFiberScheduler.cfg) explores two workers, two waiters, one writer and a bounded version counter. The native [runtime](../runtime/rain_rt_fiber.c#L595) also has finite task capacity, allocations, OS threads and stack mappings. Some failures abort the process. An omitted Rain `Panic` effect does not guarantee recovery from those host failures. This is a source observation. I did not exhaust the host.

**Exit gate.** Define the behavior at capacity and distinguish recoverable operation failures, process termination and internal invariant violations. Run small-limit builds across nested spawn, an occupied pool, a pending join, a timeout and shutdown. Check bounded completion, exactly-once cleanup and no lost work. Pair model changes with a test that fails when a wakeup is deliberately removed, and exercise the native implementation under TSan as well as the simulator.

### 5. Separate compiler agreement from self-reproduction

The current [bootstrap test](../tests/run_all.py#L2469) compiles three example programs, checks targeted errors and hashes the generated Stage-2 and Stage-3 **C source**. This is useful reproducibility evidence for the existing subset. I built [Stage-1](../stage1/rainc1.rain) under sanitizers. It rejected all 12 current standard library files. Even the small function `fn f(x: Int) -> Int { return x + 1 }` produced different answers. Stage-0 reported R503, Stage-1 accepted it. Both accepted the explicit wrapping form. Keep the pair as a regression test and fail closed on unsupported semantics.

There is a dependency inversion in the [v0.9 plan](research/20-v09-architecture-plan.md#L54). Phase 2 requires all 12 modules while Phase 3 introduces features they already use. Ten modules contain 331 calls to `map_err` in total. [CLI](../std/cli.rain#L72) uses an inline closure, [Sort](../std/sort.rain#L372) takes comparator callbacks and [HTTP](../std/http.rain#L760) uses `isolate`. A chronological port cannot satisfy that gate as written.

**Exit gate.** Pull the prerequisites into Phase 2. Start with syntax and normalized declarations, then compare acceptance, primary diagnostic code and location, exported interfaces, execution results and emitted safety sites. Run invalid programs through both compilers. Label unsupported features explicitly. Keep Stage-0 as the reference until the discrepancies are explained against the language specification. Also define how Stage-1 gets installed and which Python driver and C runtime responsibilities remain after bootstrap.

## Suggested milestones and stopping rules

| Milestone | Concrete delivery | Evidence to advance |
| --- | --- | --- |
| Next patch | Fix the recovery assertion, preserve the negative control, add the arithmetic disagreement pair and map standard library prerequisites. | The original passes and the missing-write version fails. The Stage-1 disagreement is listed as open until the checker closes it. |
| v0.9a | Keep the planned map and sort work. Separate borrowed lookup, insertion strategy and sort partition changes so each can be measured. | Retain the [locked benchmark targets](research/20-v09-architecture-plan.md#L44) on the reference setup. Publish workloads, checksums, compiler flags and distributions. Include hit/miss mixtures, collision clusters, 23/24-byte keys, duplicate-heavy sort, owned values, allocation failure and live-view mutation rejection. |
| v0.9b | Build a modular compiler in Rain. Start with one vertical slice through a typed module such as Fmt. Pull in named error mapping, closures, contextual effects and isolation as needed. | Both compilers pass all 12 modules, their client fixtures and paired invalid examples. Require a concrete use of each public generic being claimed. Recheck the stage compiler's own dependency graph at every step. |
| v0.9c | Reach current workloads, including the new v0.9a APIs, and reproduce the compiler. | Generated C fixed point, semantic agreement on the supported corpus, sanitizer and leak gates, both OSes, a fresh blind maintenance task and a published discrepancy list. Split the release if needed. Preserve the meaning of parity. |
| v0.10 proposal | Make authority and overload behavior explicit. Use a long-running storage service with bounded resources, restart, partial I/O and shutdown as the test. | Check replay against an independent operation history after every chosen crash boundary. Show resource use over time, tail latency, overload behavior and per-capability tests. |
| v0.11 proposal | Test versatility outside networking and compilers with a bounded-memory streaming media transform or binary processing tool. | Set a memory budget, compare output with a reference implementation, measure allocations and latency per block, and have an unfamiliar user modify it from the published API documentation. |

I would keep the JIT, escaping closures, new transport protocols and additional platforms deferred while these questions are open. Revisit the JIT if profiling a realistic edit loop shows backend time dominates. Revisit closure escape if several independent workloads require awkward lifetime workarounds. Keep 1.0 a separate human decision.

## Scope and reproduction

I reviewed repository history, design decisions, implementation paths, pressure reports and tests. I ran the checkout on Linux x86-64 with Clang 18.1.3, Bison 3.8.2 and Lean 4.36.0. **The complete Linux fast tier passed**, including 224 checker cases, 37 locked Lean theorems, both TLC models, 250 static and 28 dynamic Lean comparisons, TSan, ASan/UBSan, deterministic simulations, packaging and the current bootstrap. The suite exercised 10,000 live fibers and 3,496 live TCP fibers here. The local suite command was `RAIN_CC=clang UBSAN_OPTIONS=halt_on_error=1 python3 -Bu tests/run_all.py --tier fast`. The additional probes used temporary files and caches. I did not rerun the full seed tier, macOS CI, historical cross-language benchmarks or a fresh blind agent trial. The [published comparisons](compare/rust.md) describe particular implementations and hardware. They do not settle general performance or usability.
