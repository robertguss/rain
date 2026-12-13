# Rain v0.9 implementation and gates

The [macro roadmap](20-v09-architecture-plan.md) defines the release gates. This note follows the [assessment](../ASSESSMENT.md) and orders the implementation work within them.

## Immediate patch

For the RESP workload, an acknowledged write must recover the correct value after replay. Track deletion, the large-record length and checksum summary, and compaction acknowledgement separately. A replay failure must correspond to a simulated allocation or file fault. Zero-fault simulation also checks the native total. The negative controls remove an acknowledged key, substitute the wrong value, resurrect a deletion and corrupt the large-record summary. Each must fail on its own assertion line in simulation. The sanitized RESP run passed 5,000 seeds with 17,834 injected faults, 118,379 events, zero reported leaks and zero deadlocks. Fault reporting is per class for a whole seed, so it cannot attribute a particular failure to a particular call.

R505 has two possible intents. Extract the guard and mask from the diagnostic, run each repair against both contracts at the byte boundaries, and require the swapped contracts to fail. These are executable repair checks and do not measure a blind agent's success rate.

Record compiler disagreements separately from the bootstrap fixed point. The initial Stage-1 build accepted unrestricted signed addition, subtraction and multiplication where Stage-0 returned R503. These cases are now required regressions in the bootstrap comparison.

## Phase 1 implementation plan

1. Share the lookup and insertion search in generated Map and Set code. Cache the low bucket bits and an eight-bit tag. Carry both through displacement and backward shift. Retain full equality on tag matches. Grow by redistributing cached hashes under the same seed. Test growth, long collision chains, update at the load threshold, partial allocation failure and ownership.
2. Borrow a slice for Bytes-keyed searches. Preserve the existing owned return from copying lookups. Bind a returned view exclusively to the map, including for inline Bytes. Exercise key expiry, owner mutation and free, nested results, return regions and wrong key/value types.
3. Lock a Lean theorem relating tagged lookup to equality lookup and the borrowed result to a stable owner. Include a negative mutation and keep every prior lock.
4. Measure ordered, reversed, equal, duplicate-heavy and random comparator sorts. Add fast paths and improve partitioning while preserving the bounded depth fallback. Compare full outputs and owned payloads in release and sanitizer builds.
5. Report the reference workloads separately from regression probes. Require both published time targets on the designated machine, sanitizer and simulation coverage, the formal gates and both platforms before declaring Phase 1 complete.

## Phase 1 evidence on 2026-12-12

The [table emitter](../../src/emit_map.c) uses a one-based probe distance, with zero reserved for an empty slot. Each slot caches 24 low hash bits and the top eight bits. The largest allowed table needs 21 bucket bits. An insert resumes at the first displacement point. Growth retains the seed, redistributes the cached hashes and resets the pending insertion's distance. Equal keys must have equal hashes. A matching fingerprint still requires equality. This is a scalar implementation. SIMD group scanning remains unevaluated.

The [borrowed lookup contract](../REFERENCE.md) permits the key to expire while the view remains live. The checker protects the owner from mutation and movement while either the result or its extracted view is live. [Theorem 38](../../formal/RainCore.lean#L1206) proves equivalence of the abstract tagged and untagged probe, key identity and preservation of the selected value given a frozen owner. The C layout, lifetime checker and hash implementation remain outside that proof. KernelCheck verified 38 theorems and 188 definitions, and rejected 18 mutations including omission of key equality.

The [container tests](../../tests/pr9_containers.py) compare 30,000 mixed operations with a Python dictionary under four forced hash values. Instrumenting the generated Hash implementation counted exactly 112,724 calls, one per operation including membership and final lookups. The suite also checks inline and heap keys, embedded NULs, independent copies, live loans and wrong signatures. The growth and update fixture ran 200 seeds with 139 injected allocation failures. Simulated failures can also occur during setup. This count measures fault injections across the fixture.

[Comparator sorting](../../std/sort.rain#L372) recognizes monotone inputs in one scan. On partitions of at least 128 elements it uses the median of three medians. Before each swap, keys in `[lo, p)` are smaller than the pivot and keys in `[p, i)` are at least as large as the pivot. Each step swaps the next key with the key at `p`. A smaller key advances `p`. Otherwise the swap only rearranges two keys in the upper group, or swaps a key with itself. This removes the choice of swap destination. The partition still uses a scalar scan. The offset-block prototype was slower on this machine.

Only partitions larger than 14 need stack space. Once partitioning finishes, keys in separate leaves are already ordered relative to one another, and the depth fallback has heap-sorted any exhausted ranges. A single insertion pass can therefore stop after at most 14 steps per key. This argument assumes a consistent comparator. The same cutoff bounds both the partition and the final pass.

The Python oracle checks every output element for 840 small and medium cases in both release and ASan/UBSan builds. These include sizes around the insertion and pivot cutoffs, two distinct keys and a single outlier. A separate probe prints every signed value in the XOR benchmark after timing ends and compares the full sequence with Python at 500,000 and 1,048,576 elements. The callback suite counts exactly 63 comparisons for 64 equal, ascending or descending elements and checks a 256-row permutation with owned payloads. Lean verified 95 emitted sort certificates, 74 index bounds and 21 arithmetic sites. These certificates cover individual operations. The differential tests check the permutation and order.

### Reproducing the timings

Run `RAIN_CC=clang python3 -B tests/v09/bench.py` from the project root. It builds both workloads with `--release` at `-O3` and the driver's multi-module ThinLTO for Sort. It alternates execution order, checks every checksum and returns nonzero when a five-run median exceeds a target. Timings use each program's millisecond clock. The Linux x86-64 VM reported an AMD EPYC 9554P and Clang 18.1.3.

The historical map harness was unavailable in this checkout. The [new workload](../../tests/v09/hashmap.rain) constructs `key-0` through `key-99999`, uses each as its value, regenerates keys for two hit passes, compares every returned view and sums lengths. Timing includes key construction and excludes initial allocation and teardown. This reconstruction is provisional. The [existing XOR workload](../../examples/v07b_closure_spec.rain) times only the sort.

| Workload | Five samples in ms | Median | Target | Checksum |
| --- | --- | --- | --- | --- |
| Map, borrowed values | 36, 36, 35, 34, 52 | 36 | ≤36 | 1777780 |
| Sort, 500,000 values | 15, 15, 15, 14, 14 | 15 | ≤12 | 93217112692345238 |

A second, rotating run with other verification active gave the following samples. The owned variant copies with `map_get` and slices the resulting Bytes for the same equality check. Baseline refers to the original table and sort implementations at `bb8afff`.

| Variant | Five samples in ms |
| --- | --- |
| Baseline map, owned | 48, 41, 42, 58, 42 |
| Tagged map, owned | 43, 47, 46, 41, 42 |
| Tagged map, borrowed | 33, 40, 51, 51, 35 |
| Baseline sort | 16, 15, 16, 16, 15 |
| Monotone scan and median of nine | 16, 16, 17, 16, 15 |
| Paired comparisons and insertion cutoff of 24 | 14, 15, 14, 15, 15 |

After the Linux suite finished, the benchmark script measured 35, 35, 34, 35, 36 ms for Map and 14, 15, 14, 14, 14 ms for Sort. The medians were 35 and 14 ms. Both checksums matched. The script returned 1 because Sort exceeded 12 ms.

The next revision used the scalar swap and deferred insertion described above. With the Linux regression suite active, Map took 42, 37, 36, 39, 33 ms and Sort took 12, 12, 12, 20, 12 ms. The script returned 1 for the 37 ms Map median. Both checksums matched.

### Integer formatting in the Map workload

The Map workload formats 300,000 integer suffixes. Both Bytes and ByteBuf now use the same stack buffer of at most 20 bytes. Unsigned subtraction obtains the magnitude of the most negative integer without signed overflow. Both append paths check capacity before writing. The [runtime oracle](../../tests/v09/decimal.c) compares the output with `snprintf` for 100,000 generated signed values, zero, the signed limits and the neighbors of each power of ten through 10¹⁸. It also checks that a failed two-byte append leaves the final byte available for a one-byte append at the 16 MiB limit.

To isolate formatting, a temporary variant of the benchmark only built the same keys three times and summed their lengths (2,666,670). I linked each workload's object against both release archives and alternated execution order over 12 pairs. With verification active the median time to construct keys went from 19 to 7 ms. The complete Map medians in that run were 97.5 and 78.5 ms. The machine was heavily loaded. These numbers measure the effect of runtime formatting on that workload and cannot establish table performance in isolation.

Before the formatter change a separate five-sample run gave Map 38 ms and Sort 12 ms. The first measurement after the change gave Map 30 ms and Sort 13 ms. Three more runs had paired medians of 58/18, 40/13 and 35/13 ms (Map/Sort). All checksums matched.

After the clean Linux fast tier finished, three further five-sample runs produced the following results. Every checksum matched. Sort missed its target in all three runs, so each invocation exited with status 1.

| Batch | Map samples in ms | Map median | Sort samples in ms | Sort median |
| --- | --- | --- | --- | --- |
| 1 | 38, 37, 36, 35, 27 | 36 | 17, 13, 21, 22, 12 | 17 |
| 2 | 32, 40, 42, 31, 30 | 32 | 14, 14, 12, 15, 12 | 14 |
| 3 | 60, 36, 40, 38, 55 | 40 | 13, 14, 16, 16, 13 | 14 |

**Phase 1 stays open.** Recover or agree on a canonical Map workload and repeat on an idle reference machine. The eight-element offset-block prototype took 19–20 ms and was discarded. The current approach retains the insertion bounds and differs from the proposed block partition. Keep both performance thresholds, the existing correctness gates and the macOS run.

## Stage-1 prerequisites for Phase 2

The existing [bootstrap compiler](../../stage1/rainc1.rain) now tracks signed bounds, refines simple comparisons and conjunctions, joins branches, forgets mutable facts at loop entry and invalidates facts on inout calls. It checks both ends of addition and subtraction and all four multiplication corners. Signed operations in emitted C use checked helpers that abort on overflow. Explicit wrapping remains modular. Checked operations in the lexer and emitter handle cases where the bootstrap cannot establish a relational bound. This is a conservative subset of Stage-0. In particular it lacks general relational proofs and complete loop analysis.

The [bootstrap checks](../../tests/pr9_contracts.py) require Stage-0, Stage-1 and Stage-2 to agree on 12 positive and 14 negative cases, including R503 source lines, and execute boundary calculations under sanitizers. Stage-2 and Stage-3 produced identical C in the Linux bootstrap. Before the Fmt work, Stage-1 rejected all 12 standard library modules.

Run `bin/rain build --sanitize stage1/rainc1.rain -o /tmp/rainc1` and `python3 -B tests/pr9_contracts.py --require-std-check /tmp/rainc1` to make any remaining module rejection fail the command. The normal suite reports that backlog separately and requires Stage-1 and Stage-2 to agree. Frontend acceptance alone cannot establish the inline execution gate.

### First standard library module

Fmt was the first standard library module to pass. Stage-1 and Stage-2 emit byte-identical C for the unmodified [Fmt module](../../std/fmt.rain) and a [client](../../tests/v09/fmt_client.rain). The [bootstrap suite](../../tests/stage1_fmt.py) builds that C against the shared sanitized runtime, runs it with leak checks and compares each test result with Stage-0. It checks the exact integer and bulk RESP responses, both mapped errors, successful and failed `try` propagation and derived enum equality. Two corrupted expected responses must fail on the same lines across all stages. The 24-byte payload exercises heap-backed Bytes cleanup on success and failed assertion. Another 28 invalid programs require matching primary diagnostic codes and lines.

To emit the two test programs after building the bootstrap compiler, run

```sh
/tmp/rainc1 emit-tests std/fmt.rain /tmp/fmt.c
/tmp/rainc1 emit-tests --dep std/fmt.rain tests/v09/fmt_client.rain /tmp/client.c
```

The test runner prints one integer per entry-module test. Zero indicates success. A failed assertion reports its source line and the process exits with status 1. The dependency's own tests run separately. An entry module with no tests returns status 2 without emitting a runner. An unbound module qualifier produces R401. A private or absent function in a bound module produces R402. The ordinary bootstrap `emit` path still uses its standalone runtime helpers.

### Modular bootstrap and codecs

Stage-1 and Stage-2 compile and execute the unmodified tests for **12 of 12** standard library modules. The passing modules are [Fmt](../../std/fmt.rain), [Utf8](../../std/utf8.rain), [Base64](../../std/base64.rain), [Path](../../std/path.rain), [Cli](../../std/cli.rain), [Log](../../std/log.rain), [Url](../../std/url.rain), [Math](../../std/math.rain), [Crypto](../../std/crypto.rain), [Json](../../std/json.rain), [Sort](../../std/sort.rain) and [Http](../../std/http.rain). The [lexer](../../stage1/lex.rain) owns token definitions, keyword recognition and scanning. The [resolver](../../stage1/resolve.rain) uses the lexer and the [numeric module](../../stage1/numeric.rain) to evaluate constants. The [borrow checker](../../stage1/borrow.rain) uses the lexer and resolver. The [index checker](../../stage1/indexing.rain) tracks bounds across mutations. The [ownership module](../../stage1/ownership.rain) generates cleanup, copy and list operations. The [callback module](../../stage1/callbacks.rain) resolves callback arguments and checks captures. The [isolation module](../../stage1/isolation.rain) emits trap frames and registers live resources for cleanup. The [network module](../../stage1/network.rain) describes the TCP operations. The compiler imports all nine. Stage-0 discovers the sibling files. Supply every dependency once with `--dep` when rebuilding with Stage-1 or Stage-2. The bootstrap deliberately reverses the order between builds.

```sh
bin/rain build --sanitize stage1/rainc1.rain -o /tmp/rainc1
/tmp/rainc1 emit --dep stage1/lex.rain --dep stage1/resolve.rain --dep stage1/borrow.rain --dep stage1/numeric.rain --dep stage1/indexing.rain --dep stage1/ownership.rain --dep stage1/callbacks.rain --dep stage1/isolation.rain --dep stage1/network.rain stage1/rainc1.rain /tmp/stage2.c
clang -std=c17 -O1 -fsanitize=address,undefined /tmp/stage2.c -o /tmp/rainc2
/tmp/rainc2 emit --dep stage1/network.rain --dep stage1/isolation.rain --dep stage1/callbacks.rain --dep stage1/ownership.rain --dep stage1/indexing.rain --dep stage1/numeric.rain --dep stage1/borrow.rain --dep stage1/resolve.rain --dep stage1/lex.rain stage1/rainc1.rain /tmp/stage3.c
cmp /tmp/stage2.c /tmp/stage3.c
```

The [codec checks](../../tests/stage1_codecs.py) compile the original modules and generated clients against the sanitized shared runtime. Each client defines a function with the same name as one in its dependency. Function lookup distinguishes the entry module from the dependency and emits separate C names. Both clients must agree with Stage-0 and produce identical C at Stage-1 and Stage-2.

- The Utf8 client compares validity and scalar counts with Python's strict decoder on 31 inputs. It checks the first scalar and byte width for valid inputs, including the shortest and longest encodings. Invalid cases include overlong encodings, surrogates, truncated sequences and values above U+10FFFF. A modified expected scalar must fail on the correct source line.
- The Base64 client compares both alphabets against Python's encodings of all 256 byte values. It checks both decoders and verifies that a noncanonical tail after a valid group leaves the destination untouched.
- [Control flow checks](../../tests/v09/stage1_flow.rain) cover skipped side effects and skipped failing `try` expressions, bitwise precedence, shifts outside 0–63, range endpoints evaluated once and ownership of both `Result` arms. Another 25 invalid programs check diagnostic codes and lines, including a bound from the wrong slice, a missing lower bound, a move across loop iterations and an unconsumed linear result.

After confirming byte-identical Stage-1 and Stage-2 output, the suite also compiles a C test driver against each generated module. Python supplies the expected bytes and counts. The Utf8 driver checks all 1,112,064 Unicode scalar values, rejects each nonempty proper prefix of a multibyte encoding and checks validity and scalar count on all 65,792 one- and two-byte inputs. The Base64 driver checks one deterministic byte string per length from 0 through 4,096 in both alphabets, including decoded lengths and exact bytes. These checks exercise generated code independently of the inline test runner.

The interval checker retains the identity of an immutable slice behind a length bound and whether that bound is strict. It combines facts for true conjunctions and false disjunctions, so early returns on invalid byte offsets leave usable facts for each remaining access. Indexed slice loads require a nonnegative lower bound and a strict upper bound from the same slice. These checks cover the codec patterns. Stage-0 remains the reference for general relational proofs, mutation, aliasing and lifetime checks.

### Module resolution and Path

The resolver walks imports from the entry module in source order. It tracks active and completed modules, diagnoses cycles and visits a shared dependency once. The resolver collects type names throughout the graph, then resolves fields and function signatures. The compiler emits bodies only after those passes finish. Functions belong to their defining module. A client can use only its direct imports and their public names. Generated dependency names use the traversal order so argument order does not change the C. Errors in named modules include a module name and a file-relative line number.

[Module tests](../../tests/stage1_modules.py) compile a diamond with private functions and structures of the same names in both branches. Both compilers must emit identical C for all six dependency orders. The entry test must pass even though the leaf contains an intentionally failing test. Fourteen rejection cases cover cycles, duplicate and unused inputs, missing imports, visibility and errors inside dependencies. A separate test builds and executes a chain of 128 dependencies in both argument orders and then adds a cycle at the last edge.

The shared runtime owns the storage for `List(Bytes)`. Generated code tracks which temporary or local owns a byte string, transfers it into a list or return value, and drops remaining owners on each exit. A `continue` runs cleanups inside the current loop and keeps enclosing resources live. A `Result` match can fall through to the next statement. The compiler conservatively rejects ownership changes to outer bindings in a fallthrough arm.

[Path tests](../../tests/stage1_path.py) compare the original inline test and an importing client across all three stages. They force a failed assertion with live heap allocations, check ten invalid programs against Stage-0 and run a standalone client that grows the segment list. After comparing generated C, a driver checks path cleaning, joining, basenames, directories, extensions and relative-path validation on 2,810 inputs against Python. For each of those six operations a separate simulation grows a list past its initial capacity and builds a heap-backed result. Five of the six paths also discard a long segment. The harness counts allocation events, then injects a fault at each event in isolation. All 64 failures returned `PathError.Oom` with zero live allocations.

### Command-line arguments and loop ownership

`Cli.collect_args` frees its partially filled list before returning an error. Stage-1 now checks the ownership of outer bindings on paths that reach the next iteration, including `continue`. A returning match arm can consume the list. A path that carries the move into another iteration still produces R208.

A borrowed loop can bind an element alone or an index and an element. Iterating over `List(Bytes)` borrows each string and prevents mutation of the list during the loop. Bounds from `bytes_len` and iteration apply only to the source string. Short-circuit conditions can prove a bound for the right operand without extending it past the expression.

An inline `map_err` callback runs only on failure. Stage-1 supports one inferred or annotated parameter. Errors and read-only captures can be `Int`, `Bool` or an enum with supported payloads. Returns inside the callback clean up its locals and resume the enclosing expression.

The [Cli checks](../../tests/stage1_cli.py) run the original inline test and an [importing client](../../tests/v09/cli_client.rain) across all three stages. They check a deliberately failing assertion and compare diagnostic codes and lines for 30 invalid programs. A driver compares argument bytes, flags, options and positional arguments against a Python oracle for 60 argument vectors, including empty strings, repeated options, `--`, UTF-8 and the inline storage boundary. A standalone program also checks process arguments and exit codes for both option forms, the separator, an unexpected value and a missing value. It switches from `OsEnv` to `MockEnv` and checks that real arguments become visible again after both `continue` and normal block exit.

Injecting one allocation failure at a time exposed two library errors. Failure to copy an argument in `collect_args` produced `OutOfRange`. Failure to copy a separate option value in `get_option` produced `MissingValue`. Both now produce `CliError.Oom`. All nine injected failures across two command lines report the expected errors without leaks. A separate client checks restoration of the enclosing `Env` handler after a successful return and three allocation failures.

### Log and enum payloads

The [Log checks](../../tests/stage1_log.py) run both original Log tests and an [importing client](../../tests/v09/log_client.rain) across all three compiler stages. Log imports Utf8. The client sees the public `LogError` type and uses `map_err` to construct and unpack `LogError.Io(Int)`. A deliberately incorrect assertion must fail on the same line at every stage.

Stage-1 accepts up to 32 variants per enum and four `Int`, `Bool` or `Float64` fields per variant. Fieldless enums keep their integer representation. Payload enums use a tag and a C union of typed structs. Constructors initialize the active variant. The compiler uses its own `MatchMember.Field(Int, Int)` to select the variant and field in a match. Derived equality checks tags before comparing active fields. It equates both signed zeros and all NaNs. A match preserves the sign of zero.

Enum matches evaluate the input once and select the first matching arm in source order. A wildcard (`_ => { ... }`) covers the remaining variants, including variants with payloads. Bindings stay local to the selected arm. The bootstrap still requires explicit `ok` and `err` arms for `Result`.

Generated tests exercise all 121 field combinations of length zero through four, in groups of at most 32 variants. Additional cases cover subnormal numbers, infinities, NaNs and signed zeros, including list growth and result extraction. Another 56 invalid programs check diagnostic codes and lines for constructors, patterns and capabilities, including a 33rd variant and local functions named after Clock or Stdio builtins.

A C driver exercises Stage-0 output and the byte-identical Stage-1 and Stage-2 output against the shared runtime. It checks 80 combinations of level, message and destination against Python, including all ASCII controls, malformed UTF-8, multibyte text and both signed integer limits. Invalid text must leave the existing destination untouched. Each successful Stdio event must write once with the mock clock's timestamp. Both a short write and a failed write must produce `LogError.Io(1)`. All 12 allocation failures injected while escaping a long message returned `LogError.Oom` without a partial record or leak. A standalone program also checks restoration of nested Clock and Stdio handlers.

### Borrowed URL views

The [Url checks](../../tests/stage1_url.py) run the three original tests and five [client tests](../../tests/v09/url_client.rain) at all three stages. `Url.query_get[r, s]` returns a slice of the URL. The caller can change the search key while the result is live. Moving or changing the URL itself must wait until the result's last use. The tests also exercise direct subslices of inline Bytes, heap Bytes and ByteBuf, static fields alongside borrowed fields, and a `break` inside a match that must release a buffer and leave only the inner loop.

Stage-1 tracks a single region on a view struct and distinct region parameters on functions. It carries that information through calls, field access, destructuring, `Result` bindings and iteration. A subslice requires evidence for `0 <= start <= end <= len` on the same source. A length proof for another slice in the same region is insufficient. Assigning a static slice to a borrowed binding preserves its declared or inferred region, including in loops that can execute zero times. The 72 invalid programs compare the first diagnostic code and line with Stage-0. The checker scans upcoming uses and enclosing loops for live views. This conservative check can count a shadowed name or an unreachable use.

The sanitized driver checks ports, component offsets, query results and errors on 2,710 inputs. Every returned slice must lie within the original input. Another 1,248 cases compare binary percent encoding and decoding with Python, including every byte, lowercase escapes, literal plus signs and invalid digits in either position. Four injected allocation failures cover staging and destination growth in both directions. Failed operations must leave a sentinel byte as the entire destination.

The four-module compiler outgrew a fixed 1 MiB output buffer in the standalone runtime. ByteBuf now grows on demand up to 16 MiB. A standalone client decodes and re-encodes a query starting with one byte of capacity. A separate limit check grows a buffer to exactly 16 MiB and checks that an oversized request preserves the pointer, length, capacity and first byte.

### Math and binary64 arithmetic

Stage-1 scans an entire decimal literal before checking integer overflow. A fractional part or exponent selects `Float64`, and the lexer still recognizes `0..4` as an integer range. It rejects malformed exponents, nonfinite literals and float tokens longer than 127 bytes. The emitter reconstructs literals from their exact bits, including negative zero. Generated C disables implicit multiply-add contraction. Explicit `float_fma` remains fused. Standalone Math programs link with `-lm`.

The compiler evaluates numeric constants with operator precedence, parentheses and earlier constant references. Integer operations distinguish checked and wrapping arithmetic. Each floating-point intermediate in a constant must be finite. At runtime division by zero follows IEEE-754. Ordinary comparisons keep NaNs unordered. The `Float64` implementations of `Eq`, `Ord` and `Hash` treat signed zeros alike and use one value for all NaNs, ordered after positive infinity.

An [importing client](../../tests/v09/math_client.rain) exposed a Stage-0 ordering bug. `PI` worked inside functions but `const PERIOD: Float64 = PI * 2.0` failed with R303. The [reference checker](../../src/check_v02.c) now evaluates imported interface constants before local declarations, preserving declaration order within each group. A three-module regression verifies integer limits, signed zero and arithmetic across two interface boundaries.

The [Math checks](../../tests/stage1_math.py) run the original golden test, five client tests and a deliberately failing assertion across all three stages. The client includes list growth, typed errors through `map_err` and `Result` matching with a floating-point payload. They compare 143 decimal literals against Python's binary64 representation, including halfway cases and the 127-byte boundary. All stages agree on diagnostic codes and lines for 94 invalid programs and three additional invalid initializers using imported constants.

A separate driver compares the observed bits of all 14 public functions against Stage-0 in both shared and standalone builds. The 5,392 inputs include every exponent with both signs and a cross product of boundary values. The 75,488 results per build check compiler agreement. The original golden test provides independent accuracy checks.

### Crypto and indexed writes

Stage-1 accepts integer complement in expressions and constants. It checks both reads and writes against the length of the indexed container. Scalar stores support `List(Int)`, `List(Bool)` and `List(Float64)`. The compiler evaluates the right-hand side before evaluating the index once. A nonnegative mask on either side of `&` bounds an index. A guard can constrain one index against two different inputs, as in `Crypto.ct_eq`.

A length fact records the binding and the point where the length was observed. Popping a list, clearing a buffer or passing either to an unknown mutating function invalidates earlier facts. The checker also rejects a loop that relies on a length measured before entry when a later iteration could see a shorter container. Checking the current length inside the loop is sufficient. Invalidation is conservative across branches.

The [Crypto checks](../../tests/stage1_crypto.py) run the original vectors, an importing client, a deliberately failing assertion and a standalone HMAC program. They compare the first diagnostic code and line on 36 invalid programs. The sanitized driver checks all six exports against 2,621 cases using Python's SHA-256, HMAC, hexadecimal and byte equality results. Cases include binary data, padding and key boundaries, unequal lengths and the hex encoder's size limit. Equality tests check results only. They give no timing guarantee.

For a 120-byte message and a 131-byte HMAC key, the driver fails each observed allocation in turn across five fallible exports. Both implementations now exercise the same 44 allocation failures. Each returned `CryptoError.Oom` under leak checks. The two self-hosted compilers produced byte-identical test C.

### Json and owned payloads

The [Json checks](../../tests/stage1_json.py) run both original inline tests, six [client tests](../../tests/v09/json_client.rain), a deliberately failing assertion and a standalone parse, lookup and encode program. The client exercises qualified `close` and `defer` calls to `Json.free_doc`. A node retrieved with `Json.get_node` retains its own string after the document is freed. The checker compares diagnostic codes and lines with Stage-0 on 42 invalid programs, including stale slice bounds, incorrect cleanup targets, borrowed moves, incomplete destructuring and reuse after a move.

The shared runtime stores owned `Bytes` directly in record fields and enum variants. Matching or destructuring transfers bound strings and leaves discarded fields for cleanup. A `Result` drops only its active payload. Propagating an error with `try` preserves the error while cleaning up surrounding values. Lists copy on `list_get`, move on `list_pop`, and drop replaced or rejected elements. A two-string test injects failures at list creation, growth and each field copy. If the second copy fails, the first copy must be reclaimed without touching the source.

The sanitized driver compares encoded bytes and exact error codes across 413 inputs, including seeded documents, strings at the inline storage boundary, malformed Unicode, depth limits and growing arrays and objects. Python also decodes successful outputs and compares them with the inputs. The simulator checks the same 62 allocation failures in Stage-0 and the self-hosted output. Json previously reported an invalid index when a valid lookup ran out of memory copying a key or string. Both implementations now return `JsonError.Oom` for that failure and preserve `JsonError.OutOfBounds` for a bad index.

### Ordering and list swaps

Stage-1 emits `Ord.cmp` for `Int`, `Bool`, `Bytes` and `Slice` alongside `Float64`. Integer comparison works across the full signed range. Byte strings and slices compare by content, then by length when one is a prefix. `list_swap` checks both indices before moving either element. It exchanges the stored values in place, including records with owned strings, without cloning or changing the list length.

The [Sort tests](../../tests/stage1_sort.py) run the complete [standard module](../../std/sort.rain) and its original inline test, then exercise the same functions through an import and through concrete wrappers for C drivers. They check ordering before and after sorting and verify both present and absent search keys. Stage-0 and the self-hosted compilers sort 76 integer lists of up to 4,096 elements, comparing every element in both ascending and descending order with Python’s `sorted`. The cases include signed limits, reversed lists, repeated keys and seeded random data. Shared and standalone builds exercise byte-string sorting, embedded zeros, invalid indices, self-swaps and record ownership. A simulator test shuffles 256 heap strings with a 47-byte common prefix and every possible final byte. Both builds using the shared runtime preserve all 256 original buffers in both orders with zero allocation events during sorting. Seventeen invalid programs check diagnostic codes and lines across the three stages.

### Specializing functions constrained by Ord

Stage-1 recognizes a single type parameter with an `Ord` constraint. It infers the type from a direct argument or a `List(T)`, checks the remaining arguments and creates a concrete signature. A call that reaches another generic function adds its body to the same work list. Recursive calls reuse their existing signature. Each declaration and concrete type gets a distinct C function, even when callers in different modules use the same name.

The imported client exercises `Int`, `Bytes`, `Bool` and `Float64` lists, including NaN and signed zero. It checks the number of generated definitions, nested generic calls, recursion, ownership transfer and a generic call inside a loop that requires a second bounds check. Static slices can be direct arguments. A borrowed slice tied to a local region cannot become a generic type argument. The tests compare errors on 22 invalid programs across all three stages.

For an unused template, Stage-1 tries parsing the body with `Int` as a temporary type and discards the generated code and symbols. It reports syntax errors encountered during that pass. A preceding type error can stop the pass before a later syntax error, so this check has less coverage than Stage-0’s independent parser. Multiple type parameters, nested generic types, other trait constraints and user-defined implementations remain open.

### Comparator callbacks

The compiler also specializes a single unconstrained `[T]` for the three comparator functions in Sort. It infers the element type from an earlier argument, so records can be sorted without implementing `Ord`. A parameter of type `fn(read T, read T) -> Int` accepts a named function, a forwarded comparator or an inline closure. Generated C passes a function pointer and a stack environment. A named function reuses one adapter across calls.

The importing client sorts records containing heap strings, counts comparisons through an `inout` capture, and calls a comparator through an immutable alias inside another closure. Captures support mutable integers, booleans and floats, plus read-only strings and comparators. A possible write invalidates the captured integer’s bounds even if the list may be empty. The compiler checks conflicts against arguments on both sides of the closure and against other captures. Passing a scalar by value takes a copy before the callback runs, so the callback can still update the original. The tests compare the diagnostic code and line for 31 invalid programs, including inaccessible functions, conflicting borrows, mutable callback bindings, missing effects, mismatched signatures and unchecked arithmetic.

Capture discovery scans names in the closure body, so local shadowing can cause conservative rejections. Escaping closures and ownership transfer through captures remain outside this implementation.

### Integer bounds in while loops

Stage-1 first checks each loop with unknown mutable integer ranges. If that loses an arithmetic or indexing proof, the compiler retries with the numeric ranges known at entry. Each `continue` and the end of a body that can fall through contribute a range for the next iteration. If a bound fails on either path, Stage-1 widens that endpoint to the corresponding signed limit, discards the attempted output and checks again. A `break` or `return` cannot reach the next iteration. After the loop, mutable integers again have unknown bounds. Wrapping arithmetic retains a numeric range only if every possible result fits.

For a counted `for` loop, the compiler scans the body for assignments and `inout` arguments. It discards the corresponding integer bounds at entry and exit. Untouched integers keep their bounds, which lets the nested pivot-selection loop in `sort_by` preserve the outer partition bounds.

Only a stable pass can emit code. The checker allows eight passes per loop and 32 retries per function or test. If it exhausts either budget without a proof, it reports the original failure. The [loop tests](../../tests/stage1_loops.py) exercise increments, a countdown, early exits and checked indexing. They compare diagnostic codes and locations with Stage-0 for 25 invalid programs including mutations through `inout`, nested loops, wrapping overflow and stale bounds after a break. Two cases require another pass even after a later arithmetic failure, because an earlier read or subtraction is unsafe on the next iteration.

### Isolation and cleanup

An `isolate` block produces a `Result(T, Int)`. Stage-1 infers `T` from the yields, checks that paths terminate and enables `Panic` only inside the block. It rejects writes to outer bindings, moves of outer owned values, linear yields, local borrows and jumps out of the block. A loop entirely inside the block may use `break` and `continue`.

The compiler registers live cleanup actions before a potentially trapping operation. On success it removes the registrations and leaves normal scope cleanup in place. On a trap the shared runtime runs registered actions in reverse order down to the innermost frame and returns the trap code. The standalone emitter implements the same limits of 32 frames and 512 cleanup entries for sequential programs. A successful yield moves its payload before releasing local resources. Ownership checks descend through nested `Result` payloads, including a heap string returned inside a second result.

The [isolation checks](../../tests/stage1_isolation.py) run the original nested buffer and list example, repeated traps, owned yields, handler restoration and 32 invalid programs. A standalone test records the order of two closers during both panic and success. The tests exercise the sequential language subset. Concurrent scopes and cowns are outside this coverage.

### Http and TCP

The [Http checks](../../tests/stage1_http.py) run the original [Http module](../../std/http.rain), including its RFC 9112 test, and compare the generated programs with Stage-0. A loopback client sends a POST containing a zero byte through a named handler and a closure that counts calls. Each handler reads the method, target and request buffer, then writes to the response buffer. The compiler matches callback parameters by position, type and mode. Signatures can mix `read` and `inout` parameters and return `Int`. Mutable calls invalidate numeric bounds and must respect live borrows.

`TcpListener` and `TcpStream` are linear. The compiler checks the `Net` effect, verifies that the closer matches the handle and emits cleanup for normal returns, errors and panic. Tests rebind a listener's port after a trap, observe EOF on the peer after a trapped accept, and verify restoration of a surrounding mock handler. The negative cases cover effect propagation, moves, aliasing, mutable arguments and callback signatures.

For programs that use `Net` or TCP types, ordinary `emit` selects the shared runtime. Compile the generated C with the runtime headers and matching archive as for `emit-tests`. The compiler bootstrap remains standalone. A separate client built with `emit` sends two requests to a loopback server. It verifies exact request bytes, skips a 100 response, decodes a chunked binary payload and rejects a response exceeding the caller's limit.

An additional test checks every incomplete prefix of a request. It then sends the complete request through the isolated parser and checks its long method and target after freeing the input buffer. Incomplete and malformed headers retain their distinct errors. The simulator fails the buffer allocation and each string allocation in turn. Both compilers must report `HttpError.Oom` and release any earlier allocation. A client writes a response with an embedded zero byte, parses it from a growing buffer and checks both the header and the body. Clearing the buffer after the last use is legal. Three earlier clears must produce R104 at the same line as Stage-0.

### Remaining scope

Stage-1 needs explicit dependency files. Resolution uses declared module names and does not implement package discovery. The standalone runtime still uses 1,024-byte inline Bytes and lists of up to 262,144 elements. Heap and allocation-failure checks use the shared runtime. General lifetime proofs, nested owned aggregates, owning `map_err` callbacks, general closure captures, nonnumeric constants and general trait dispatch remain open. Stage-1 rejects a record containing another owned record or enum with R307.

The bootstrap suite requires every module to pass frontend checking, including dependencies for Json and Log. To run just this check, use `python3 -B tests/pr9_contracts.py --require-std-check /tmp/rainc1 /tmp/rainc2`. The per-module tests separately compile and run the generated C against the sanitized shared runtime.

| Client group | Required capabilities beyond parsing declarations |
| --- | --- |
| Fmt, Base64, Utf8 | Typed errors, derive, match, named function callbacks for map_err, borrowed slices, ByteBuf, cleanup |
| Path, Url, Cli | Lists, contextual closures, Env effects, loops, string and slice operations |
| Json, Log | Utf8 imports, recursive calls, linear documents, enums with payloads, numeric conversion, Stdio |
| Crypto, Math | Bitwise and modular arithmetic, Float64 and conversion rules |
| Sort | Generic lists, trait constraints, comparator callbacks, captured state and bounds |
| Http | Handler callbacks, isolate, Net effects and linear streams |

## Phase 3 example coverage

All 43 Rain source files in `examples/` pass Stage-0 checking. Stage-1 and Stage-2 currently accept the same eight, including the three files of the multi-module example. This inventory counts source files. Executing a workload requires separate tests. The [inventory](../../tests/pr9_contracts.py) supplies transitive dependencies, compares both self-hosted stages and fails on a regression in any of the eight passing files. To list the first diagnostic for every open example, run

```sh
python3 -B tests/pr9_contracts.py --check-examples /tmp/rainc1 /tmp/rainc2
```

The [closure example](../../examples/v07b_closure_spec.rain) runs unchanged. The [Sort checks](../../tests/stage1_sort.py) compare the original inline test across all three compilers and run each executable with 1, 4,096 and 200,000 elements. A Python implementation generates the same signed values, sorts them by the masked key and computes the expected checksum independently. The test checks that elapsed time is nonnegative. It makes no performance claim about closure specialization. Invalid counts, overflow and excess arguments must produce the same exit codes without printing results.

The [capability checks](../../tests/stage1_log.py) run the original [OS capabilities](../../examples/os_capabilities.rain) inline test under mock Files, Clock, Env, Stdio and Net handlers. A second test replaces heap-backed values in both stores and checks that the earlier copies survive. The mock clock tests cover saturation at both endpoints. Stage-1 uses the shared runtime for programs calling `clock_now_ms`, `clock_tick`, `env_get`, `env_mock_set`, `file_read`, `file_write`, `file_sync` or `slice_parse_int`, as well as programs using Net or TCP types.

The reference checker and Stage-1 include `-1` in the range of `stdio_write`, since an output or flush error can return that value. Subtracting the largest signed integer from the result still fits. Subtracting one more can overflow and must report R503. Both cases have regression tests.

### Next gates

1. Run [v0.6a](../../examples/v06a_closures.rain) unchanged. Start with by-value callback parameters, then check explicit Panic effects and the last use of a locally bound capturing closure. Compare against its expected result of 319 and the existing rejection corpus.
2. Extend capability handling for [v0.6b](../../examples/v06b_os_caps.rain), including Unix streams. Check resource release on success, error and panic before covering concurrent calls.
3. Add cown ownership and scoped spawning for [v0.6c](../../examples/v06c_std_http_math.rain) and [v0.7a](../../examples/v07a_mn_fibers.rain). Verify real execution and deterministic replay. Signal and TLS workloads still need package and FFI support.
4. Complete the tooling, certificate, dual-OS and blind-trial gates in the [architecture plan](20-v09-architecture-plan.md). Stage-0 remains the reference.


## Verification scope

The Linux fast tier passed during the Http and capability work. The checker and certificate suites also passed separately after the output range correction. A second bootstrap run enabled leak checks throughout, and the example inventory ran separately with both sanitized compilers. Coverage included the TLA+ models and negative controls, ASan/UBSan, TSan, Lean differential oracle, packaging, style and build-artifact audits. The ten-module bootstrap with capability operations produced identical Stage-2 and Stage-3 C with SHA-256 prefix `48e587fbc5020b66`. Separate checks covered 168 loop variants, 256 generic calls to same-named functions in two modules under both dependency orders, and the earlier 5,000-seed RESP run. The full tier, macOS run and fresh blind trial remain outstanding.
