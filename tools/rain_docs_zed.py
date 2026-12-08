from typing import List


RAIN_BLOB = "https://github.com/robertguss/rain/blob/ab0fd7c/"
ZED_BLOB = "https://github.com/zedlanguage/zed/blob/b5bc26f/"


def zed_link(path: str, label: str = "") -> str:
    text = label or path
    return f'<a href="{ZED_BLOB}{path}">{text}</a>'


def rain_link(path: str, label: str = "") -> str:
    text = label or path
    return f'<a href="{RAIN_BLOB}{path}">{text}</a>'


def render_zed_charts() -> str:
    return (
        '<div class="charts-grid">'
        '<figure class="chart-frame">'
        "<h3>Codebase footprint by repository</h3>"
        '<svg class="chart-svg" viewBox="0 0 460 236" role="img" '
        'aria-label="Horizontal bar chart comparing Rain and Zed lines of code">'
        '<rect x="0" y="0" width="460" height="236" fill="#ffffff"></rect>'
        '<line x1="142" y1="12" x2="142" y2="206" stroke="#d5dcdf" stroke-width="1"></line>'
        '<line x1="238" y1="12" x2="238" y2="206" stroke="#eef1ef" stroke-width="1"></line>'
        '<line x1="334" y1="12" x2="334" y2="206" stroke="#eef1ef" stroke-width="1"></line>'
        '<line x1="430" y1="12" x2="430" y2="206" stroke="#eef1ef" stroke-width="1"></line>'
        '<text x="134" y="34" text-anchor="end" font-family="IBM Plex Sans, sans-serif" '
        'font-size="13" fill="#14191c" font-weight="600">Rain C17 src/</text>'
        '<rect x="142" y="20" width="5" height="18" rx="2" fill="#0f5c63"></rect>'
        '<text x="155" y="34" font-family="IBM Plex Sans, sans-serif" font-size="13" '
        'fill="#49565e">30.4K LOC</text>'
        '<text x="134" y="72" text-anchor="end" font-family="IBM Plex Sans, sans-serif" '
        'font-size="13" fill="#14191c" font-weight="600">Rain total repo</text>'
        '<rect x="142" y="58" width="12" height="18" rx="2" fill="#0f5c63"></rect>'
        '<text x="162" y="72" font-family="IBM Plex Sans, sans-serif" font-size="13" '
        'fill="#49565e">76.8K LOC (216 files)</text>'
        '<text x="134" y="114" text-anchor="end" font-family="IBM Plex Sans, sans-serif" '
        'font-size="13" fill="#14191c" font-weight="600">Zed .zed tree</text>'
        '<rect x="142" y="100" width="32" height="18" rx="2" fill="#6f8791"></rect>'
        '<text x="182" y="114" font-family="IBM Plex Sans, sans-serif" font-size="13" '
        'fill="#49565e">211.0K LOC</text>'
        '<text x="134" y="152" text-anchor="end" font-family="IBM Plex Sans, sans-serif" '
        'font-size="13" fill="#14191c" font-weight="600">Zed Rust src/</text>'
        '<rect x="142" y="138" width="131" height="18" rx="2" fill="#3a525c"></rect>'
        '<text x="281" y="152" font-family="IBM Plex Sans, sans-serif" font-size="13" '
        'fill="#49565e">869.5K non-test</text>'
        '<text x="134" y="190" text-anchor="end" font-family="IBM Plex Sans, sans-serif" '
        'font-size="13" fill="#14191c" font-weight="600">Zed Rust total</text>'
        '<rect x="142" y="176" width="257" height="18" rx="2" fill="#14191c"></rect>'
        '<text x="407" y="190" font-family="IBM Plex Sans, sans-serif" font-size="13" '
        'fill="#14191c" font-weight="600">1.71M</text>'
        '<text x="142" y="226" font-family="IBM Plex Sans, sans-serif" font-size="12" '
        'fill="#49565e">0</text>'
        '<text x="238" y="226" text-anchor="middle" font-family="IBM Plex Sans, sans-serif" '
        'font-size="12" fill="#49565e">640K</text>'
        '<text x="334" y="226" text-anchor="middle" font-family="IBM Plex Sans, sans-serif" '
        'font-size="12" fill="#49565e">1.28M</text>'
        '<text x="430" y="226" text-anchor="end" font-family="IBM Plex Sans, sans-serif" '
        'font-size="12" fill="#49565e">1.92M LOC</text>'
        "</svg>"
        '<figcaption class="chart-caption">Measured directly on disk: Rain '
        "<code>ab0fd7c</code> vs. Zed <code>b5bc26f</code> (excluding 12.4K LOC of Zed "
        "<code>design/</code> Markdown specs). Zed's Rust workspace is 56x larger than "
        "Rain's C17 compiler.</figcaption>"
        "</figure>"
        '<figure class="chart-frame">'
        "<h3>Zed post-audit DAG and corpus reality</h3>"
        '<svg class="chart-svg" viewBox="0 0 460 236" role="img" '
        'aria-label="Stacked proportion bars showing Zed macro goals and corpus status">'
        '<rect x="0" y="0" width="460" height="236" fill="#ffffff"></rect>'
        '<text x="0" y="22" font-family="IBM Plex Sans, sans-serif" font-size="13" '
        'fill="#14191c" font-weight="600">Macro goals in docs/plan_dag.md (76 total)</text>'
        '<rect x="0" y="30" width="73" height="22" fill="#0f5c63"></rect>'
        '<rect x="73" y="30" width="66" height="22" fill="#6aa7ad"></rect>'
        '<rect x="139" y="30" width="6" height="22" fill="#c98a1c"></rect>'
        '<rect x="145" y="30" width="315" height="22" fill="#e2e7e9"></rect>'
        '<text x="0" y="70" font-family="IBM Plex Sans, sans-serif" font-size="12.5" '
        'fill="#49565e">12 Done (16%) · 11 Verifying (14%) · 1 Active · 52 Pending (68%)</text>'
        '<text x="0" y="106" font-family="IBM Plex Sans, sans-serif" font-size="13" '
        'fill="#14191c" font-weight="600">Sub-tasks in docs/plan_dag.md (376 total)</text>'
        '<rect x="0" y="114" width="208" height="22" fill="#0f5c63"></rect>'
        '<rect x="208" y="114" width="18" height="22" fill="#6aa7ad"></rect>'
        '<rect x="226" y="114" width="3" height="22" fill="#c98a1c"></rect>'
        '<rect x="229" y="114" width="231" height="22" fill="#e2e7e9"></rect>'
        '<text x="0" y="154" font-family="IBM Plex Sans, sans-serif" font-size="12.5" '
        'fill="#49565e">170 Done (45%) · 15 Verifying · 2 Active · 3 Deferred · 186 Pending</text>'
        '<text x="0" y="190" font-family="IBM Plex Sans, sans-serif" font-size="13" '
        'fill="#14191c" font-weight="600">Disk corpus compile_source contract (39 units)</text>'
        '<rect x="0" y="198" width="24" height="22" fill="#0f5c63"></rect>'
        '<rect x="24" y="198" width="436" height="22" fill="#c95b6a"></rect>'
        '<text x="0" y="234" font-family="IBM Plex Sans, sans-serif" font-size="12.5" '
        'fill="#871d2a" font-weight="600">'
        "2/39 units compile cleanly · 37/39 fail compile_source (0/31 mains)</text>"
        "</svg>"
        '<figcaption class="chart-caption">Sourced directly from Zed\'s own '
        f"{zed_link('docs/plan_dag.md')} and "
        f"{zed_link('crates/zed-driver/tests/corpus_all_31.rs')}.</figcaption>"
        "</figure>"
        "</div>"
    )


def render_zed_table() -> str:
    rows: List[str] = [
        (
            "<tr>"
            '<td class="col-topic" data-label="Topic">'
            'Section 4 scorecard ("What Zed Already Does Better")</td>'
            '<td class="col-claim" data-label="Claim in rain.html">'
            "Ranks Zed ahead of Rain across 9 dimensions, with a 1-line note that Rain's edge "
            'is "complete end-to-end CLI wiring."</td>'
            '<td class="col-status" data-label="Assessment">'
            '<span class="status-cell status-gap">Skewed</span></td>'
            '<td class="col-truth" data-label="Verified source-code reality">'
            "Grades Rain's shipped, natively executed v0.7 code against Zed's specs and unwired "
            "library islands. Five cells bury <code>(pending ... wiring)</code> caveats, and even "
            "unflagged items (WTO solver, DBSP, <code>zed-opt</code>, corpus execution) are "
            f"reopened in {zed_link('docs/plan_dag.md')} while <code>0/31</code> disk corpus "
            "<code>main</code> programs compile.</td></tr>"
        ),
        (
            "<tr>"
            '<td class="col-topic" data-label="Topic">Rain error handling</td>'
            '<td class="col-claim" data-label="Claim in rain.html">'
            'Characterizes Rain as limited to "untyped <code>Result(T, Int)</code> integer '
            'codes" (Sections 4 and 5).</td>'
            '<td class="col-status" data-label="Assessment">'
            '<span class="status-cell status-warn">Half-true</span></td>'
            '<td class="col-truth" data-label="Verified source-code reality">'
            "Inaccurate about the language, fair about the stdlib. Rain's compiler, "
            "<code>try</code>, and exhaustive <code>match</code> support generic "
            "<code>Result(T, E)</code> with data-carrying <code>enum</code>s "
            f"({rain_link('src/emit_rt.c#L206', 'src/emit_rt.c:206')}, "
            f"{rain_link('docs/REFERENCE.md', 'REFERENCE.md')}). Rain's builtins and "
            "<code>std/</code> modules do currently default to <code>Result(T, Int)</code>, "
            "which is a real ergonomic wart.</td></tr>"
        ),
        (
            "<tr>"
            '<td class="col-topic" data-label="Topic">Lean 4 theorem counts</td>'
            '<td class="col-claim" data-label="Claim in rain.html">'
            "Contrasts Rain's <code>34</code> Lean theorems against Zed's <code>70</code> Lean "
            "theorems.</td>"
            '<td class="col-status" data-label="Assessment">'
            '<span class="status-cell status-warn">Apples to oranges</span></td>'
            '<td class="col-truth" data-label="Verified source-code reality">'
            f"{rain_link('formal/RainCore.lean')} also contains <code>70</code> "
            "<code>theorem</code>/<code>lemma</code> declarations, of which <code>34</code> are "
            f"top-level theorems locked in {rain_link('formal/baseline.json')}. Zed's "
            f"{zed_link('verify/lean/ZedVerify.lean', 'ZedVerify.lean')} has <code>6</code> "
            "top-level <code>sound_*</code> theorems plus <code>64</code> helper lemmas (19 on "
            "basic <code>RatVal</code> arithmetic). Zed's proof-carrying replayer pattern is "
            "structurally stronger once wired, not 2x larger by theorem count.</td></tr>"
        ),
        (
            "<tr>"
            '<td class="col-topic" data-label="Topic">Code comments policy</td>'
            '<td class="col-claim" data-label="Claim in rain.html">'
            'Rejects Rain\'s "Zero Code Comments (<code>--forbid-comments</code>)" rule.</td>'
            '<td class="col-status" data-label="Assessment">'
            '<span class="status-cell status-warn">Compressed</span></td>'
            '<td class="col-truth" data-label="Verified source-code reality">'
            "Rain supports <code>//</code> line comments by default for external users "
            f"({rain_link('docs/REFERENCE.md', 'docs/REFERENCE.md:10')}). "
            "<code>--forbid-comments</code> is an opt-in compiler lint flag enforced on Rain's "
            "own repository.</td></tr>"
        ),
        (
            "<tr>"
            '<td class="col-topic" data-label="Topic">v0.7 fiber benchmark</td>'
            '<td class="col-claim" data-label="Claim in rain.html">'
            'States Rain\'s fibers were verified on "1,050 live TLS 1.3 connections" '
            "(Section 1.3).</td>"
            '<td class="col-status" data-label="Assessment">'
            '<span class="status-cell status-warn">Conflated</span></td>'
            '<td class="col-truth" data-label="Verified source-code reality">'
            "Benchmark 5 in "
            f"{rain_link('docs/research/15-v07-pressure-test.md', '15-v07-pressure-test.md')} "
            "ran <code>1,050</code> concurrent loopback TCP connections (2,947 conn/s, 6.7 MiB "
            "peak RSS, 5 OS threads). TLS 1.3 HTTPS exchange, certificate validation, and signal "
            f"drain were verified separately in {rain_link('tests/pr7_tls.py')}.</td></tr>"
        ),
        (
            "<tr>"
            '<td class="col-topic" data-label="Topic">BoC <code>Cown</code> races</td>'
            '<td class="col-claim" data-label="Claim in rain.html">'
            'States Rain\'s "<code>Cown</code>s allow scheduling-dependent races" '
            "(Section 4).</td>"
            '<td class="col-status" data-label="Assessment">'
            '<span class="status-cell status-warn">Imprecise</span></td>'
            '<td class="col-truth" data-label="Verified source-code reality">'
            "<code>Cown</code>s are data-race-free and deadlock-free by construction (canonical "
            "ascending lock order plus static ABBA checks). Under live OS threads, concurrent "
            "acquisition order is scheduling-dependent, as in any concurrent shared-state runtime "
            "outside deterministic <code>rain sim</code>.</td></tr>"
        ),
        (
            "<tr>"
            '<td class="col-topic" data-label="Topic">Section 2 gaps in Zed</td>'
            '<td class="col-claim" data-label="Claim in rain.html">'
            "Flags per-op NaN canonicalization, missing <code>.init_array</code> FFI audit, "
            "unwired VOPR/shrinking, and missing <code>KernelCheck</code>/TLA+ gates.</td>"
            '<td class="col-status" data-label="Assessment">'
            '<span class="status-cell status-ok">Verified</span></td>'
            '<td class="col-truth" data-label="Verified source-code reality">'
            "Every single gap cited in Section 2 checks out cleanly in Zed's actual code "
            "(<code>ssa_prim.rs:427-465</code>, <code>ffi_call/seal.rs</code>, "
            "<code>port_mock/fault.rs</code>, <code>verify/lean/ZedVerify.lean</code>, and "
            "<code>zed-rt</code>'s <code>314</code> <code>unsafe {</code> blocks).</td></tr>"
        ),
    ]
    return (
        '<div class="table-wrap"><table class="fact-table"><thead><tr>'
        '<th class="col-topic">Topic</th>'
        '<th class="col-claim">Claim in rain.html</th>'
        '<th class="col-status">Assessment</th>'
        '<th class="col-truth">Verified source-code reality</th>'
        "</tr></thead><tbody>"
        + "".join(rows)
        + "</tbody></table></div>"
    )


def render_zed_body() -> str:
    return (
        '<header class="doc-header">'
        "<h1>Rain v0.7 and Zed: A Source-Verified Response</h1>"
        '<p class="deck">A direct code, test, and formal-proof audit of Zed '
        "(<code>b5bc26f</code>) and a factual response to Zed's comparative review of Rain "
        "(<code>ab0fd7c</code>), separating shipped end-to-end compilers from architectural "
        "blueprints.</p>"
        '<div class="meta-band">'
        '<div class="meta-item"><span class="meta-label">Rain audited commit</span>'
        '<span class="meta-value"><a href="https://github.com/robertguss/rain/commit/ab0fd7c">'
        "robertguss/rain @ ab0fd7c</a> (v0.7, 76,812 LOC tracked)</span></div>"
        '<div class="meta-item"><span class="meta-label">Zed audited commit</span>'
        '<span class="meta-value"><a href="https://github.com/zedlanguage/zed/commit/b5bc26f">'
        "zedlanguage/zed @ b5bc26f</a> (1.71M Rust + 211K .zed)</span></div>"
        '<div class="meta-item"><span class="meta-label">Review examined</span>'
        '<span class="meta-value"><a href="https://zedlanguage.github.io/rain.html">'
        "zedlanguage.github.io/rain.html</a></span></div>"
        '<div class="meta-item"><span class="meta-label">Verification method</span>'
        '<span class="meta-value">Read-only inspection of both source trees, test harnesses, '
        "plans, and Lean 4 files</span></div>"
        "</div></header>"
        '<section id="summary">'
        "<h2>Executive summary</h2>"
        '<div class="summary-split"><div>'
        "<p>Rain and Zed are solving fundamentally different problems. Rain is an imperative, "
        "zero-dependency native systems language aimed at proxies, WAL databases, Raft nodes, "
        "OS fibers, and deterministic fault-injected networking. Zed is a pure functional, "
        "acyclic dataflow language aimed at data transformation, queries, scientific computing, "
        "and verified pipelines.</p>"
        '<p>The comparative review posted at <a href="https://zedlanguage.github.io/rain.html">'
        "zedlanguage.github.io/rain.html</a> is unusually well-researched. Unlike superficial "
        "README comparisons, its author audited Rain's C17 compiler, Lean proofs, TLA+ models, "
        "and pressure tests, ran VOPR live, and gave Rain specific, line-cited credit for eight "
        "concrete mechanisms worth adopting in Zed.</p>"
        '<p>Its central blind spot sits in Section 4 ("What Zed Already Does Better"), which '
        "grades Rain's shipped, end-to-end executed code against Zed's normative specification "
        "and unwired library crates. Looking directly at Zed's own repository reveals a project "
        "with serious PL theory and genuine engineering integrity, paired with a massive "
        "scope-before-spine backlog.</p>"
        "</div>"
        '<aside class="verdict-note" aria-label="Bottom-line assessment">'
        "<h3>The bottom line in one paragraph</h3>"
        "<p>Zed has bold, cohesive compiler theory and deserves real respect for publicly "
        "reopening 52 of 76 macro goals after its own truthfulness audit. At the same time, Zed "
        "has accumulated 1.71 million lines of Rust and 211,000 lines of Zed source while 0 of "
        "its 31 disk corpus <code>main</code> programs currently compile. Rain ships working "
        "end-to-end systems workloads in 30,400 lines of C17, while still carrying real gaps of "
        "its own in typed standard-library errors, proof-carrying compiler certificates, and "
        "Stage-1 parity.</p></aside></div>"
        + render_zed_charts()
        + "</section>"
        '<section id="zed-audit">'
        "<h2>What Zed gets right and where the real risk sits</h2>"
        "<p>Judging Zed fairly means holding two truths at once: the underlying language theory "
        "and verification ambition are genuinely impressive, and the codebase currently pays a "
        "steep price for building wide before locking down its vertical compiler spine.</p>"
        '<div class="two-col">'
        '<div class="editorial-block"><h3>Where Zed genuinely impresses</h3><ul>'
        "<li><strong>One cohesive founding premise:</strong> Removing reads of mutable places "
        "turns every program into an acyclic value-dependency DAG over seven core generators "
        "(<code>fam</code>, <code>reindex</code>, <code>discard</code>, <code>fold</code>, "
        "<code>fix</code>, <code>gen</code>, <code>port</code>). If wired end-to-end, that "
        "single decision unifies auto-parallelism, Perceus exact reference counting with "
        "in-place reuse, partial-evaluation staging (<code>mix</code>), DBSP incrementality, "
        "and deterministic reductions.</li>"
        "<li><strong>Serious verification and compiler discipline:</strong> Zed's workspace "
        "pairs a 4-way differential oracle (<code>zed-kernel</code>, pre-PE JIT, post-PE JIT, "
        "and stripped Cranelift AOT ELF) with a sealed certificate checker "
        f"(<code>zed-verify</code>) backed by {zed_link('verify/lean/ZedVerify.lean')} under "
        "<code>lean --trust=0</code>, polynomial-time relational domains with deterministic "
        "structural refusal instead of SMT timeouts, and hardware PMU <code>1x -> 8x</code> "
        "scaling tests in <code>zed-benchkit</code>.</li>"
        "<li><strong>Rare intellectual honesty:</strong> Rather than leaving stale completion "
        "badges in place, Zed's author executed a 5-report Deep Truthfulness Audit across all "
        "76 macro goals and 368 pre-audit sub-tasks, publicly reopening 52 macro goals in "
        f"{zed_link('docs/plan_dag.md')} with concrete <code>file:line</code> gap "
        "citations.</li></ul></div>"
        '<div class="editorial-block"><h3>The structural risk: breadth before spine</h3><ul>'
        "<li><strong>1.71M lines of Rust before the 31-program corpus compiles:</strong> Across "
        "22 crates, Zed contains <code>869,472</code> non-test Rust LOC and "
        "<code>842,179</code> test Rust LOC plus <code>210,951</code> LOC of <code>.zed</code> "
        "files (<code>118,574</code> LOC across 388 files in <code>zed/selfhost/</code>). Yet "
        "<code>EXPECTED_CORPUS_UNIT_CONTRACTS</code> in "
        f"{zed_link('crates/zed-driver/tests/corpus_all_31.rs', 'corpus_all_31.rs:105-145')} "
        "explicitly expects <code>37/39</code> disk corpus units to fail "
        "<code>compile_source</code> (only <code>07-json-parser/json</code> and "
        "<code>30-client-server/api</code> compile cleanly; <code>0/31</code> <code>main</code> "
        "programs compile).</li>"
        f"<li><strong>Documentation and pipeline drift across layers:</strong> "
        f"{zed_link('README.md')} still reports <code>R0-R4 Complete, R5 Active</code> while "
        "<code>plan_dag.md</code> shows only <code>R0</code> (8/8) and <code>R1</code> (4/15) "
        f"as <code>Done:</code>. "
        f"{zed_link('crates/zed-driver/src/pipeline.rs', 'pipeline.rs:132')} currently disables "
        "the prelude under the new <code>DotAssign</code> mode, and "
        f"{zed_link('docs/post_bootstrap_parity_ledger.md', 'post_bootstrap_parity_ledger.md')} "
        "still carries an older <code>unported_rust_gap = 0</code> sign-off that "
        "<code>plan_dag.md</code> (<code>R9-03</code>) reopened because earlier bootstrap "
        "verification was simulated.</li>"
        f"<li><strong>Steep surface syntax budget:</strong> "
        f"{zed_link('design/ZED_AUTHORING_PROMPT.md', 'ZED_AUTHORING_PROMPT.md')} requires "
        "authors and LLMs to juggle a 4-form block taxonomy (<code>Form 0</code> through "
        "<code>Form 3</code>), dot-exposed <code>.x = e</code> vs. private <code>x = e</code>, "
        "strict symmetry between <code>if cond then e1 else e2</code> and "
        "<code>if cond { ... } else { ... }</code>, <code>E_BRANCH_EXPOSED_MISMATCH</code>, and "
        "<code>x'</code> loop carry-forward rules. Migrating syntax across 1.9M combined LOC "
        "before the CLI spine runs real programs multiplies maintenance friction.</li>"
        "</ul></div></div></section>"
        '<section id="review-audit">'
        "<h2>Audit of Zed's comparative review</h2>"
        '<p>The comparative report at <a href="https://zedlanguage.github.io/rain.html">'
        "zedlanguage.github.io/rain.html</a> got a great deal right. It accurately verified "
        "Rain's repo size (<code>76,812</code> LOC), fairly highlighted real Rain v0.7 "
        f"limitations (hard compile-time caps in {rain_link('src/rainc.h')}, <code>clang</code> "
        f"as sole backend, {rain_link('stage1/rainc1.rain')} frozen at the v0.2 sequential "
        "subset, abstract Lean models rather than compiler-emitted certificates, AArch64 switch "
        "assembled-only, blocking <code>getaddrinfo</code>, and 7-byte <code>Int</code> "
        "chunking in the OpenSSL shim), and made principled rejections in Section 5 for "
        "features that contradict Zed's pure-dataflow model.</p>"
        "<p>Its Section 2 adoption list also checks out directly against Zed's source: "
        f"{zed_link('crates/zed-codegen/src/ssa_prim.rs', 'ssa_prim.rs:427-465')} really does "
        "emit NaN canonicalization on every unboxed <code>fadd</code>, <code>fsub</code>, "
        "<code>fmul</code>, and <code>fdiv</code>; "
        f"{zed_link('crates/zed-codegen/src/ffi_call/seal.rs', 'ffi_call/seal.rs')} audits "
        "symbol binding without checking <code>.init_array</code> or "
        "<code>__mod_init_func</code>; and <code>crates/zed-rt/src/</code> contains "
        "<code>314</code> <code>unsafe {</code> blocks (<code>585</code> non-comment "
        "<code>unsafe</code> lines) with zero TLA+ models and no tamper-locked Lean "
        "baseline.</p>"
        "<p>Where the review breaks down is its Section 4 scorecard and a handful of compressed "
        "factual claims about Rain and Lean verification. Each claim below is checked directly "
        "against source code.</p>"
        + render_zed_table()
        + "</section>"
        '<section id="rain-takeaways">'
        "<h2>What Rain should adopt from Zed</h2>"
        "<p>A good outside critique is valuable precisely where it stings. Setting aside the "
        "spec-vs-shipped asymmetry in Section 4, Zed's architecture and your friend's audit "
        "spotlight six concrete improvements that fit Rain's minimalist systems charter.</p>"
        '<div class="takeaways-grid">'
        '<article class="takeaway"><h3>Typed Free error enums in std/</h3>'
        "<p>Rain already supports generic <code>Result(T, E)</code> and exhaustive enums. "
        "Replacing raw <code>Result(T, Int)</code> error codes across "
        "<code>std/{http,json,url,base64,crypto}</code> and I/O builtins with compact "
        "<code>Free</code> enums (<code>IoError</code>, <code>ParseError</code>, "
        "<code>NetError</code>) eliminates magic integers at zero runtime cost.</p></article>"
        '<article class="takeaway"><h3>Proof certificates from rainc</h3>'
        "<p>Zed's sharpest formal-methods advantage is checking per-compilation certificates "
        "with a Lean-proved kernel rather than proving standalone models alone. Having "
        "<code>rainc</code> optionally emit checkable interval and LUF bounds certificates "
        "closes Rain's model-vs-compiler verification gap without bloating the C17 core.</p>"
        "</article>"
        '<article class="takeaway"><h3>Dynamic compiler tables and scaling gates</h3>'
        f"<p>Fixed limits in {rain_link('src/rainc.h')} (<code>RAIN_ENV_COUNT_MAX=128</code>, "
        "<code>RAIN_MONO_COUNT_MAX=256</code>, <code>RAIN_MATCH_ARM_MAX=64</code>) are fine "
        "today but will pinch as real projects and Stage-1 grow. Arena-backed dynamic tables "
        "paired with lightweight <code>1x -> 8x</code> compile-time scaling checks (inspired by "
        "<code>zed-benchkit</code>) prevent silent quadratic blowups.</p></article>"
        '<article class="takeaway"><h3>Unfreeze Stage-1 self-hosting</h3>'
        "<p>The review's warning in Section 3 not to let self-hosting freeze behind Stage-0 "
        f"hits the mark. {rain_link('stage1/rainc1.rain')} still compiles only the v0.2 "
        "sequential subset; bringing Stage-1 forward before v0.8 adds more features prevents "
        "permanent divergence.</p></article>"
        '<article class="takeaway"><h3>Save MXCSR/FPCR across FFI</h3>'
        "<p>Rain already audits binary FFI archives for static constructors. Adding a tiny "
        "MXCSR/FPCR save-and-restore guard around <code>extern fn</code> calls ensures a linked "
        "C library cannot mutate floating-point rounding or FTZ/DAZ flags and silently violate "
        "Rain's deterministic IEEE-754 contract.</p></article>"
        '<article class="takeaway"><h3>Automatically verified repair hints</h3>'
        "<p>Rain's single-string <code>fix_hint</code> diagnostics already help agents "
        "converge. Adopting Zed's <code>RepairSafety</code> discipline, where CI asserts that "
        "applying the suggested diagnostic fix actually resolves the error on negative test "
        "cases, strengthens agent ergonomics with minimal code.</p></article>"
        "</div></section>"
        '<section id="sources"><h2>Primary source links</h2><div class="sources-grid">'
        '<div class="source-col"><h3>Rain (ab0fd7c, v0.7)</h3><ul>'
        f"<li>{rain_link('docs/CHARTER.md')}</li>"
        f"<li>{rain_link('docs/REFERENCE.md')}</li>"
        f"<li>{rain_link('docs/research/15-v07-pressure-test.md')}</li>"
        f"<li>{rain_link('src/rainc.h')} and {rain_link('src/emit_rt.c')}</li>"
        f"<li>{rain_link('formal/RainCore.lean')} and "
        f"{rain_link('formal/baseline.json', 'baseline.json')}</li></ul></div>"
        '<div class="source-col"><h3>Zed (b5bc26f)</h3><ul>'
        f"<li>{zed_link('docs/plan_dag.md')} (post-audit baseline)</li>"
        f"<li>{zed_link('crates/zed-driver/tests/corpus_all_31.rs')}</li>"
        f"<li>{zed_link('crates/zed-driver/src/pipeline.rs')}</li>"
        f"<li>{zed_link('crates/zed-codegen/src/ssa_prim.rs')} and "
        f"{zed_link('crates/zed-codegen/src/ffi_call/seal.rs', 'seal.rs')}</li>"
        f"<li>{zed_link('verify/lean/ZedVerify.lean')}</li></ul></div>"
        '<div class="source-col"><h3>Comparative report</h3><ul>'
        '<li><a href="https://zedlanguage.github.io/rain.html">'
        "zedlanguage.github.io/rain.html</a></li>"
        f"<li>{zed_link('design/ZED_AUTHORING_PROMPT.md')}</li>"
        f"<li>{zed_link('docs/post_bootstrap_parity_ledger.md')}</li>"
        "</ul></div></div></section>"
    )
