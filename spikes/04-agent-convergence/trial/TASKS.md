# Blind Trial Tasks

Using **ONLY** `GUIDE.md` in this directory and the `--json` output of `rain_proto.py`, complete all 4 tasks below.

**Strict Rules:**
1. Do NOT read any files outside `spikes/04-agent-convergence/trial/` (do not inspect `rain_proto.py`, `test_proto.py`, `docs/`, or `spikes/01*`..`03*`).
2. Run every check with telemetry enabled:
   `RAIN_TELEMETRY_LOG=/tmp/rain-blind-telemetry.jsonl python3 spikes/04-agent-convergence/rain_proto.py --json <file>`
3. Zero comments in any `.rain` file.
4. Every file must pass `rain_proto.py` with `"ok": true` and zero diagnostics.

---

## Task 1: Zero-Copy Streaming HTTP Parser + Dual-Runtime Effect Handler
Write `spikes/04-agent-convergence/trial/solutions/task1_http.rain`:
- Declare `linear struct Socket { fd: Int }`, `struct RingBuf { cap: Int }`, `struct RequestView[r] { method: Slice(r), path: Slice(r) }`.
- Declare `extern fn`s:
  - `open_socket(port: Int) -> Result(Socket, Int) with Net`
  - `close_socket(s: take Socket) -> Unit`
  - `ring_new(cap: Int) -> RingBuf`
  - `ring_read(s: read Socket, rb: inout RingBuf) -> Result(Bytes, Int) with Net`
  - `slice_bytes[r](buf: read[r] Bytes, start: Int, len: Int) -> Slice(r)`
  - `route_checked[r](req: RequestView(r)) -> Int` (panic-free!)
- Implement:
  1. `fn parse_request[r](buf: read[r] Bytes) -> Result(RequestView(r), Int)` returning a zero-copy `RequestView(r)` sliced from `buf` (zero `Panic` effect).
  2. `fn handle_conn(port: Int) -> Result(Int, Int) with Net` that opens a `Socket` with `with ... close`, reads `raw` into a `RingBuf`, calls `parse_request(read raw)`, routes the view, and returns `ok(status)` (zero `Panic`, zero linear leaks on `try`).
  3. `fn run_dual(port: Int) -> Unit` that runs `handle_conn(port)` once under `handle Net with Blocking` and once under `handle Net with IoUring` (note: `run_dual` itself has NO `with Net` effect!).

## Task 2: Deadlock-Free Cyclic Multi-Account Ledger
Write `spikes/04-agent-convergence/trial/solutions/task2_ledger.rain`:
- Declare `struct Account { bal: Int }`, `linear struct Tx { id: Int }`, `value struct Receipt { amt: Int }`.
- Declare `extern fn`s:
  - `tx_begin(src: inout Account, dst: inout Account) -> Result(Tx, Int)`
  - `tx_commit(tx: take Tx) -> Result(Receipt, Int)`
  - `tx_rollback(tx: take Tx) -> Unit`
  - `has_funds(src: read Account, amt: Int) -> Bool`
- Implement:
  1. `fn transfer_one(src: inout Account, dst: inout Account, amt: Int) -> Result(Receipt, Int)` that opens `tx`, checks `has_funds(read src, amt)`, commits on `true`, rolls back on `false`, returning `Result(Receipt, Int)` with zero linear leaks and zero `Panic`.
  2. `fn cyclic_transfers(a: Cown(Account), b: Cown(Account), c: Cown(Account), amt: Int) -> Unit` that executes cyclic atomic transfers `(a, b)`, `(b, c)`, and `(c, a)` using `when(...)` blocks (deadlock-free, zero `lock(...)`, zero `Panic`).

## Task 3: Branded Arena Cyclic Task-DAG + Scoped Parallel Walk
Write `spikes/04-agent-convergence/trial/solutions/task3_dag.rain`:
- Declare `arena struct TaskNode { id: Int }`, `struct Metrics { count: Int }`, `struct GraphSnapshot { nodes: Int }`.
- Declare `extern fn`s:
  - `dag_new(cap: Int) -> Arena(TaskNode)`
  - `dag_free(g: take Arena(TaskNode)) -> Unit`
  - `dag_add[r](g: inout[r] Arena(TaskNode), id: Int) -> Handle(TaskNode, r)`
  - `dag_link[r](g: inout[r] Arena(TaskNode), a: Handle(TaskNode, r), b: Handle(TaskNode, r)) -> Result(Int, Int)`
  - `dag_snapshot(g: read Arena(TaskNode)) -> GraphSnapshot`
  - `walk_partition(snap: read GraphSnapshot, part: Int) -> Unit`
  - `metrics_inc(m: inout Metrics, delta: Int) -> Unit`
- Implement:
  1. `fn build_cycle[r](g: inout[r] Arena(TaskNode)) -> Result(Handle(TaskNode, r), Int)` adding two nodes and linking them in a cycle `a -> b -> a`.
  2. `fn run_dag(metrics: Cown(Metrics)) -> Result(Int, Int)` using `with dag = dag_new(64) { ... } close dag_free(dag)`, calling `build_cycle`, taking a `GraphSnapshot`, running two parallel read-only `spawn [snap]` tasks inside `scope { ... }`, updating `metrics` via `when (metrics) { ... }`, and returning `ok(0)`.

## Task 4: Diagnose and Repair Broken Rain Code
Copy `spikes/04-agent-convergence/trial/task4_broken.rain` to `spikes/04-agent-convergence/trial/solutions/task4_repair.rain`, run `rain_proto.py --json` on it, and fix **all 5 planted safety bugs** while keeping the intended behavior of each function (`safe_open_and_work`, `read_from_right_arena`, `atomic_transfer`, `panic_free_ratio`, `parse_owned_len`).
