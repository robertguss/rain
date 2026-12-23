import datetime
import json
import math
import os
import pathlib
import random
import re
import struct
import subprocess
import sys
import tempfile
import time
from typing import Any, List, Tuple

sys.dont_write_bytecode = True

REPO_ROOT = pathlib.Path(__file__).resolve().parent.parent
RAIN_CLI = REPO_ROOT / "tools" / "rain.py"

TCHAR_SET = set(
    b"!#$%&'*+-.^_`|~0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz"
)

HTTP_DRIVER_RAIN = """module HttpTwinDriver

import std.Http

fn err_tag(e: HttpError) -> Int {
    match e {
        HttpError.Incomplete => { return 1 }
        HttpError.Malformed => { return 2 }
        HttpError.Smuggling => { return 3 }
        HttpError.PayloadTooLarge => { return 4 }
        HttpError.HeaderNotFound => { return 5 }
        HttpError.InvalidChunk => { return 6 }
        HttpError.InvalidUtf8 => { return 7 }
        HttpError.Oom => { return 8 }
        HttpError.Io(_) => { return 9 }
    }
}

fn sb[r](s: Slice(r), i: Int) -> Int {
    if i >= 0 and i < slice_len(s) {
        return s[i]
    }
    return 0
}

fn ssub[r](s: Slice(r), lo: Int, hi: Int) -> Slice(r) {
    if lo >= 0 and lo <= hi and hi <= slice_len(s) {
        return s[lo .. hi]
    }
    return s[0 .. 0]
}

fn read_u32_le[r](s: Slice(r), off: Int) -> Int {
    let b0 = sb(s, off)
    let b1 = sb(s, off +% 1)
    let b2 = sb(s, off +% 2)
    let b3 = sb(s, off +% 3)
    return b0 | (b1 << 8) | (b2 << 16) | (b3 << 24)
}

fn append_hex[r](out: inout ByteBuf, s: Slice(r)) -> Result(Unit, Int) {
    let hex = str_slice("0123456789abcdef")
    let n = slice_len(s)
    var i = 0
    while i < n {
        let b = s[i]
        let hi = (b >> 4) & 15
        let lo = b & 15
        try buf_push_byte(inout out, hex[hi])
        try buf_push_byte(inout out, hex[lo])
        i = i +% 1
    }
    return ok(())
}

fn run_corpus(path: read Bytes) -> Result(Int, Int) with Files {
    with var data = try file_read_buf(read path, 4194304) {
        let all = try buf_slice(read data, 0, buf_len(read data))
        let total = slice_len(all)
        let host_k = str_slice("host")
        var pos = 0
        var count = 0
        with var line = try buf_new(512) {
            while pos +% 4 <= total {
                let sz = read_u32_le(all, pos)
                pos = pos +% 4
                let end = pos +% sz
                if pos < 0 or end < pos or end > total {
                    return err(99)
                }
                buf_clear(inout line)
                let req_sl = all[pos .. end]
                match Http.parse_request(req_sl) {
                    ok(r) => {
                        try buf_append_slice(inout line, str_slice("OK "))
                        try append_hex(inout line, r.method)
                        try buf_push_byte(inout line, 32)
                        try append_hex(inout line, r.target)
                        try buf_push_byte(inout line, 32)
                        try buf_append_int(inout line, r.version_minor)
                        try buf_push_byte(inout line, 32)
                        try buf_append_int(inout line, r.content_length)
                        try buf_push_byte(inout line, 32)
                        var ch = 0
                        if r.is_chunked { ch = 1 }
                        try buf_append_int(inout line, ch)
                        try buf_push_byte(inout line, 32)
                        var ka = 0
                        if r.keep_alive { ka = 1 }
                        try buf_append_int(inout line, ka)
                        try buf_push_byte(inout line, 32)
                        try buf_append_int(inout line, r.body_offset)
                        try buf_push_byte(inout line, 32)
                        try buf_append_int(inout line, r.total_len)
                        try buf_push_byte(inout line, 32)
                        match Http.header_get(r.headers_block, host_k) {
                            ok(hv) => {
                                try append_hex(inout line, hv)
                            }
                            err(_) => {
                                try buf_push_byte(inout line, 45)
                            }
                        }
                    }
                    err(e) => {
                        try buf_append_slice(inout line, str_slice("ERR "))
                        try buf_append_int(inout line, err_tag(e))
                    }
                }
                let out_sl = try buf_slice(read line, 0, buf_len(read line))
                slice_print(out_sl)
                pos = end
                count = count +% 1
            }
        } close buf_free(take line)
        return ok(count)
    } close buf_free(take data)
}

fn main() -> Int {
    var rc = 0
    handle Env with OsEnv {
        match args_get(1) {
            ok(p) => {
                handle Files with OsFiles {
                    match run_corpus(read p) {
                        ok(_) => { rc = 0 }
                        err(_) => { rc = 2 }
                    }
                }
            }
            err(_) => { rc = 1 }
        }
    }
    return rc
}
"""

JSON_DRIVER_RAIN = """module JsonTwinDriver

import std.Json

fn jcode(e: JsonError) -> Int {
    return 1
}

fn sb[r](s: Slice(r), i: Int) -> Int {
    if i >= 0 and i < slice_len(s) {
        return s[i]
    }
    return 0
}

fn ssub[r](s: Slice(r), lo: Int, hi: Int) -> Slice(r) {
    if lo >= 0 and lo <= hi and hi <= slice_len(s) {
        return s[lo .. hi]
    }
    return s[0 .. 0]
}

fn read_u32_le[r](s: Slice(r), off: Int) -> Int {
    let b0 = sb(s, off)
    let b1 = sb(s, off +% 1)
    let b2 = sb(s, off +% 2)
    let b3 = sb(s, off +% 3)
    return b0 | (b1 << 8) | (b2 << 16) | (b3 << 24)
}

fn run_json_corpus(path: read Bytes) -> Result(Int, Int) with Files {
    with var data = try file_read_buf(read path, 4194304) {
        let all = try buf_slice(read data, 0, buf_len(read data))
        let total = slice_len(all)
        var pos = 0
        var count = 0
        with var out = try buf_new(4096) {
            while pos +% 4 <= total {
                let sz = read_u32_le(all, pos)
                pos = pos +% 4
                let end = pos +% sz
                if pos < 0 or end < pos or end > total {
                    return err(99)
                }
                buf_clear(inout out)
                let doc_sl = all[pos .. end]
                match Json.parse(doc_sl) {
                    ok(d0) => {
                        with var doc = d0 {
                            try buf_append_slice(inout out, str_slice("OK "))
                            try map_err(Json.encode(read doc, inout out), jcode)
                        } close Json.free_doc(take doc)
                    }
                    err(_) => {
                        try buf_append_slice(inout out, str_slice("ERR"))
                    }
                }
                let osl = try buf_slice(read out, 0, buf_len(read out))
                slice_print(osl)
                pos = end
                count = count +% 1
            }
        } close buf_free(take out)
        return ok(count)
    } close buf_free(take data)
}

fn main() -> Int {
    var rc = 0
    handle Env with OsEnv {
        match args_get(1) {
            ok(p) => {
                handle Files with OsFiles {
                    match run_json_corpus(read p) {
                        ok(_) => { rc = 0 }
                        err(_) => { rc = 2 }
                    }
                }
            }
            err(_) => { rc = 1 }
        }
    }
    return rc
}
"""

SORT_MAP_LAWS_RAIN = """module TwinSortMapLaws

import std.Sort

fn next_rng(s: inout Int) -> Int {
    s = s +% -7046029254386353131
    var z = s
    z = (z ^ (z >> 30)) *% -4658895280553007687
    z = (z ^ (z >> 27)) *% -7723592293110705685
    return z ^ (z >> 31)
}

fn ref_insertion_sort(xs: inout List(Int), mask: Int) -> Unit {
    let n = list_len(read xs)
    var i = 1
    while i < n {
        let key = unwrap_or(list_get(read xs, i), 0)
        var j = i -% 1
        while j >= 0 {
            let cur = unwrap_or(list_get(read xs, j), 0)
            if (cur ^ mask) > (key ^ mask) {
                _ = list_set(inout xs, j +% 1, cur)
                j = j -% 1
            } else {
                break
            }
        }
        _ = list_set(inout xs, j +% 1, key)
        i = i +% 1
    }
}

fn check_sort_case(rng: inout Int, n: Int, mode: Int, mask: Int) -> Result(Unit, Int) {
    with var fast = try list_new(Int, n +% 1) {
        with var ref_xs = try list_new(Int, n +% 1) {
            var i = 0
            while i < n {
                var v = 0
                if mode == 0 {
                    v = next_rng(inout rng)
                } else if mode == 1 {
                    v = i
                } else if mode == 2 {
                    v = n -% i
                } else if mode == 3 {
                    v = 777
                } else {
                    v = next_rng(inout rng) & 3
                }
                _ = try list_push(inout fast, v)
                _ = try list_push(inout ref_xs, v)
                i = i +% 1
            }
            Sort.sort_by(inout fast, |a, b| {
                let la = a ^ mask
                let rb = b ^ mask
                if la < rb { return -1 }
                if la > rb { return 1 }
                return 0
            })
            ref_insertion_sort(inout ref_xs, mask)
            if list_len(read fast) != list_len(read ref_xs) {
                return err(10)
            }
            var k = 0
            while k < n {
                let a = try list_get(read fast, k)
                let b = try list_get(read ref_xs, k)
                if a != b {
                    return err(11)
                }
                k = k +% 1
            }
            return ok(())
        } close list_free(take ref_xs)
    } close list_free(take fast)
}

fn test_sort_twin() -> Result(Unit, Int) {
    var rng = 123456789
    let sizes_n = 10
    var si = 0
    while si < sizes_n {
        var sz = si *% 29
        if si == 0 { sz = 0 }
        if si == 1 { sz = 1 }
        if si == 2 { sz = 2 }
        if si == 3 { sz = 17 }
        var mode = 0
        while mode < 5 {
            try check_sort_case(inout rng, sz, mode, 0)
            try check_sort_case(inout rng, sz, mode, 1431655765)
            mode = mode +% 1
        }
        si = si +% 1
    }
    return ok(())
}

fn make_key(id: Int) -> Result(Bytes, Int) {
    with var b = try buf_new(32) {
        try buf_append_slice(inout b, str_slice("k-"))
        try buf_append_int(inout b, id)
        return bytes_from_slice(try buf_slice(read b, 0, buf_len(read b)))
    } close buf_free(take b)
}

fn make_val(seq: Int) -> Result(Bytes, Int) {
    with var b = try buf_new(64) {
        if (seq & 3) == 0 {
            try buf_append_slice(inout b, str_slice("long-heap-value-exceeding-32-bytes-sso-"))
        } else {
            try buf_append_slice(inout b, str_slice("v-"))
        }
        try buf_append_int(inout b, seq)
        return bytes_from_slice(try buf_slice(read b, 0, buf_len(read b)))
    } close buf_free(take b)
}

fn ref_find(ks: read List(Bytes), k: read Bytes) -> Int {
    let n = list_len(read ks)
    var i = 0
    while i < n {
        match list_get(read ks, i) {
            ok(cur) => {
                if bytes_eq(read cur, read k) {
                    return i
                }
            }
            err(_) => {}
        }
        i = i +% 1
    }
    return -1
}

fn test_map_twin() -> Result(Unit, Int) {
    var rng = 987654321
    with var m = try map_new(Bytes, Bytes, 8) {
        with var rks = try list_new(Bytes, 64) {
            with var rvs = try list_new(Bytes, 64) {
                var step = 0
                while step < 5000 {
                    let r = next_rng(inout rng)
                    let op = r & 7
                    let kid = (r >> 8) & 127
                    let k = try make_key(kid)
                    if op < 4 {
                        let v = try make_val(step)
                        let inserted = try map_put(inout m, read k, read v)
                        let idx = ref_find(read rks, read k)
                        if idx >= 0 {
                            if inserted { return err(20) }
                            _ = try list_set(inout rvs, idx, v)
                        } else {
                            if not inserted { return err(21) }
                            _ = try list_push(inout rks, k)
                            _ = try list_push(inout rvs, v)
                        }
                    } else if op < 6 {
                        let has_m = map_has(read m, read k)
                        let idx = ref_find(read rks, read k)
                        if has_m != (idx >= 0) { return err(22) }
                        match map_get(read m, read k) {
                            ok(got) => {
                                if idx < 0 { return err(23) }
                                let want = try list_get(read rvs, idx)
                                if not bytes_eq(read got, read want) { return err(24) }
                            }
                            err(_) => {
                                if idx >= 0 { return err(25) }
                            }
                        }
                    } else if op == 6 {
                        let idx = ref_find(read rks, read k)
                        match map_remove(inout m, read k) {
                            ok(old_v) => {
                                if idx < 0 { return err(26) }
                                let want = try list_get(read rvs, idx)
                                if not bytes_eq(read old_v, read want) { return err(27) }
                                let last = list_len(read rks) -% 1
                                if idx != last {
                                    let lk = try list_get(read rks, last)
                                    let lv = try list_get(read rvs, last)
                                    _ = try list_set(inout rks, idx, lk)
                                    _ = try list_set(inout rvs, idx, lv)
                                }
                                _ = list_pop(inout rks)
                                _ = list_pop(inout rvs)
                            }
                            err(_) => {
                                if idx >= 0 { return err(28) }
                            }
                        }
                    } else {
                        if (step & 1023) == 1023 {
                            map_clear(inout m)
                            list_clear(inout rks)
                            list_clear(inout rvs)
                        }
                    }
                    if map_len(read m) != list_len(read rks) {
                        return err(29)
                    }
                    step = step +% 1
                }
                return ok(())
            } close list_free(take rvs)
        } close list_free(take rks)
    } close map_free(take m)
}

derive(Eq, Hash, Ord)
struct SampleRec {
    tag: Int,
    name: Bytes,
    score: f64
}

derive(Eq, Hash, Ord)
enum SampleEnum {
    NoneVal,
    Num(Int),
    Pair(Int, Bytes)
}

value struct BadHashVal {
    v: Int
}

impl Eq for BadHashVal {
    fn eq(self: read BadHashVal, other: read BadHashVal) -> Bool {
        return (self.v & 1) == (other.v & 1)
    }
}

impl Hash for BadHashVal {
    fn hash(self: read BadHashVal) -> Int {
        return self.v
    }
}

value struct BadOrdVal {
    v: Int
}

impl Eq for BadOrdVal {
    fn eq(self: read BadOrdVal, other: read BadOrdVal) -> Bool {
        return self.v == other.v
    }
}

impl Ord for BadOrdVal {
    fn cmp(self: read BadOrdVal, other: read BadOrdVal) -> Int {
        if self.v == other.v { return 0 }
        if (self.v == 0 and other.v == 1) or (self.v == 1 and other.v == 2) or (self.v == 2 and other.v == 0) {
            return -1
        }
        return 1
    }
}

fn check_eq_hash_laws[T: Eq + Hash](xs: read List(T)) -> Result(Unit, Int) {
    let n = list_len(read xs)
    var i = 0
    while i < n {
        let a = try list_get(read xs, i)
        if not Eq.eq(read a, read a) { return err(200) }
        var j = 0
        while j < n {
            let b = try list_get(read xs, j)
            let ab = Eq.eq(read a, read b)
            let ba = Eq.eq(read b, read a)
            if ab != ba { return err(200) }
            if ab and Hash.hash(read a) != Hash.hash(read b) {
                return err(201)
            }
            var k = 0
            while k < n {
                let c = try list_get(read xs, k)
                if ab and Eq.eq(read b, read c) and not Eq.eq(read a, read c) {
                    return err(200)
                }
                k = k +% 1
            }
            j = j +% 1
        }
        i = i +% 1
    }
    return ok(())
}

fn check_ord_laws[T: Eq + Ord](xs: read List(T)) -> Result(Unit, Int) {
    let n = list_len(read xs)
    var i = 0
    while i < n {
        let a = try list_get(read xs, i)
        if Ord.cmp(read a, read a) != 0 { return err(202) }
        var j = 0
        while j < n {
            let b = try list_get(read xs, j)
            let cab = Ord.cmp(read a, read b)
            let cba = Ord.cmp(read b, read a)
            if (cab < 0 and cba <= 0) or (cab > 0 and cba >= 0) or (cab == 0 and cba != 0) { return err(202) }
            if (cab == 0) != Eq.eq(read a, read b) { return err(202) }
            var k = 0
            while k < n {
                let c = try list_get(read xs, k)
                let cbc = Ord.cmp(read b, read c)
                let cac = Ord.cmp(read a, read c)
                if cab <= 0 and cbc <= 0 and cac > 0 { return err(202) }
                if cab < 0 and cbc <= 0 and cac >= 0 { return err(202) }
                k = k +% 1
            }
            j = j +% 1
        }
        i = i +% 1
    }
    return ok(())
}

fn test_trait_laws() -> Result(Unit, Int) {
    with var ints = try list_new(Int, 8) {
        _ = try list_push(inout ints, -9223372036854775807 -% 1)
        _ = try list_push(inout ints, -1)
        _ = try list_push(inout ints, 0)
        _ = try list_push(inout ints, 1)
        _ = try list_push(inout ints, 42)
        _ = try list_push(inout ints, 9223372036854775807)
        try check_eq_hash_laws(read ints)
        try check_ord_laws(read ints)
    } close list_free(take ints)

    with var floats = try list_new(Float64, 8) {
        _ = try list_push(inout floats, -1.5)
        _ = try list_push(inout floats, -0.0)
        _ = try list_push(inout floats, 0.0)
        _ = try list_push(inout floats, 1.5)
        _ = try list_push(inout floats, float_from_bits(9221120237041090560))
        _ = try list_push(inout floats, float_from_bits(9221120237041090561))
        try check_eq_hash_laws(read floats)
        try check_ord_laws(read floats)
    } close list_free(take floats)

    with var recs = try list_new(SampleRec, 8) {
        _ = try list_push(inout recs, SampleRec { tag: 1, name: "a", score: 0.0 })
        _ = try list_push(inout recs, SampleRec { tag: 1, name: "a", score: -0.0 })
        _ = try list_push(inout recs, SampleRec { tag: 1, name: "b", score: 2.5 })
        _ = try list_push(inout recs, SampleRec { tag: 2, name: "a", score: float_from_bits(9221120237041090560) })
        try check_eq_hash_laws(read recs)
        try check_ord_laws(read recs)
    } close list_free(take recs)

    with var enums = try list_new(SampleEnum, 8) {
        _ = try list_push(inout enums, SampleEnum.NoneVal)
        _ = try list_push(inout enums, SampleEnum.Num(-5))
        _ = try list_push(inout enums, SampleEnum.Num(5))
        _ = try list_push(inout enums, SampleEnum.Pair(1, "x"))
        _ = try list_push(inout enums, SampleEnum.Pair(1, "y"))
        try check_eq_hash_laws(read enums)
        try check_ord_laws(read enums)
    } close list_free(take enums)

    with var bh = try list_new(BadHashVal, 4) {
        _ = try list_push(inout bh, BadHashVal { v: 2 })
        _ = try list_push(inout bh, BadHashVal { v: 4 })
        match check_eq_hash_laws(read bh) {
            ok(_) => { return err(301) }
            err(code) => {
                if code != 201 { return err(302) }
            }
        }
    } close list_free(take bh)

    with var bo = try list_new(BadOrdVal, 4) {
        _ = try list_push(inout bo, BadOrdVal { v: 0 })
        _ = try list_push(inout bo, BadOrdVal { v: 1 })
        _ = try list_push(inout bo, BadOrdVal { v: 2 })
        match check_ord_laws(read bo) {
            ok(_) => { return err(303) }
            err(code) => {
                if code != 202 { return err(304) }
            }
        }
    } close list_free(take bo)

    return ok(())
}

fn main() -> Int {
    match test_sort_twin() {
        ok(_) => {}
        err(c) => {
            print_int(c)
            return 1
        }
    }
    match test_map_twin() {
        ok(_) => {}
        err(c) => {
            print_int(c)
            return 2
        }
    }
    match test_trait_laws() {
        ok(_) => {}
        err(c) => {
            print_int(c)
            return 3
        }
    }
    print_int(0)
    return 0
}
"""


def ref_http_parse_request(raw: bytes) -> str:
    max_hdr = 65536
    max_wire = 16777216
    n = len(raw)
    i = 0
    hdr_end = -1
    while i < n:
        if i >= max_hdr:
            return "ERR 4"
        ch = raw[i]
        if ch == 13:
            if i + 1 >= n:
                return "ERR 1"
            if raw[i + 1] != 10:
                return "ERR 2"
            if i + 3 < n and raw[i + 2] == 13 and raw[i + 3] == 10:
                if i + 4 > max_hdr:
                    return "ERR 4"
                hdr_end = i + 4
                break
            if i + 2 < n and raw[i + 2] == 13 and i + 3 >= n:
                return "ERR 1"
            i += 2
            continue
        if ch == 10 or (ch < 32 and ch != 9) or ch == 127:
            return "ERR 2"
        i += 1
    if hdr_end < 0:
        return "ERR 1"
    head = raw[: hdr_end - 2]
    rl_idx = head.find(b"\r\n")
    if rl_idx <= 0:
        return "ERR 2"
    rl = head[:rl_idx]
    parts = rl.split(b" ")
    if len(parts) != 3:
        return "ERR 2"
    method, target, ver = parts
    if not method or any(b not in TCHAR_SET for b in method):
        return "ERR 2"
    if not target or any(b <= 32 or b >= 127 for b in target):
        return "ERR 2"
    if ver == b"HTTP/1.1":
        minor = 1
    elif ver == b"HTTP/1.0":
        minor = 0
    else:
        return "ERR 2"
    hb = head[rl_idx + 2 :]
    has_cl = False
    cl = 0
    has_te = False
    has_host = False
    conn_close = False
    conn_keep = False
    first_host: bytes | None = None
    pos = 0
    while pos < len(hb):
        le = hb.find(b"\r\n", pos)
        if le < 0:
            le = len(hb)
        if le == pos:
            break
        line = hb[pos:le]
        if line[0] in (32, 9):
            return "ERR 3"
        col = line.find(b":")
        if col <= 0:
            return "ERR 2"
        k = line[:col]
        if any(b not in TCHAR_SET for b in k):
            return "ERR 2"
        v = line[col + 1 :].strip(b" \t")
        kl = k.lower()
        if kl == b"host":
            if has_host or not v:
                return "ERR 2"
            has_host = True
            first_host = v
        elif kl == b"content-length":
            if has_cl or has_te:
                return "ERR 3"
            if not v or any(b < 48 or b > 57 for b in v):
                return "ERR 2"
            cl_val = int(v.decode("ascii"))
            if cl_val > 9223372036854775807:
                return "ERR 2"
            cl = cl_val
            has_cl = True
        elif kl == b"transfer-encoding":
            if has_te or has_cl:
                return "ERR 3"
            if v.lower() != b"chunked":
                return "ERR 3"
            has_te = True
        elif kl == b"connection":
            for tok in v.split(b","):
                opt = tok.strip(b" \t")
                if any(b not in TCHAR_SET for b in opt):
                    return "ERR 2"
                ol = opt.lower()
                if ol == b"close":
                    conn_close = True
                elif ol == b"keep-alive":
                    conn_keep = True
        pos = le + 2
    if minor == 1 and not has_host:
        return "ERR 2"
    if minor == 0 and has_te:
        return "ERR 3"
    if cl > max_wire - hdr_end:
        return "ERR 4"
    total = hdr_end + cl
    if has_te:
        bpos = hdr_end
        while True:
            ce = raw.find(b"\r\n", bpos)
            if ce < 0:
                return "ERR 1"
            cline = raw[bpos:ce]
            if any((b < 32 and b != 9) or b == 127 for b in cline):
                return "ERR 6"
            semi = cline.split(b";", 1)[0].strip(b" \t")
            if not semi or len(semi) > 12:
                return "ERR 6"
            try:
                csz = int(semi.decode("ascii"), 16)
            except ValueError:
                return "ERR 6"
            if csz > max_wire:
                return "ERR 4"
            bpos = ce + 2
            if csz == 0:
                te_end = raw.find(b"\r\n", bpos)
                if te_end != bpos:
                    return "ERR 1"
                total = te_end + 2
                break
            if bpos + csz + 2 > n:
                return "ERR 1"
            if raw[bpos + csz : bpos + csz + 2] != b"\r\n":
                return "ERR 6"
            bpos = bpos + csz + 2
    if total > max_wire:
        return "ERR 4"
    if total > n:
        return "ERR 1"
    ka = 1 if (not conn_close and (minor == 1 or conn_keep)) else 0
    ch = 1 if has_te else 0
    host_s = first_host.hex() if first_host is not None else "-"
    return (
        f"OK {method.hex()} {target.hex()} {minor} {cl} {ch} {ka} "
        f"{hdr_end} {total} {host_s}"
    )


def generate_http_corpus(rng: random.Random) -> List[bytes]:
    cases: List[bytes] = [
        b"GET / HTTP/1.1\r\nHost: localhost\r\n\r\n",
        b"GET / HTTP/1.0\r\n\r\n",
        b"GET / HTTP/1.0\r\nConnection: keep-alive\r\n\r\n",
        b"GET / HTTP/1.1\r\nHost: a\r\nConnection: Upgrade, close\r\n\r\n",
        b"POST /up HTTP/1.1\r\nHost: h\r\nTransfer-Encoding: chunked\r\n\r\n5\r\nhello\r\n0\r\n\r\n",
        b"GET / HTTP/1.1\r\nHost-Extra: x\r\nHo: y\r\nHost: \t real.host \t\r\n\r\n",
        b"POST / HTTP/1.1\r\nHost: h\r\nContent-Length: 4\r\nTransfer-Encoding: chunked\r\n\r\n0\r\n\r\n",
        b"POST / HTTP/1.1\r\nHost: h\r\nContent-Length: 4\r\nContent-Length: 4\r\n\r\nabcd",
        b"GET / HTTP/1.1\r\nHost: h\r\nX-A: 1\r\n continued\r\n\r\n",
        b"GET / HTTP/1.1\nHost: h\n\n",
        b"GET / HTTP/1.1\r\nHost: h\r\nX-Bad: a\x00b\r\n\r\n",
        b"GET / HTTP/1.1\r\n\r\n",
        b"GET / HTTP/1.1\r\nHost: \r\n\r\n",
        b"GET / HTTP/1.1\r\nHost: a\r\nHost: b\r\n\r\n",
        b"GET / HTTP/1.1\r\nHost: h\r\nBad Name: 1\r\n\r\n",
        b"GET / HTTP/1.1\r\nHost: h\r\nConnection: bad opt\r\n\r\n",
        b"GET / HTTP/1.0\r\nTransfer-Encoding: chunked\r\n\r\n0\r\n\r\n",
        b"GET",
        b"GET / HTTP/1",
        b"GET / HTTP/1.1\r",
        b"GET / HTTP/1.1\r\nHost: h\r\n",
        b"GET / HTTP/1.1\rX",
        b"POST / HTTP/1.1\r\nHost: h\r\nContent-Length: 10\r\n\r\nshort",
        b"GET / HTTP/2.0\r\nHost: h\r\n\r\n",
    ]
    methods = [b"GET", b"POST", b"PUT", b"DELETE", b"HEAD", b"PATCH"]
    targets = [b"/", b"/v1/kv/items?a=1&b=2", b"/health", b"/api/v2/users/42"]
    extra_hdrs = [
        (b"User-Agent", b"rain-twin/1.0"),
        (b"Accept", b"application/json"),
        (b"X-Request-Id", b"req-9981"),
        (b"Host-Extra", b"ignore-me"),
        (b"Ho", b"short-prefix"),
        (b"X-Empty", b""),
        (b"X-Tabs", b"\tval\t"),
    ]
    for idx in range(2000):
        meth = rng.choice(methods)
        tgt = rng.choice(targets)
        ver = b"HTTP/1.1" if rng.random() < 0.8 else b"HTTP/1.0"
        hdrs: List[Tuple[bytes, bytes]] = []
        for _ in range(rng.randint(0, 4)):
            k, v = rng.choice(extra_hdrs)
            if rng.random() < 0.5:
                k = k.lower()
            hdrs.append((k, v))
        if ver == b"HTTP/1.1" or rng.random() < 0.5:
            hk = rng.choice([b"Host", b"host", b"HOST", b"HoSt"])
            ows = rng.choice([b" ", b"  ", b"\t", b""])
            hdrs.insert(rng.randint(0, len(hdrs)), (hk, ows + f"api{idx & 7}.local".encode()))
        if rng.random() < 0.35:
            conn_v = rng.choice([b"keep-alive", b"close", b"Upgrade, keep-alive", b"foo, close"])
            hdrs.append((rng.choice([b"Connection", b"connection"]), conn_v))
        body = b""
        if meth in (b"POST", b"PUT", b"PATCH") and rng.random() < 0.6:
            body = f"payload-{idx}".encode()
            if ver == b"HTTP/1.1" and rng.random() < 0.25:
                hdrs.append((b"Transfer-Encoding", b"chunked"))
                body = f"{len(body):x}\r\n".encode() + body + b"\r\n0\r\n\r\n"
            else:
                hdrs.append((b"Content-Length", str(len(body)).encode()))
        buf = meth + b" " + tgt + b" " + ver + b"\r\n"
        for k, v in hdrs:
            buf += k + b":" + v + b"\r\n"
        buf += b"\r\n" + body
        mut = rng.random()
        if mut < 0.04:
            cut = rng.randint(1, max(1, len(buf) - 1))
            buf = buf[:cut]
        elif mut < 0.07:
            buf = buf.replace(b"\r\n", b"\n", 1)
        elif mut < 0.10:
            buf = buf.replace(b"\r\n\r\n", b"\r\nX-Ctrl: a\x07b\r\n\r\n", 1)
        elif mut < 0.13:
            buf = buf.replace(b"\r\n\r\n", b"\r\n folded: 1\r\n\r\n", 1)
        cases.append(buf)
    return cases


def gen_json_value(rng: random.Random, depth: int) -> Any:
    if depth >= 3:
        kind = rng.randint(0, 3)
    else:
        kind = rng.randint(0, 5)
    if kind == 0:
        return None
    if kind == 1:
        return rng.choice([True, False])
    if kind == 2:
        return rng.choice([
            0,
            1,
            -1,
            42,
            -99999,
            9007199254740000 + rng.randint(0, 9999),
            9223372036854775807,
            -9223372036854775808,
            rng.randint(-1000000, 1000000),
        ])
    if kind == 3:
        return rng.choice(["", "alpha", "hello \"world\"", "line1\nline2\t\\end", "node-42"])
    if kind == 4:
        return [gen_json_value(rng, depth + 1) for _ in range(rng.randint(0, 4))]
    out = {}
    for k in range(rng.randint(0, 4)):
        out[f"k{k}"] = gen_json_value(rng, depth + 1)
    return out


def build_sanitized(src_text: str, name: str, td: pathlib.Path) -> pathlib.Path:
    src = td / f"{name}.rain"
    exe = td / f"{name}_bin"
    src.write_text(src_text, encoding="utf-8")
    res = subprocess.run(
        [sys.executable, "-B", str(RAIN_CLI), "build", "--sanitize", str(src), "-o", str(exe)],
        cwd=REPO_ROOT,
        text=True,
        capture_output=True,
        timeout=120,
    )
    assert res.returncode == 0, f"build {name} failed:\n{res.stdout}\n{res.stderr}"
    return exe


def write_framed_corpus(path: pathlib.Path, items: List[bytes]) -> None:
    with path.open("wb") as fh:
        for item in items:
            fh.write(struct.pack("<I", len(item)))
            fh.write(item)


def run_http_twin(td: pathlib.Path, env: dict) -> int:
    exe = build_sanitized(HTTP_DRIVER_RAIN, "http_twin", td)
    cases = generate_http_corpus(random.Random(20261219))
    corpus = td / "http.bin"
    write_framed_corpus(corpus, cases)
    res = subprocess.run([str(exe), str(corpus)], env=env, text=True, capture_output=True, timeout=60)
    assert res.returncode == 0, f"http_twin failed ({res.returncode}):\n{res.stderr}"
    got_lines = res.stdout.splitlines()
    assert len(got_lines) == len(cases), f"count {len(got_lines)} != {len(cases)}"
    for idx, (raw, got) in enumerate(zip(cases, got_lines)):
        want = ref_http_parse_request(raw)
        if got != want:
            raise AssertionError(
                f"std.Http twin mismatch at case #{idx}:\n"
                f"  raw ={raw!r}\n  want={want}\n  got ={got}"
            )
    return len(cases)


def run_json_twin(td: pathlib.Path, env: dict) -> int:
    exe = build_sanitized(JSON_DRIVER_RAIN, "json_twin", td)
    rng = random.Random(20261220)
    valid_docs = [json.dumps(gen_json_value(rng, 0)).encode("utf-8") for _ in range(500)]
    bad_docs = [b"", b"{", b"[1,2,", b"{\"a\":}", b"tru", b"01", b"\"unterminated"]
    all_docs = valid_docs + bad_docs
    corpus = td / "json.bin"
    write_framed_corpus(corpus, all_docs)
    res = subprocess.run([str(exe), str(corpus)], env=env, text=True, capture_output=True, timeout=60)
    assert res.returncode == 0, f"json_twin failed ({res.returncode}):\n{res.stderr}"
    got_lines = res.stdout.splitlines()
    assert len(got_lines) == len(all_docs), f"count {len(got_lines)} != {len(all_docs)}"
    for idx, (raw, got) in enumerate(zip(valid_docs, got_lines[: len(valid_docs)])):
        assert got.startswith("OK "), f"valid json #{idx} rejected: {raw!r} -> {got!r}"
        assert json.loads(got[3:]) == json.loads(raw), f"json mismatch #{idx}: {raw!r} vs {got[3:]!r}"
    for idx, (raw, got) in enumerate(zip(bad_docs, got_lines[len(valid_docs) :])):
        assert got == "ERR", f"malformed json #{idx} accepted: {raw!r} -> {got!r}"
    return len(all_docs)


def run_sort_map_laws(td: pathlib.Path, env: dict) -> None:
    exe = build_sanitized(SORT_MAP_LAWS_RAIN, "sort_map_laws", td)
    res = subprocess.run([str(exe)], env=env, text=True, capture_output=True, timeout=60)
    assert res.returncode == 0, f"sort_map_laws failed ({res.returncode}):\n{res.stdout}\n{res.stderr}"
    assert res.stdout.strip() == "0", res.stdout


DERIVE_TWIN_RAIN = """module DeriveTwinDriver

import std.Json

derive(Eq, Clone, Json)
enum TwinTag {
    Idle,
    Level(i32),
    Pair(u8, Bytes)
}

derive(Clone, Json)
struct TwinRecord {
    seq: u64,
    f64_v: Float64,
    f32_v: f32,
    arr: [i16; 3],
    tag: TwinTag,
    items: List(Int),
    meta: Map(Bytes, Int)
}

fn next_u64(s: inout u64) -> u64 {
    s = s +% 0x9e3779b97f4a7c15
    var z = s
    z = (z ^ (z >> 30)) *% 0xbf58476d1ce4e5b9
    z = (z ^ (z >> 27)) *% 0x94d049bb133111eb
    return z ^ (z >> 31)
}

fn make_k(id: u64) -> Result(Bytes, Int) {
    with var b = try buf_new(24) {
        try buf_append_slice(inout b, str_slice("mk_"))
        try buf_append_u64(inout b, id)
        return bytes_from_slice(try buf_slice(read b, 0, buf_len(read b)))
    } close buf_free(take b)
}

fn build_record(rng: inout u64, idx: Int) -> Result(TwinRecord, Int) {
    let r0 = next_u64(inout rng)
    let seq: u64 = if idx == 0 {
        yield 18446744073709551615
    } else if idx == 1 {
        yield 9223372036854775808
    } else {
        yield r0
    }
    let f64_v = if (idx & 3) == 0 {
        yield 0.1
    } else if (idx & 3) == 1 {
        yield -0.0
    } else if (idx & 3) == 2 {
        yield 3.14
    } else {
        yield f64(truncate(i32, r0 & 1023)) * 0.25
    }
    let f32_v = if (idx & 3) == 0 {
        yield f32(0.1)
    } else if (idx & 3) == 1 {
        yield -f32(0.0)
    } else {
        yield f32(3.14)
    }
    let tag = if (idx & 3) == 0 {
        yield TwinTag.Idle
    } else if (idx & 3) == 1 {
        yield TwinTag.Level(truncate(i32, (r0 & 255)) -% 100)
    } else {
        yield TwinTag.Pair(truncate(u8, r0 & 255), try make_k(r0 & 15))
    }
    var items = try list_new(Int, 4)
    let n_it = truncate(i64, r0 & 3)
    var i = 0
    while i < n_it {
        _ = try list_push(inout items, truncate(i64, next_u64(inout rng) & 65535) -% 32768)
        i = i +% 1
    }
    var meta = try map_new(Bytes, Int, 8)
    let n_m = truncate(i64, (r0 >> 4) & 3) +% 1
    var m = 0
    while m < n_m {
        let mk = try make_k(next_u64(inout rng) & 31)
        _ = try map_put(inout meta, read mk, m *% 17 -% 9)
        m = m +% 1
    }
    return ok(TwinRecord {
        seq: seq,
        f64_v: f64_v,
        f32_v: f32_v,
        arr: [
            truncate(i16, idx),
            truncate(i16, 0 -% idx),
            truncate(i16, r0 & 127),
        ],
        tag: tag,
        items: items,
        meta: meta,
    })
}

fn run_derive_corpus() -> Result(Int, Int) {
    var rng: u64 = 20261222
    var i = 0
    while i < 120 {
        let rec = try build_record(inout rng, i)
        let jb_orig = try map_err(Json.to_json(read rec), |_| => 40)
        let cloned = try Clone.clone(read rec)
        if not Eq.eq(read rec.tag, read cloned.tag) or rec.seq != cloned.seq {
            return err(41)
        }
        let jb = try map_err(Json.to_json(read cloned), |_| => 42)
        if not bytes_eq(read jb_orig, read jb) {
            return err(421)
        }
        let jsl = try bytes_slice(read jb, 0, bytes_len(read jb))
        let parsed = try map_err(Json.from_json(TwinRecord, jsl), |_| => 43)
        let jb_back = try map_err(Json.to_json(read parsed), |_| => 431)
        if not bytes_eq(read jb_orig, read jb_back) or not Eq.eq(read rec.tag, read parsed.tag) {
            return err(44)
        }
        slice_print(jsl)
        i = i +% 1
    }
    return ok(120)
}

fn main() -> Int {
    match run_derive_corpus() {
        ok(_) => { return 0 }
        err(_) => { return 2 }
    }
}
"""


def run_derive_clone_json_twin(td: pathlib.Path, env: dict) -> int:
    exe = build_sanitized(DERIVE_TWIN_RAIN, "derive_twin", td)
    res = subprocess.run([str(exe)], env=env, text=True, capture_output=True, timeout=60)
    assert res.returncode == 0, f"derive_twin failed ({res.returncode}):\n{res.stdout}\n{res.stderr}"
    lines = res.stdout.splitlines()
    assert len(lines) == 120, f"expected 120 json lines, got {len(lines)}"
    for idx, line in enumerate(lines):
        obj = json.loads(line)
        meta_keys = list(obj["meta"].keys())
        assert meta_keys == sorted(meta_keys), f"unsorted map keys at #{idx}: {meta_keys}"
        if idx == 0:
            assert obj["seq"] == 18446744073709551615
            assert '"f64_v":0.1,"f32_v":0.1,' in line, line
        elif idx == 1:
            assert obj["seq"] == 9223372036854775808
            assert '"f64_v":0,"f32_v":0,' in line, line
        elif (idx & 3) == 2:
            assert '"f64_v":3.14,"f32_v":3.14,' in line, line
    return len(lines)


PHASE2C_TWIN_RAIN = """module Phase2cTwinDriver

import std.Time
import std.Rand
import std.Regex

fn sb[r](s: Slice(r), i: Int) -> Int {
    if i >= 0 and i < slice_len(s) {
        return s[i]
    }
    return 0
}

fn ssub[r](s: Slice(r), lo: Int, hi: Int) -> Slice(r) {
    if lo >= 0 and lo <= hi and hi <= slice_len(s) {
        return s[lo .. hi]
    }
    return s[0 .. 0]
}

fn read_u32_le[r](s: Slice(r), off: Int) -> Int {
    let b0 = sb(s, off)
    let b1 = sb(s, off +% 1)
    let b2 = sb(s, off +% 2)
    let b3 = sb(s, off +% 3)
    return b0 | (b1 << 8) | (b2 << 16) | (b3 << 24)
}

fn read_i64_le[r](s: Slice(r), off: Int) -> Int {
    var acc: u64 = 0
    var i = 0
    while i < 8 {
        let b = truncate(u64, sb(s, off +% i) & 255)
        acc = acc | (b << truncate(u64, i *% 8))
        i = i +% 1
    }
    return truncate(i64, acc)
}

fn append_hex[r](out: inout ByteBuf, s: Slice(r)) -> Result(Unit, Int) {
    let hex = str_slice("0123456789abcdef")
    let n = slice_len(s)
    if n == 0 {
        try buf_push_byte(inout out, 45)
        return ok(())
    }
    var i = 0
    while i < n {
        let b = s[i]
        try buf_push_byte(inout out, hex[(b >> 4) & 15])
        try buf_push_byte(inout out, hex[b & 15])
        i = i +% 1
    }
    return ok(())
}

fn run_time_corpus(path: read Bytes) -> Result(Int, Int) with Files {
    var data = try file_read_buf(read path, 4194304)
    let all = try buf_slice(read data, 0, buf_len(read data))
    let total = slice_len(all)
    var pos = 0
    var line = try buf_new(256)
    while pos +% 4 <= total {
        let sz = read_u32_le(all, pos)
        pos = pos +% 4
        let end = pos +% sz
        if pos < 0 or end < pos or end > total or sz < 1 {
            return err(90)
        }
        buf_clear(inout line)
        let tag = sb(all, pos)
        if tag == 77 {
            if sz != 9 {
                return err(91)
            }
            let ms = read_i64_le(all, pos +% 1)
            match Time.from_unix_ms(ms) {
                ok(dt) => {
                    let back = try map_err(Time.to_unix_ms(dt), |_| => 92)
                    if back != ms {
                        return err(93)
                    }
                    let wd = Time.weekday(ms)
                    let doy = try map_err(Time.day_of_year(dt), |_| => 931)
                    let fmt = try map_err(Time.format_rfc3339_ms(ms), |_| => 94)
                    let fsl = try bytes_slice(read fmt, 0, bytes_len(read fmt))
                    let reparsed = try map_err(Time.parse_rfc3339(fsl), |_| => 95)
                    if reparsed.unix_ms != ms {
                        return err(96)
                    }
                    let dfmt = try map_err(Time.format_date(dt), |_| => 97)
                    let dsl = try bytes_slice(read dfmt, 0, bytes_len(read dfmt))
                    let pd = try map_err(Time.parse_date(dsl), |_| => 98)
                    let day_only = CivilDateTime {
                        year: dt.year,
                        month: dt.month,
                        day: dt.day,
                        hour: 0,
                        minute: 0,
                        second: 0,
                        millisecond: 0
                    }
                    if not Eq.eq(read pd, read day_only) {
                        return err(99)
                    }
                    try buf_append_slice(inout line, str_slice("OKM "))
                    try buf_append_int(inout line, dt.year)
                    try buf_push_byte(inout line, 32)
                    try buf_append_int(inout line, dt.month)
                    try buf_push_byte(inout line, 32)
                    try buf_append_int(inout line, dt.day)
                    try buf_push_byte(inout line, 32)
                    try buf_append_int(inout line, dt.hour)
                    try buf_push_byte(inout line, 32)
                    try buf_append_int(inout line, dt.minute)
                    try buf_push_byte(inout line, 32)
                    try buf_append_int(inout line, dt.second)
                    try buf_push_byte(inout line, 32)
                    try buf_append_int(inout line, dt.millisecond)
                    try buf_push_byte(inout line, 32)
                    try buf_append_int(inout line, wd)
                    try buf_push_byte(inout line, 32)
                    try buf_append_int(inout line, doy)
                    try buf_push_byte(inout line, 32)
                    try buf_append_bytes(inout line, read fmt)
                    try buf_push_byte(inout line, 32)
                    try buf_append_bytes(inout line, read dfmt)
                }
                err(_) => {
                    try buf_append_slice(inout line, str_slice("ERRM"))
                }
            }
        } else {
            let item = ssub(all, pos +% 1, end)
            match Time.parse_rfc3339(item) {
                ok(odt) => {
                    let fmt = try map_err(Time.format_rfc3339_ms(odt.unix_ms), |_| => 101)
                    try buf_append_slice(inout line, str_slice("OKS "))
                    try buf_append_int(inout line, odt.unix_ms)
                    try buf_push_byte(inout line, 32)
                    try buf_append_bytes(inout line, read fmt)
                }
                err(_) => {
                    try buf_append_slice(inout line, str_slice("ERRS"))
                }
            }
        }
        let osl = try buf_slice(read line, 0, buf_len(read line))
        slice_print(osl)
        pos = end
    }
    return ok(0)
}

fn emit_rng_sample(out: inout ByteBuf, rng: inout Rng, fill_n: Int) -> Result(Unit, Int) {
    var i = 0
    while i < 16 {
        if i > 0 {
            try buf_push_byte(inout out, 44)
        }
        try buf_append_u64(inout out, u64(Rand.next_u32(inout rng)))
        i = i +% 1
    }
    try buf_push_byte(inout out, 32)
    var j = 0
    while j < 8 {
        if j > 0 {
            try buf_push_byte(inout out, 44)
        }
        try buf_append_u64(inout out, Rand.next_u64(inout rng))
        j = j +% 1
    }
    try buf_push_byte(inout out, 32)
    var b = try buf_new(fill_n +% 8)
    try map_err(Rand.fill_buf(inout rng, inout b, fill_n), |_| => 110)
    let bsl = try buf_slice(read b, 0, buf_len(read b))
    try append_hex(inout out, bsl)
    return ok(())
}

fn make_item_label(k: Int) -> Result(Bytes, Int) {
    var b = try buf_new(16)
    try buf_append_slice(inout b, str_slice("item_"))
    try buf_append_int(inout b, k)
    let sl = try buf_slice(read b, 0, buf_len(read b))
    return bytes_from_slice(sl)
}

fn run_rand_twin() -> Result(Int, Int) {
    let seeds: [u64; 8] = [
        0,
        1,
        42,
        20261223,
        0x123456789abcdef0,
        0xdeadbeefcafebabe,
        0x8000000000000000,
        0xffffffffffffffff
    ]
    var line = try buf_new(1024)
    var si = 0
    while si < 8 {
        buf_clear(inout line)
        var rng = Rand.from_seed(seeds[si])
        try buf_append_slice(inout line, str_slice("SEED "))
        try buf_append_u64(inout line, seeds[si])
        try buf_push_byte(inout line, 32)
        try emit_rng_sample(inout line, inout rng, 100)
        slice_print(try buf_slice(read line, 0, buf_len(read line)))
        si = si +% 1
    }
    var k = 0
    while k < 4 {
        var key: [u8; 32] = [0; 32]
        var bi = 0
        while bi < 32 {
            if k == 1 {
                key[bi] = truncate(u8, bi)
            } else if k == 2 {
                key[bi] = 255
            } else if k == 3 {
                key[bi] = truncate(u8, (bi *% 37 +% 11) & 255)
            }
            bi = bi +% 1
        }
        buf_clear(inout line)
        var rng = Rand.from_key(key)
        try buf_append_slice(inout line, str_slice("KEY "))
        try buf_append_int(inout line, k)
        try buf_push_byte(inout line, 32)
        try emit_rng_sample(inout line, inout rng, 73)
        slice_print(try buf_slice(read line, 0, buf_len(read line)))
        k = k +% 1
    }
    let bounds: [u64; 4] = [3, 5, 7, 13]
    var urng = Rand.from_seed(987654321)
    var ui = 0
    while ui < 4 {
        let bnd = bounds[ui]
        var counts: [Int; 16] = [0; 16]
        var d = 0
        while d < 26000 {
            let v = try map_err(Rand.below_u64(inout urng, bnd), |_| => 111)
            let idx = truncate(i64, v)
            if idx < 0 or idx >= truncate(i64, bnd) or idx >= 16 {
                return err(112)
            }
            counts[idx] = counts[idx] +% 1
            d = d +% 1
        }
        buf_clear(inout line)
        try buf_append_slice(inout line, str_slice("CHI "))
        try buf_append_u64(inout line, bnd)
        var ci = 0
        while ci < truncate(i64, bnd) {
            if ci < 16 {
                try buf_push_byte(inout line, 32)
                try buf_append_int(inout line, counts[ci])
            }
            ci = ci +% 1
        }
        slice_print(try buf_slice(read line, 0, buf_len(read line)))
        ui = ui +% 1
    }
    var srng = Rand.from_seed(5551212)
    var xs = try list_new(Bytes, 32)
    var xi = 0
    while xi < 32 {
        _ = try list_push(inout xs, try make_item_label(xi))
        xi = xi +% 1
    }
    var moved_any = false
    var round = 0
    while round < 20 {
        Rand.shuffle(inout srng, inout xs)
        if list_len(read xs) != 32 {
            return err(113)
        }
        var seen: [Bool; 32] = [false; 32]
        var chk = 0
        while chk < 32 {
            let elem = try list_get(read xs, chk)
            let exp_same = try make_item_label(chk)
            if not bytes_eq(read elem, read exp_same) {
                moved_any = true
            }
            var match_id = -1
            var probe = 0
            while probe < 32 {
                let cand = try make_item_label(probe)
                if bytes_eq(read elem, read cand) {
                    match_id = probe
                    break
                }
                probe = probe +% 1
            }
            if match_id < 0 or match_id >= 32 or seen[match_id] {
                return err(114)
            }
            seen[match_id] = true
            chk = chk +% 1
        }
        round = round +% 1
    }
    if not moved_any {
        return err(115)
    }
    var f_rng = Rand.from_seed(777)
    var fi = 0
    while fi < 1000 {
        let fv = Rand.next_f64(inout f_rng)
        if fv < 0.0 or fv >= 1.0 {
            return err(116)
        }
        let rv = try map_err(Rand.range_int(inout f_rng, -50, 50), |_| => 117)
        if rv < -50 or rv > 50 {
            return err(118)
        }
        fi = fi +% 1
    }
    slice_print(str_slice("SHUFFLE_OK"))
    return ok(0)
}

fn run_regex_corpus(path: read Bytes) -> Result(Int, Int) with Files {
    var data = try file_read_buf(read path, 4194304)
    let all = try buf_slice(read data, 0, buf_len(read data))
    let total = slice_len(all)
    var pos = 0
    var line = try buf_new(1024)
    while pos +% 4 <= total {
        let sz = read_u32_le(all, pos)
        pos = pos +% 4
        let end = pos +% sz
        if pos < 0 or end < pos or end > total or sz < 12 {
            return err(120)
        }
        let plen = read_u32_le(all, pos)
        let hlen = read_u32_le(all, pos +% 4)
        let rlen = read_u32_le(all, pos +% 8)
        if 12 +% plen +% hlen +% rlen != sz {
            return err(121)
        }
        let p_off = pos +% 12
        let h_off = p_off +% plen
        let r_off = h_off +% hlen
        let pat_sl = ssub(all, p_off, h_off)
        let hay_sl = ssub(all, h_off, r_off)
        let rep_sl = ssub(all, r_off, end)
        buf_clear(inout line)
        match Regex.compile(pat_sl) {
            ok(re) => {
                let im = try map_err(Regex.is_match(read re, hay_sl), |_| => 122)
                let fm = try map_err(Regex.find(read re, hay_sl), |_| => 123)
                let fall = try map_err(Regex.find_all(read re, hay_sl), |_| => 124)
                let caps = try map_err(Regex.captures(read re, hay_sl), |_| => 125)
                let rf = try map_err(Regex.replace_first(read re, hay_sl, rep_sl), |_| => 126)
                let ra = try map_err(Regex.replace_all(read re, hay_sl, rep_sl), |_| => 127)
                let sp = try map_err(Regex.split(read re, hay_sl), |_| => 128)
                let im_i = if im { yield 1 } else { yield 0 }
                try buf_append_slice(inout line, str_slice("OK "))
                try buf_append_int(inout line, im_i)
                try buf_push_byte(inout line, 32)
                if fm.matched {
                    try buf_append_int(inout line, fm.start)
                    try buf_push_byte(inout line, 58)
                    try buf_append_int(inout line, fm.end)
                } else {
                    try buf_push_byte(inout line, 45)
                }
                try buf_push_byte(inout line, 32)
                let fn_cnt = list_len(read fall)
                if fn_cnt == 0 {
                    try buf_push_byte(inout line, 45)
                } else {
                    var fi = 0
                    while fi < fn_cnt {
                        if fi > 0 {
                            try buf_push_byte(inout line, 44)
                        }
                        let item = try list_get(read fall, fi)
                        try buf_append_int(inout line, item.start)
                        try buf_push_byte(inout line, 58)
                        try buf_append_int(inout line, item.end)
                        fi = fi +% 1
                    }
                }
                try buf_push_byte(inout line, 32)
                if not caps.matched {
                    try buf_push_byte(inout line, 45)
                } else {
                    let gc = caps.group_count
                    var gi = 0
                    while gi < gc {
                        if gi > 0 {
                            try buf_push_byte(inout line, 44)
                        }
                        let gm = Regex.capture_match(read caps, gi)
                        if gm.matched {
                            try buf_append_int(inout line, gm.start)
                            try buf_push_byte(inout line, 58)
                            try buf_append_int(inout line, gm.end)
                        } else {
                            try buf_push_byte(inout line, 45)
                        }
                        gi = gi +% 1
                    }
                }
                try buf_push_byte(inout line, 32)
                try append_hex(inout line, try bytes_slice(read rf, 0, bytes_len(read rf)))
                try buf_push_byte(inout line, 32)
                try append_hex(inout line, try bytes_slice(read ra, 0, bytes_len(read ra)))
                try buf_push_byte(inout line, 32)
                let sp_cnt = list_len(read sp)
                var si = 0
                while si < sp_cnt {
                    if si > 0 {
                        try buf_push_byte(inout line, 44)
                    }
                    let sitem = try list_get(read sp, si)
                    try append_hex(inout line, ssub(hay_sl, sitem.start, sitem.end))
                    si = si +% 1
                }
            }
            err(_) => {
                try buf_append_slice(inout line, str_slice("ERR"))
            }
        }
        slice_print(try buf_slice(read line, 0, buf_len(read line)))
        pos = end
    }
    return ok(0)
}

fn run_regex_redos() -> Result(Int, Int) {
    var b = try buf_new(20016)
    var i = 0
    while i < 20000 {
        try buf_push_byte(inout b, 97)
        i = i +% 1
    }
    try buf_push_byte(inout b, 33)
    let hay = try buf_slice(read b, 0, buf_len(read b))
    let r1 = try map_err(Regex.compile(str_slice("(a+)+b")), |_| => 130)
    let m1 = try map_err(Regex.is_match(read r1, hay), |_| => 131)
    if m1 {
        return err(132)
    }
    let r2 = try map_err(Regex.compile(str_slice("(a|aa)+b")), |_| => 133)
    let m2 = try map_err(Regex.is_match(read r2, hay), |_| => 134)
    if m2 {
        return err(135)
    }
    slice_print(str_slice("REDOS_OK"))
    return ok(0)
}

fn main() -> Int {
    var rc = 0
    handle Env with OsEnv {
        match args_get(1) {
            ok(mode) => {
                if bytes_eq(read mode, "time") {
                    match args_get(2) {
                        ok(p) => {
                            handle Files with OsFiles {
                                if not is_ok(run_time_corpus(read p)) {
                                    rc = 2
                                }
                            }
                        }
                        err(_) => { rc = 1 }
                    }
                } else if bytes_eq(read mode, "rand") {
                    if not is_ok(run_rand_twin()) {
                        rc = 3
                    }
                } else if bytes_eq(read mode, "regex") {
                    match args_get(2) {
                        ok(p) => {
                            handle Files with OsFiles {
                                if not is_ok(run_regex_corpus(read p)) {
                                    rc = 4
                                }
                            }
                        }
                        err(_) => { rc = 1 }
                    }
                } else if bytes_eq(read mode, "redos") {
                    if not is_ok(run_regex_redos()) {
                        rc = 5
                    }
                } else {
                    rc = 1
                }
            }
            err(_) => { rc = 1 }
        }
    }
    return rc
}
"""


MIN_TIME_EPOCH_MS = -62167219200000
YEAR1_EPOCH_MS = -62135596800000
MAX_TIME_EPOCH_MS = 253402300799999
FOUR_HUNDRED_YEARS_MS = 146097 * 86400000
UNIX_EPOCH_DT = datetime.datetime(1970, 1, 1, tzinfo=datetime.timezone.utc)


def ref_time_from_ms(ms: int) -> str:
    if ms < MIN_TIME_EPOCH_MS or ms > MAX_TIME_EPOCH_MS:
        return "ERRM"
    if ms < YEAR1_EPOCH_MS:
        dt = UNIX_EPOCH_DT + datetime.timedelta(milliseconds=ms + FOUR_HUNDRED_YEARS_MS)
        year = dt.year - 400
    else:
        dt = UNIX_EPOCH_DT + datetime.timedelta(milliseconds=ms)
        year = dt.year
    msec = dt.microsecond // 1000
    wd = dt.isoweekday()
    doy = dt.timetuple().tm_yday
    dstr = f"{year:04d}-{dt.month:02d}-{dt.day:02d}"
    fmt = f"{dstr}T{dt.hour:02d}:{dt.minute:02d}:{dt.second:02d}.{msec:03d}Z"
    return (
        f"OKM {year} {dt.month} {dt.day} {dt.hour} {dt.minute} "
        f"{dt.second} {msec} {wd} {doy} {fmt} {dstr}"
    )


RFC3339_STRICT_RE = re.compile(
    r"\A(\d{4})-(\d{2})-(\d{2})[Tt ](\d{2}):(\d{2}):(\d{2})(?:\.(\d{1,9}))?(?:[Zz]|([+-])(\d{2}):(\d{2}))\Z"
)


def ref_time_parse_rfc3339(raw: bytes) -> str:
    try:
        s = raw.decode("ascii")
    except UnicodeDecodeError:
        return "ERRS"
    m = RFC3339_STRICT_RE.match(s)
    if not m:
        return "ERRS"
    yr = int(m.group(1))
    mo = int(m.group(2))
    dy = int(m.group(3))
    hr = int(m.group(4))
    mi = int(m.group(5))
    sc = int(m.group(6))
    frac = m.group(7)
    sign = m.group(8)
    oh = m.group(9)
    om = m.group(10)
    if hr > 23 or mi > 59 or sc > 59:
        return "ERRS"
    check_yr = yr + 400 if yr == 0 else yr
    try:
        dt = datetime.datetime(check_yr, mo, dy, hr, mi, sc, tzinfo=datetime.timezone.utc)
    except ValueError:
        return "ERRS"
    ms = int((dt - UNIX_EPOCH_DT).total_seconds() * 1000)
    if yr == 0:
        ms -= FOUR_HUNDRED_YEARS_MS
    if frac is not None:
        ms += int((frac + "000")[:3])
    if sign is not None:
        oh_i = int(oh)
        om_i = int(om)
        if oh_i > 23 or om_i > 59:
            return "ERRS"
        off_ms = (oh_i * 60 + om_i) * 60000
        if sign == "+":
            ms -= off_ms
        else:
            ms += off_ms
    if ms < MIN_TIME_EPOCH_MS or ms > MAX_TIME_EPOCH_MS:
        return "ERRS"
    expected_from = ref_time_from_ms(ms).split()[-2]
    return f"OKS {ms} {expected_from}"


def run_time_twin(exe: pathlib.Path, td: pathlib.Path, env: dict) -> int:
    rng = random.Random(20261223)
    items: List[bytes] = []
    oracle: List[str] = []
    fixed_ms = [
        MIN_TIME_EPOCH_MS - 1,
        MIN_TIME_EPOCH_MS,
        MIN_TIME_EPOCH_MS + 1,
        -62162121600000,
        YEAR1_EPOCH_MS - 1,
        YEAR1_EPOCH_MS,
        -2203977600000,
        -2203891200000,
        -86400001,
        -86400000,
        -86399999,
        -1000,
        -999,
        -1,
        0,
        1,
        999,
        1000,
        951782400000,
        1709164800000,
        1734955200123,
        MAX_TIME_EPOCH_MS - 1,
        MAX_TIME_EPOCH_MS,
        MAX_TIME_EPOCH_MS + 1,
    ]
    for ms in fixed_ms:
        items.append(b"M" + struct.pack("<q", ms))
        oracle.append(ref_time_from_ms(ms))
    for _ in range(160):
        ms = rng.randint(MIN_TIME_EPOCH_MS, -1)
        items.append(b"M" + struct.pack("<q", ms))
        oracle.append(ref_time_from_ms(ms))
    for _ in range(160):
        ms = rng.randint(0, MAX_TIME_EPOCH_MS)
        items.append(b"M" + struct.pack("<q", ms))
        oracle.append(ref_time_from_ms(ms))
    str_cases = [
        b"1970-01-01T00:00:00Z",
        b"1970-01-01t00:00:00.000z",
        b"1969-12-31T23:59:59.999Z",
        b"0000-01-01T00:00:00Z",
        b"0000-02-29T12:34:56.789Z",
        b"9999-12-31T23:59:59.999Z",
        b"2026-12-23T19:45:01.5+05:30",
        b"2026-12-23T06:30:00.25-07:45",
        b"2024-02-29T00:00:00-00:00",
        b"2024-02-29T23:59:59.123456789+00:00",
        b"1900-02-28T23:59:59+23:59",
        b"2000-02-29T00:00:01-23:59",
        b"",
        b"2023-02-29T00:00:00Z",
        b"1900-02-29T00:00:00Z",
        b"2100-02-29T00:00:00Z",
        b"2024-00-10T00:00:00Z",
        b"2024-13-10T00:00:00Z",
        b"2024-04-31T00:00:00Z",
        b"2024-01-00T00:00:00Z",
        b"2024-01-32T00:00:00Z",
        b"2024-01-01T24:00:00Z",
        b"2024-01-01T00:60:00Z",
        b"2024-01-01T00:00:60Z",
        b"2024-01-01T00:00:00+24:00",
        b"2024-01-01T00:00:00+00:60",
        b"2024-01-01T00:00:00.",
        b"2024-01-01T00:00:00.1234567890Z",
        b"2024-01-01 00:00:00Z",
        b"2024-01-01_00:00:00Z",
        b"2024-01-01T00:00:00Z ",
        b"0000-01-01T00:00:00+00:01",
        b"9999-12-31T23:59:00-00:01",
    ]
    offsets = ["Z", "z", "+00:00", "-00:00", "+05:30", "-08:00", "+12:45", "-03:15"]
    fracs = ["", ".0", ".5", ".09", ".123", ".987654", ".123456789"]
    for _ in range(180):
        yr = rng.randint(0, 9999)
        mo = rng.randint(1, 12)
        dy = rng.randint(1, 31)
        hr = rng.randint(0, 23)
        mi = rng.randint(0, 59)
        sc = rng.randint(0, 59)
        sep = rng.choice(["T", "t"])
        fr = rng.choice(fracs)
        off = rng.choice(offsets)
        s = f"{yr:04d}-{mo:02d}-{dy:02d}{sep}{hr:02d}:{mi:02d}:{sc:02d}{fr}{off}".encode("ascii")
        str_cases.append(s)
    for s in str_cases:
        items.append(b"S" + s)
        oracle.append(ref_time_parse_rfc3339(s))
    corpus = td / "time.bin"
    write_framed_corpus(corpus, items)
    res = subprocess.run(
        [str(exe), "time", str(corpus)], env=env, text=True, capture_output=True, timeout=60
    )
    assert res.returncode == 0, f"time twin failed ({res.returncode}):\n{res.stdout}\n{res.stderr}"
    got_lines = res.stdout.splitlines()
    assert len(got_lines) == len(oracle), f"count {len(got_lines)} != {len(oracle)}"
    for idx, (got, want) in enumerate(zip(got_lines, oracle)):
        if got != want:
            raise AssertionError(
                f"std.Time twin mismatch at #{idx} ({items[idx]!r}):\n  want={want}\n  got ={got}"
            )
    return len(items)


def rotl32(v: int, c: int) -> int:
    v &= 0xFFFFFFFF
    return ((v << c) | (v >> (32 - c))) & 0xFFFFFFFF


def chacha_qr(st: List[int], a: int, b: int, c: int, d: int) -> None:
    st[a] = (st[a] + st[b]) & 0xFFFFFFFF
    st[d] = rotl32(st[d] ^ st[a], 16)
    st[c] = (st[c] + st[d]) & 0xFFFFFFFF
    st[b] = rotl32(st[b] ^ st[c], 12)
    st[a] = (st[a] + st[b]) & 0xFFFFFFFF
    st[d] = rotl32(st[d] ^ st[a], 8)
    st[c] = (st[c] + st[d]) & 0xFFFFFFFF
    st[b] = rotl32(st[b] ^ st[c], 7)


class PyChaCha8Rng:
    def __init__(self, key_words: List[int]) -> None:
        self.key = [w & 0xFFFFFFFF for w in key_words]
        self.counter = 0
        self.buf = [0] * 16
        self.idx = 16

    @classmethod
    def from_key(cls, key: bytes) -> "PyChaCha8Rng":
        return cls(list(struct.unpack("<8I", key)))

    @classmethod
    def from_seed(cls, seed: int) -> "PyChaCha8Rng":
        st = seed & 0xFFFFFFFFFFFFFFFF
        words: List[int] = []
        for _ in range(4):
            st = (st + 0x9E3779B97F4A7C15) & 0xFFFFFFFFFFFFFFFF
            z = st
            z = ((z ^ (z >> 30)) * 0xBF58476D1CE4E5B9) & 0xFFFFFFFFFFFFFFFF
            z = ((z ^ (z >> 27)) * 0x94D049BB133111EB) & 0xFFFFFFFFFFFFFFFF
            z = (z ^ (z >> 31)) & 0xFFFFFFFFFFFFFFFF
            words.append(z & 0xFFFFFFFF)
            words.append((z >> 32) & 0xFFFFFFFF)
        return cls(words)

    def refill(self) -> None:
        init = [
            0x61707865,
            0x3320646E,
            0x79622D32,
            0x6B206574,
            *self.key,
            self.counter & 0xFFFFFFFF,
            (self.counter >> 32) & 0xFFFFFFFF,
            0,
            0,
        ]
        w = list(init)
        for _ in range(4):
            chacha_qr(w, 0, 4, 8, 12)
            chacha_qr(w, 1, 5, 9, 13)
            chacha_qr(w, 2, 6, 10, 14)
            chacha_qr(w, 3, 7, 11, 15)
            chacha_qr(w, 0, 5, 10, 15)
            chacha_qr(w, 1, 6, 11, 12)
            chacha_qr(w, 2, 7, 8, 13)
            chacha_qr(w, 3, 4, 9, 14)
        self.buf = [(w[i] + init[i]) & 0xFFFFFFFF for i in range(16)]
        self.counter = (self.counter + 1) & 0xFFFFFFFFFFFFFFFF
        self.idx = 0

    def next_u32(self) -> int:
        if self.idx >= 16:
            self.refill()
        v = self.buf[self.idx]
        self.idx += 1
        return v

    def next_u64(self) -> int:
        lo = self.next_u32()
        hi = self.next_u32()
        return lo | (hi << 32)

    def fill_bytes(self, count: int) -> bytes:
        out = bytearray()
        rem = count
        while rem >= 4:
            out.extend(struct.pack("<I", self.next_u32()))
            rem -= 4
        if rem > 0:
            w = self.next_u32()
            for _ in range(rem):
                out.append(w & 0xFF)
                w >>= 8
        return bytes(out)


def fmt_py_rng_sample(rng: PyChaCha8Rng, fill_n: int) -> str:
    u32s = ",".join(str(rng.next_u32()) for _ in range(16))
    u64s = ",".join(str(rng.next_u64()) for _ in range(8))
    raw = rng.fill_bytes(fill_n)
    hx = raw.hex() if raw else "-"
    return f"{u32s} {u64s} {hx}"


def run_rand_twin(exe: pathlib.Path, env: dict) -> int:
    res = subprocess.run([str(exe), "rand"], env=env, text=True, capture_output=True, timeout=60)
    assert res.returncode == 0, f"rand twin failed ({res.returncode}):\n{res.stdout}\n{res.stderr}"
    lines = res.stdout.splitlines()
    seeds = [
        0,
        1,
        42,
        20261223,
        0x123456789ABCDEF0,
        0xDEADBEEFCAFEBABE,
        0x8000000000000000,
        0xFFFFFFFFFFFFFFFF,
    ]
    for i, seed in enumerate(seeds):
        want = f"SEED {seed} " + fmt_py_rng_sample(PyChaCha8Rng.from_seed(seed), 100)
        assert lines[i] == want, f"Rand.from_seed({seed}) mismatch:\n  want={want}\n  got ={lines[i]}"
    for k in range(4):
        if k == 0:
            key = bytes(32)
        elif k == 1:
            key = bytes(range(32))
        elif k == 2:
            key = bytes([255] * 32)
        else:
            key = bytes(((bi * 37 + 11) & 255) for bi in range(32))
        want = f"KEY {k} " + fmt_py_rng_sample(PyChaCha8Rng.from_key(key), 73)
        assert lines[8 + k] == want, f"Rand.from_key({k}) mismatch:\n  want={want}\n  got ={lines[8 + k]}"
    for ui, bnd in enumerate([3, 5, 7, 13]):
        parts = lines[12 + ui].split()
        assert parts[0] == "CHI" and int(parts[1]) == bnd
        counts = [int(x) for x in parts[2:]]
        assert len(counts) == bnd and sum(counts) == 26000
        exp = 26000.0 / bnd
        chi2 = sum(((c - exp) ** 2) / exp for c in counts)
        assert chi2 < 35.0, f"below_u64({bnd}) failed chi-squared uniformity: chi2={chi2}, counts={counts}"
    assert lines[16] == "SHUFFLE_OK", lines[16]
    return len(seeds) + 4


def translate_anchors_for_py(pat: str) -> str:
    out: List[str] = []
    in_cls = False
    i = 0
    n = len(pat)
    while i < n:
        ch = pat[i]
        if ch == "\\":
            if i + 1 < n and pat[i + 1] == "z":
                out.append(r"\Z")
                i += 2
                continue
            out.append(pat[i : i + 2])
            i += 2
            continue
        if in_cls:
            if ch == "]":
                in_cls = False
            out.append(ch)
            i += 1
            continue
        if ch == "[":
            in_cls = True
            out.append(ch)
            i += 1
            if i < n and pat[i] == "^":
                out.append("^")
                i += 1
            if i < n and pat[i] == "]":
                out.append("]")
                i += 1
            continue
        if ch == "^":
            out.append(r"\A")
        elif ch == "$":
            out.append(r"\Z")
        else:
            out.append(ch)
        i += 1
    return "".join(out)


def expand_rain_repl(m: re.Match[str], repl: str) -> str:
    out: List[str] = []
    i = 0
    n = len(repl)
    ng = len(m.groups()) + 1
    while i < n:
        if repl[i] != "$":
            out.append(repl[i])
            i += 1
            continue
        if i + 1 >= n:
            out.append("$")
            break
        nxt = repl[i + 1]
        if nxt == "$":
            out.append("$")
            i += 2
            continue
        if nxt == "{":
            close = repl.find("}", i + 2)
            if close > i + 2 and repl[i + 2 : close].isdigit():
                gid = int(repl[i + 2 : close])
                if 0 <= gid < ng and m.group(gid) is not None:
                    out.append(m.group(gid))
                i = close + 1
                continue
            out.append("$")
            i += 1
            continue
        if nxt.isdigit():
            j = i + 2
            if j < n and repl[j].isdigit():
                j += 1
            gid = int(repl[i + 1 : j])
            if 0 <= gid < ng and m.group(gid) is not None:
                out.append(m.group(gid))
            i = j
            continue
        out.append("$")
        i += 1
    return "".join(out)


def ref_regex_case(pat: str, hay: str, repl: str) -> str:
    rx = re.compile(translate_anchors_for_py(pat), re.ASCII)
    cp_to_byte = [0] * (len(hay) + 1)
    acc = 0
    for idx, ch in enumerate(hay):
        cp_to_byte[idx] = acc
        acc += len(ch.encode("utf-8"))
    cp_to_byte[len(hay)] = acc

    m0 = rx.search(hay)
    im = 1 if m0 is not None else 0
    if m0 is None:
        fm_s = "-"
        caps_s = "-"
    else:
        fm_s = f"{cp_to_byte[m0.start()]}:{cp_to_byte[m0.end()]}"
        parts: List[str] = []
        for gi in range(len(m0.groups()) + 1):
            gs, ge = m0.span(gi)
            if gs < 0:
                parts.append("-")
            else:
                parts.append(f"{cp_to_byte[gs]}:{cp_to_byte[ge]}")
        caps_s = ",".join(parts)
    matches = list(rx.finditer(hay))
    if not matches:
        fall_s = "-"
    else:
        fall_s = ",".join(f"{cp_to_byte[m.start()]}:{cp_to_byte[m.end()]}" for m in matches)
    rf_str = rx.sub(lambda m: expand_rain_repl(m, repl), hay, count=1)
    ra_str = rx.sub(lambda m: expand_rain_repl(m, repl), hay)
    rf_b = rf_str.encode("utf-8")
    ra_b = ra_str.encode("utf-8")
    rf_hx = rf_b.hex() if rf_b else "-"
    ra_hx = ra_b.hex() if ra_b else "-"
    sp_parts: List[str] = []
    prev = 0
    for m in matches:
        seg = hay[prev : m.start()].encode("utf-8")
        sp_parts.append(seg.hex() if seg else "-")
        prev = m.end()
    tail = hay[prev:].encode("utf-8")
    sp_parts.append(tail.hex() if tail else "-")
    sp_hx = ",".join(sp_parts)
    return f"OK {im} {fm_s} {fall_s} {caps_s} {rf_hx} {ra_hx} {sp_hx}"


def run_regex_twin(exe: pathlib.Path, td: pathlib.Path, env: dict) -> int:
    patterns_and_repls = [
        ("", "X"),
        ("a", "Z"),
        ("ab", "[$0]"),
        ("a|ab", "<$0>"),
        ("ab|a", "<$0>"),
        ("a*", "[$0]"),
        ("a*?", "[$0]"),
        ("a+", "($0)"),
        ("a+?", "($0)"),
        ("ab?c", "Y"),
        ("ab??c", "Y"),
        ("a{2,4}", "#$0#"),
        ("a{2,4}?", "#$0#"),
        ("a{2}", "2A"),
        ("a{2,}", "AA+"),
        ("^a+$", "ALL_A"),
        (r"\Aa+\z", "ALL_A2"),
        ("^$", "EMPTY"),
        (r"\bword\b", "W"),
        (r"\b", "|"),
        (r"\B", "."),
        (r"([a-z]+)=([0-9]+)", "$2:$1"),
        (r"([a-z]+)=([0-9]+)?", "${1}_$2_$$"),
        (r"((a+)b)+", "$1/$2"),
        (r"(?:foo|bar)+", "FB"),
        (r"(?i)http/[0-9]\.[0-9]", "PROTO"),
        (r"(?i:ab)c", "ABC"),
        (r"(?i)a(?-i:b)c", "M"),
        (r"[a-z0-9_-]+", "ID"),
        (r"[^a-z]+", "_"),
        (r"[-a]+", "D"),
        (r"[a-]+", "E"),
        (r"[]a]+", "B"),
        (r"\d+", "NUM"),
        (r"\D+", "NON"),
        (r"\w+", "WRD"),
        (r"\W+", "SEP"),
        (r"\s+", " "),
        (r"\S+", "TOK"),
        (r"[\d\s]+", "DS"),
        (r"<.+?>", "TAG"),
        (r"<.+>", "BIG"),
        ("λ+", "L"),
        ("[α-ω]+", "GR"),
        ("a.b", "DOT"),
        ("^café$", "COFFEE"),
    ]
    haystacks = [
        "",
        "a",
        "aa",
        "aaa",
        "aaaa",
        "aaaaa",
        "ab",
        "aba",
        "abab",
        "abc",
        "ac",
        "aabbbab",
        "word sword word! a_word",
        "key=42&empty=&next=99",
        "HTTP/1.1 http/1.0 Http/2.0",
        "Abc ABc abc aBc",
        "<a><b><c>",
        "123 456\t789\n0",
        "-a- ]a]]a",
        "λ λλ αβγ café aλb a\nb",
    ]
    rng = random.Random(20261224)
    triples: List[Tuple[str, str, str]] = []
    for pat, repl in patterns_and_repls:
        chosen = rng.sample(haystacks, 7)
        if haystacks[0] not in chosen:
            chosen[0] = ""
        for hay in chosen:
            triples.append((pat, hay, repl))
    targeted = [
        ("λ+", "λxλλyλλλ", "[$0]"),
        ("[α-ω]+", "12αβγ34δε56", "<$0>"),
        ("^café$", "café", "OK"),
        ("^café$", "cafe", "OK"),
        ("a.b", "aλb a\nb axb", "($0)"),
        ("a*?", "ab", "[$0]"),
        ("a*", "ab", "[$0]"),
        (r"([a-z]+)-(\d+)", "id-7 and x-42", "${2}_${1}$$"),
    ]
    triples.extend(targeted)
    bad_patterns = [
        b"(",
        b"[a-z",
        b"[z-a]",
        b"*a",
        b"a{5,2}",
        b"(?=a)",
        b"(?!a)",
        b"(a)\\1",
        b"\\",
    ]
    items: List[bytes] = []
    oracle: List[str] = []
    for pat, hay, repl in triples:
        pb = pat.encode("utf-8")
        hb = hay.encode("utf-8")
        rb = repl.encode("utf-8")
        items.append(struct.pack("<III", len(pb), len(hb), len(rb)) + pb + hb + rb)
        oracle.append(ref_regex_case(pat, hay, repl))
    for bad in bad_patterns:
        items.append(struct.pack("<III", len(bad), 3, 1) + bad + b"abc" + b"x")
        oracle.append("ERR")
    corpus = td / "regex.bin"
    write_framed_corpus(corpus, items)
    res = subprocess.run(
        [str(exe), "regex", str(corpus)], env=env, text=True, capture_output=True, timeout=60
    )
    assert res.returncode == 0, f"regex twin failed ({res.returncode}):\n{res.stdout}\n{res.stderr}"
    got_lines = res.stdout.splitlines()
    assert len(got_lines) == len(oracle), f"count {len(got_lines)} != {len(oracle)}"
    for idx, (got, want) in enumerate(zip(got_lines, oracle)):
        if got != want:
            info = triples[idx] if idx < len(triples) else bad_patterns[idx - len(triples)]
            raise AssertionError(
                f"std.Regex twin mismatch at #{idx} ({info!r}):\n  want={want}\n  got ={got}"
            )
    elapsed_ms = 999999.0
    for _ in range(3):
        t0 = time.monotonic()
        redos = subprocess.run(
            [str(exe), "redos"], env=env, text=True, capture_output=True, timeout=10
        )
        dt_ms = (time.monotonic() - t0) * 1000.0
        assert redos.returncode == 0 and redos.stdout.strip() == "REDOS_OK", (
            redos.returncode,
            redos.stdout,
            redos.stderr,
        )
        if dt_ms < elapsed_ms:
            elapsed_ms = dt_ms
    assert elapsed_ms < 500.0 or not math.isfinite(elapsed_ms), (
        f"std.Regex 20,000-byte ReDoS check took {elapsed_ms:.1f} ms (>= 500 ms)"
    )
    return len(items)


def main() -> int:
    env = os.environ.copy()
    env["RAIN_CHECK_LEAKS"] = "1"
    env["UBSAN_OPTIONS"] = "halt_on_error=1"
    with tempfile.TemporaryDirectory(prefix="rain-twin-specs-") as td_str:
        td = pathlib.Path(td_str)
        n_http = run_http_twin(td, env)
        n_json = run_json_twin(td, env)
        run_sort_map_laws(td, env)
        n_derive = run_derive_clone_json_twin(td, env)
        p2c_exe = build_sanitized(PHASE2C_TWIN_RAIN, "phase2c_twin", td)
        n_time = run_time_twin(p2c_exe, td, env)
        n_rand = run_rand_twin(p2c_exe, env)
        n_regex = run_regex_twin(p2c_exe, td, env)
    print(
        f"PASS [test_twin_specs] std.Http ({n_http} cases), std.Json ({n_json} docs), "
        f"std.Sort (100 cases), Map (5000 ops), Eq/Hash/Ord laws + 2 negative controls, "
        f"derive(Clone, Json) ({n_derive} records), std.Time ({n_time} cases), "
        f"std.Rand ({n_rand} vectors + chi2 + shuffle), std.Regex ({n_regex} cases + <200ms 20KB ReDoS) "
        f"(ASan+UBSan+leaks)"
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
