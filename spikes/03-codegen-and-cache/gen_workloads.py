import pathlib
from typing import List, Tuple
from rain_cache import ModuleUnit


NUM_WORKERS = 18
FUNCS_PER_MOD = 12


def c_core_header() -> str:
    return """#ifndef CORE_H
#define CORE_H
#include <stdint.h>
#include <stddef.h>

typedef struct {
    uint64_t a;
    uint64_t b;
    uint64_t c;
    uint64_t d;
} State4;

uint64_t core_mix(uint64_t x, uint64_t salt);
uint64_t core_parse_line(const uint8_t *buf, size_t len, uint64_t seed);
uint64_t core_dag_walk(uint64_t seed, uint32_t steps);
State4 core_kv_step(State4 st, uint64_t key, uint64_t val);

#endif
"""


def c_core_source(tweak: int = 0) -> str:
    return f"""#include "core.h"

uint64_t core_mix(uint64_t x, uint64_t salt) {{
    uint64_t v = x ^ salt ^ 0x9e3779b97f4a7c15ULL ^ (uint64_t){tweak}ULL;
    v ^= v >> 30;
    v *= 0xbf58476d1ce4e5b9ULL;
    v ^= v >> 27;
    v *= 0x94d049bb133111ebULL;
    v ^= v >> 31;
    return v;
}}

uint64_t core_parse_line(const uint8_t *buf, size_t len, uint64_t seed) {{
    uint64_t h = seed ^ 0xcbf29ce484222325ULL;
    uint64_t tokens = 0;
    for (size_t i = 0; i < len; i++) {{
        uint8_t c = buf[i];
        if (c == ' ' || c == ':' || c == '\\r' || c == '\\n') {{
            tokens += 1;
            h = (h ^ tokens) * 0x100000001b3ULL;
        }} else {{
            h = (h ^ (uint64_t)c) * 0x100000001b3ULL;
        }}
    }}
    return h ^ (tokens << 32);
}}

uint64_t core_dag_walk(uint64_t seed, uint32_t steps) {{
    uint32_t arena[64];
    for (uint32_t i = 0; i < 64; i++) {{
        arena[i] = (uint32_t)((i * 17U + (uint32_t)seed + 3U) & 63U);
    }}
    uint32_t cur = (uint32_t)(seed & 63U);
    uint64_t acc = seed;
    for (uint32_t s = 0; s < steps; s++) {{
        uint32_t nxt = arena[cur];
        acc = core_mix(acc, ((uint64_t)cur << 8) | (uint64_t)nxt);
        arena[cur] = (nxt + 5U) & 63U;
        cur = nxt;
    }}
    return acc;
}}

State4 core_kv_step(State4 st, uint64_t key, uint64_t val) {{
    uint64_t h = core_mix(key, val);
    st.a ^= h;
    st.b = core_mix(st.b + st.a, key);
    st.c ^= (st.b >> 3) + val;
    st.d = core_mix(st.d ^ st.c, h);
    return st;
}}
"""


def c_worker_header(idx: int) -> str:
    return f"""#ifndef MOD_{idx:02d}_H
#define MOD_{idx:02d}_H
#include <stdint.h>

uint64_t mod_{idx:02d}_run(uint64_t seed, uint32_t rounds);

#endif
"""


def c_worker_source(idx: int, tweak: int = 0) -> str:
    lines = [f'#include "mod_{idx:02d}.h"', '#include "core.h"', ""]
    for f in range(FUNCS_PER_MOD):
        salt = (idx + 1) * 1315423911 + (f + 1) * 2654435761 + tweak
        lines.append(f"static uint64_t helper_{idx:02d}_{f:02d}(uint64_t x, uint32_t n) {{")
        lines.append("    State4 st = {x, x ^ 0x1111ULL, x + 7ULL, x ^ 0x5555ULL};")
        lines.append('    static const uint8_t req[] = "GET /api/v1/items/42 HTTP/1.1\\r\\nHost: rain.dev\\r\\n\\r\\n";')
        lines.append("    for (uint32_t i = 0; i < n; i++) {")
        lines.append(f"        uint64_t p = core_parse_line(req, sizeof(req) - 1, st.a ^ {salt}ULL);")
        lines.append("        st = core_kv_step(st, p + i, st.d ^ (uint64_t)i);")
        lines.append("    }")
        lines.append("    return core_dag_walk(st.a ^ st.b ^ st.c ^ st.d, 16);")
        lines.append("}")
        lines.append("")
    lines.append(f"uint64_t mod_{idx:02d}_run(uint64_t seed, uint32_t rounds) {{")
    lines.append("    uint64_t acc = seed;")
    for f in range(FUNCS_PER_MOD):
        lines.append(f"    acc ^= helper_{idx:02d}_{f:02d}(acc + {f}ULL, rounds);")
    lines.append("    return acc;")
    lines.append("}")
    return "\n".join(lines) + "\n"


def c_main_source(rounds: int = 4000) -> str:
    lines = ["#include <stdio.h>", "#include <stdint.h>", '#include "core.h"']
    for i in range(NUM_WORKERS):
        lines.append(f'#include "mod_{i:02d}.h"')
    lines.append("")
    lines.append("int main(void) {")
    lines.append("    uint64_t acc = 0x123456789abcdef0ULL;")
    for i in range(NUM_WORKERS):
        lines.append(f"    acc = core_mix(acc, mod_{i:02d}_run(acc + {i}ULL, {rounds}U));")
    lines.append('    printf("%016llx\\n", (unsigned long long)acc);')
    lines.append("    return 0;")
    lines.append("}")
    return "\n".join(lines) + "\n"


def generate_c_workspace(root: pathlib.Path, rounds: int = 4000, core_tweak: int = 0, leaf_tweak: int = 0) -> List[ModuleUnit]:
    root.mkdir(parents=True, exist_ok=True)
    modules: List[ModuleUnit] = []
    ch = root / "core.h"
    cc = root / "core.c"
    ch.write_text(c_core_header())
    cc.write_text(c_core_source(tweak=core_tweak))
    modules.append(ModuleUnit(name="core", header_path=ch, source_path=cc, deps=()))

    for i in range(NUM_WORKERS):
        wh = root / f"mod_{i:02d}.h"
        wc = root / f"mod_{i:02d}.c"
        wh.write_text(c_worker_header(i))
        wc.write_text(c_worker_source(i, tweak=(leaf_tweak if i == NUM_WORKERS - 1 else 0)))
        modules.append(ModuleUnit(name=f"mod_{i:02d}", header_path=wh, source_path=wc, deps=("core",)))

    mh = root / "main.h"
    mc = root / "main.c"
    mh.write_text("#ifndef MAIN_H\n#define MAIN_H\n#endif\n")
    mc.write_text(c_main_source(rounds=rounds))
    all_deps = ("core",) + tuple(f"mod_{i:02d}" for i in range(NUM_WORKERS))
    modules.append(ModuleUnit(name="main", header_path=mh, source_path=mc, deps=all_deps))
    return modules


def rust_core_source(tweak: int = 0) -> str:
    return f"""#[derive(Copy, Clone)]
pub struct State4 {{
    pub a: u64,
    pub b: u64,
    pub c: u64,
    pub d: u64,
}}

pub fn core_mix(x: u64, salt: u64) -> u64 {{
    let mut v = x ^ salt ^ 0x9e3779b97f4a7c15u64 ^ {tweak}u64;
    v ^= v >> 30;
    v = v.wrapping_mul(0xbf58476d1ce4e5b9u64);
    v ^= v >> 27;
    v = v.wrapping_mul(0x94d049bb133111ebu64);
    v ^= v >> 31;
    v
}}

pub fn core_parse_line(buf: &[u8], seed: u64) -> u64 {{
    let mut h = seed ^ 0xcbf29ce484222325u64;
    let mut tokens: u64 = 0;
    for &c in buf {{
        if c == b' ' || c == b':' || c == b'\\r' || c == b'\\n' {{
            tokens = tokens.wrapping_add(1);
            h = (h ^ tokens).wrapping_mul(0x100000001b3u64);
        }} else {{
            h = (h ^ (c as u64)).wrapping_mul(0x100000001b3u64);
        }}
    }}
    h ^ (tokens << 32)
}}

pub fn core_dag_walk(seed: u64, steps: u32) -> u64 {{
    let mut arena = [0u32; 64];
    let mut i: u32 = 0;
    while i < 64 {{
        arena[i as usize] = (i.wrapping_mul(17).wrapping_add(seed as u32).wrapping_add(3)) & 63;
        i += 1;
    }}
    let mut cur = (seed as u32) & 63;
    let mut acc = seed;
    let mut s: u32 = 0;
    while s < steps {{
        let nxt = arena[cur as usize];
        acc = core_mix(acc, ((cur as u64) << 8) | (nxt as u64));
        arena[cur as usize] = nxt.wrapping_add(5) & 63;
        cur = nxt;
        s += 1;
    }}
    acc
}}

pub fn core_kv_step(mut st: State4, key: u64, val: u64) -> State4 {{
    let h = core_mix(key, val);
    st.a ^= h;
    st.b = core_mix(st.b.wrapping_add(st.a), key);
    st.c ^= (st.b >> 3).wrapping_add(val);
    st.d = core_mix(st.d ^ st.c, h);
    st
}}
"""


def rust_worker_source(idx: int, tweak: int = 0) -> str:
    lines = ["use crate::core::{State4, core_dag_walk, core_kv_step, core_parse_line};", ""]
    for f in range(FUNCS_PER_MOD):
        salt = (idx + 1) * 1315423911 + (f + 1) * 2654435761 + tweak
        lines.append(f"fn helper_{idx:02d}_{f:02d}(x: u64, n: u32) -> u64 {{")
        lines.append("    let mut st = State4 { a: x, b: x ^ 0x1111u64, c: x.wrapping_add(7), d: x ^ 0x5555u64 };")
        lines.append('    let req = b"GET /api/v1/items/42 HTTP/1.1\\r\\nHost: rain.dev\\r\\n\\r\\n";')
        lines.append("    let mut i: u32 = 0;")
        lines.append("    while i < n {")
        lines.append(f"        let p = core_parse_line(req, st.a ^ {salt}u64);")
        lines.append("        st = core_kv_step(st, p.wrapping_add(i as u64), st.d ^ (i as u64));")
        lines.append("        i += 1;")
        lines.append("    }")
        lines.append("    core_dag_walk(st.a ^ st.b ^ st.c ^ st.d, 16)")
        lines.append("}")
        lines.append("")
    lines.append(f"pub fn mod_{idx:02d}_run(seed: u64, rounds: u32) -> u64 {{")
    lines.append("    let mut acc = seed;")
    for f in range(FUNCS_PER_MOD):
        lines.append(f"    acc ^= helper_{idx:02d}_{f:02d}(acc.wrapping_add({f}u64), rounds);")
    lines.append("    acc")
    lines.append("}")
    return "\n".join(lines) + "\n"


def generate_rust_workspace(root: pathlib.Path, rounds: int = 4000, core_tweak: int = 0, leaf_tweak: int = 0) -> None:
    src = root / "src"
    src.mkdir(parents=True, exist_ok=True)
    (root / "Cargo.toml").write_text(
        '[package]\nname = "rain_bench_rs"\nversion = "0.1.0"\nedition = "2024"\n'
    )
    (src / "core.rs").write_text(rust_core_source(tweak=core_tweak))
    for i in range(NUM_WORKERS):
        (src / f"mod_{i:02d}.rs").write_text(
            rust_worker_source(i, tweak=(leaf_tweak if i == NUM_WORKERS - 1 else 0))
        )
    main_lines = ["mod core;"] + [f"mod mod_{i:02d};" for i in range(NUM_WORKERS)] + [
        "",
        "fn main() {",
        "    let mut acc: u64 = 0x123456789abcdef0u64;",
    ]
    for i in range(NUM_WORKERS):
        main_lines.append(f"    acc = core::core_mix(acc, mod_{i:02d}::mod_{i:02d}_run(acc.wrapping_add({i}u64), {rounds}));")
    main_lines.append('    println!("{:016x}", acc);')
    main_lines.append("}")
    (src / "main.rs").write_text("\n".join(main_lines) + "\n")


def zig_core_source(tweak: int = 0) -> str:
    return f"""pub const State4 = struct {{
    a: u64,
    b: u64,
    c: u64,
    d: u64,
}};

pub fn core_mix(x: u64, salt: u64) u64 {{
    var v: u64 = x ^ salt ^ 0x9e3779b97f4a7c15 ^ @as(u64, {tweak});
    v ^= v >> 30;
    v *%= 0xbf58476d1ce4e5b9;
    v ^= v >> 27;
    v *%= 0x94d049bb133111eb;
    v ^= v >> 31;
    return v;
}}

pub fn core_parse_line(buf: []const u8, seed: u64) u64 {{
    var h: u64 = seed ^ 0xcbf29ce484222325;
    var tokens: u64 = 0;
    for (buf) |c| {{
        if (c == ' ' or c == ':' or c == '\\r' or c == '\\n') {{
            tokens +%= 1;
            h = (h ^ tokens) *% 0x100000001b3;
        }} else {{
            h = (h ^ @as(u64, c)) *% 0x100000001b3;
        }}
    }}
    return h ^ (tokens << 32);
}}

pub fn core_dag_walk(seed: u64, steps: u32) u64 {{
    var arena: [64]u32 = undefined;
    var i: u32 = 0;
    while (i < 64) : (i += 1) {{
        arena[i] = (i *% 17 +% @as(u32, @truncate(seed)) +% 3) & 63;
    }}
    var cur: u32 = @as(u32, @truncate(seed)) & 63;
    var acc: u64 = seed;
    var s: u32 = 0;
    while (s < steps) : (s += 1) {{
        const nxt = arena[cur];
        acc = core_mix(acc, (@as(u64, cur) << 8) | @as(u64, nxt));
        arena[cur] = (nxt +% 5) & 63;
        cur = nxt;
    }}
    return acc;
}}

pub fn core_kv_step(st_in: State4, key: u64, val: u64) State4 {{
    var st = st_in;
    const h = core_mix(key, val);
    st.a ^= h;
    st.b = core_mix(st.b +% st.a, key);
    st.c ^= (st.b >> 3) +% val;
    st.d = core_mix(st.d ^ st.c, h);
    return st;
}}
"""


def zig_worker_source(idx: int, tweak: int = 0) -> str:
    lines = ['const core = @import("core.zig");', ""]
    for f in range(FUNCS_PER_MOD):
        salt = (idx + 1) * 1315423911 + (f + 1) * 2654435761 + tweak
        lines.append(f"fn helper_{idx:02d}_{f:02d}(x: u64, n: u32) u64 {{")
        lines.append("    var st = core.State4{ .a = x, .b = x ^ 0x1111, .c = x +% 7, .d = x ^ 0x5555 };")
        lines.append('    const req = "GET /api/v1/items/42 HTTP/1.1\\r\\nHost: rain.dev\\r\\n\\r\\n";')
        lines.append("    var i: u32 = 0;")
        lines.append("    while (i < n) : (i += 1) {")
        lines.append(f"        const p = core.core_parse_line(req, st.a ^ {salt});")
        lines.append("        st = core.core_kv_step(st, p +% @as(u64, i), st.d ^ @as(u64, i));")
        lines.append("    }")
        lines.append("    return core.core_dag_walk(st.a ^ st.b ^ st.c ^ st.d, 16);")
        lines.append("}")
        lines.append("")
    lines.append(f"pub fn mod_{idx:02d}_run(seed: u64, rounds: u32) u64 {{")
    lines.append("    var acc: u64 = seed;")
    for f in range(FUNCS_PER_MOD):
        lines.append(f"    acc ^= helper_{idx:02d}_{f:02d}(acc +% {f}, rounds);")
    lines.append("    return acc;")
    lines.append("}")
    return "\n".join(lines) + "\n"


def generate_zig_workspace(root: pathlib.Path, rounds: int = 4000, core_tweak: int = 0, leaf_tweak: int = 0) -> pathlib.Path:
    root.mkdir(parents=True, exist_ok=True)
    (root / "core.zig").write_text(zig_core_source(tweak=core_tweak))
    for i in range(NUM_WORKERS):
        (root / f"mod_{i:02d}.zig").write_text(
            zig_worker_source(i, tweak=(leaf_tweak if i == NUM_WORKERS - 1 else 0))
        )
    lines = ['const std = @import("std");', 'const core = @import("core.zig");']
    for i in range(NUM_WORKERS):
        lines.append(f'const mod_{i:02d} = @import("mod_{i:02d}.zig");')
    lines.append("")
    lines.append("pub fn main() void {")
    lines.append("    var acc: u64 = 0x123456789abcdef0;")
    for i in range(NUM_WORKERS):
        lines.append(f"    acc = core.core_mix(acc, mod_{i:02d}.mod_{i:02d}_run(acc +% {i}, {rounds}));")
    lines.append('    std.debug.print("{x:0>16}\\n", .{acc});')
    lines.append("}")
    main_path = root / "main.zig"
    main_path.write_text("\n".join(lines) + "\n")
    return main_path
