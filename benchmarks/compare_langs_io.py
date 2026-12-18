HTTP_PARSE_RAIN = """module BenchHttp

import std.Http

fn parse_iters() -> Int with Env {
    match args_get(1) {
        ok(arg) => {
            match bytes_slice(read arg, 0, bytes_len(read arg)) {
                ok(sl) => { return unwrap_or(slice_parse_int(sl), 200000) }
                err(_) => { return 200000 }
            }
        }
        err(_) => { return 200000 }
    }
}

fn hcode(e: HttpError) -> Int {
    return 1
}

fn build_corpus(out: inout ByteBuf, offs: inout List(Int), lens: inout List(Int)) -> Result(Unit, Int) {
    for k in 0 .. 16 {
        let start = buf_len(read out)
        let d = (k >> 1) & 7
        if (k & 1) == 0 {
            try buf_append_slice(inout out, str_slice("GET /v1/kv/items?limit=50&cursor=abc HTTP/1.1\\r\\nHost: api"))
            try buf_push_byte(inout out, 48 +% d)
            try buf_append_slice(inout out, str_slice(".rain.local\\r\\nUser-Agent: bench/1.0\\r\\nAccept: application/json\\r\\nX-Request-Id: req-000123\\r\\nConnection: keep-alive\\r\\n\\r\\n"))
        } else {
            try buf_append_slice(inout out, str_slice("POST /v1/kv/put HTTP/1.1\\r\\nHost: api"))
            try buf_push_byte(inout out, 48 +% d)
            try buf_append_slice(inout out, str_slice(".rain.local\\r\\nContent-Type: application/json\\r\\nContent-Length: 42\\r\\nConnection: keep-alive\\r\\n\\r\\n{\\"key\\":\\"alpha\\",\\"val\\":\\"0123456789abcdefgh\\"}"))
        }
        let ln = buf_len(read out) -% start
        try list_push(inout offs, start)
        try list_push(inout lens, ln)
    }
    return ok(())
}

fn run_http(n: Int) -> Result(Int, Int) with Clock {
    with var corpus = try buf_new(4096) {
        with var offs = try list_new(Int, 16) {
            with var lens = try list_new(Int, 16) {
                try build_corpus(inout corpus, inout offs, inout lens)
                let all = try buf_slice(read corpus, 0, buf_len(read corpus))
                let total = slice_len(all)
                let host_key = str_slice("host")
                let t0 = clock_now_ms()
                var acc = 1469598103934665603
                var i = 0
                while i < n {
                    let idx = (acc ^ i) & 15
                    let off = try list_get(read offs, idx)
                    let ln = try list_get(read lens, idx)
                    let hi = off +% ln
                    if off >= 0 and hi >= off and hi <= total {
                        let raw = all[off .. hi]
                        let req = try map_err(Http.parse_request(raw), hcode)
                        let hv = try map_err(Http.header_get(req.headers_block, host_key), hcode)
                        let hlen = slice_len(hv)
                        var hb3 = 0
                        if hlen > 3 {
                            hb3 = hv[3]
                        }
                        var ka = 0
                        if req.keep_alive {
                            ka = 1
                        }
                        let step = slice_len(req.method) *% 7 +% slice_len(req.target) *% 11 +% req.version_minor *% 13 +% req.content_length *% 17 +% req.body_offset *% 19 +% hlen *% 23 +% hb3 *% 29 +% ka *% 31
                        acc = (acc *% 131) +% step
                    }
                    i = i +% 1
                }
                print_int(clock_now_ms() -% t0)
                return ok(acc)
            } close list_free(take lens)
        } close list_free(take offs)
    } close buf_free(take corpus)
}

fn main() -> Int {
    var iters = 200000
    handle Env with OsEnv { iters = parse_iters() }
    var acc = 0
    handle Clock with OsClock { acc = unwrap_or(run_http(iters), -1) }
    print_int(acc)
    return 0
}
"""

HTTP_PARSE_C = """#define _POSIX_C_SOURCE 200809L
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

typedef struct {
    size_t method_len;
    size_t target_len;
    int64_t version_minor;
    int64_t content_length;
    size_t body_offset;
    size_t host_len;
    uint8_t host_b3;
    int64_t keep_alive;
} ParsedReq;

static uint8_t to_lower(uint8_t c) {
    return (c >= 'A' && c <= 'Z') ? (uint8_t)(c + 32) : c;
}

static int eq_ci(const uint8_t *a, size_t n, const char *lit) {
    size_t m = strlen(lit);
    if (n != m) { return 0; }
    for (size_t i = 0; i < n; i++) {
        if (to_lower(a[i]) != (uint8_t)lit[i]) { return 0; }
    }
    return 1;
}

static int parse_req(const uint8_t *raw, size_t n, ParsedReq *out) {
    size_t hend = 0;
    int found = 0;
    for (size_t i = 0; i + 3 < n; i++) {
        if (raw[i] == '\\r' && raw[i + 1] == '\\n' &&
            raw[i + 2] == '\\r' && raw[i + 3] == '\\n') {
            hend = i;
            found = 1;
            break;
        }
    }
    if (!found) { return 0; }
    size_t rl_end = 0;
    while (rl_end + 1 < hend && !(raw[rl_end] == '\\r' && raw[rl_end + 1] == '\\n')) {
        rl_end++;
    }
    size_t sp1 = 0;
    while (sp1 < rl_end && raw[sp1] != ' ') { sp1++; }
    if (sp1 == 0 || sp1 >= rl_end) { return 0; }
    size_t sp2 = sp1 + 1;
    while (sp2 < rl_end && raw[sp2] != ' ') { sp2++; }
    if (sp2 <= sp1 + 1 || sp2 + 9 > rl_end) { return 0; }
    const uint8_t *ver = raw + sp2 + 1;
    if (memcmp(ver, "HTTP/1.", 7) != 0) { return 0; }
    int64_t minor = (int64_t)(ver[7] - '0');
    int64_t clen = 0;
    int64_t ka = (minor == 1) ? 1 : 0;
    size_t hlen = 0;
    uint8_t hb3 = 0;
    size_t pos = rl_end + 2;
    while (pos < hend) {
        size_t le = pos;
        while (le + 1 < hend && !(raw[le] == '\\r' && raw[le + 1] == '\\n')) { le++; }
        if (le + 1 >= hend) { le = hend; }
        size_t col = pos;
        while (col < le && raw[col] != ':') { col++; }
        if (col < le) {
            const uint8_t *nm = raw + pos;
            size_t nml = col - pos;
            size_t vs = col + 1;
            while (vs < le && (raw[vs] == ' ' || raw[vs] == '\\t')) { vs++; }
            size_t ve = le;
            while (ve > vs && (raw[ve - 1] == ' ' || raw[ve - 1] == '\\t')) { ve--; }
            const uint8_t *vp = raw + vs;
            size_t vl = ve - vs;
            if (eq_ci(nm, nml, "host")) {
                hlen = vl;
                hb3 = vl > 3 ? vp[3] : 0;
            } else if (eq_ci(nm, nml, "content-length")) {
                int64_t acc = 0;
                for (size_t k = 0; k < vl; k++) {
                    acc = acc * 10 + (int64_t)(vp[k] - '0');
                }
                clen = acc;
            } else if (eq_ci(nm, nml, "connection")) {
                if (eq_ci(vp, vl, "close")) { ka = 0; }
                else if (eq_ci(vp, vl, "keep-alive")) { ka = 1; }
            }
        }
        pos = le + 2;
    }
    out->method_len = sp1;
    out->target_len = sp2 - sp1 - 1;
    out->version_minor = minor;
    out->content_length = clen;
    out->body_offset = hend + 4;
    out->host_len = hlen;
    out->host_b3 = hb3;
    out->keep_alive = ka;
    return 1;
}

static double now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec * 1000.0 + (double)ts.tv_nsec / 1000000.0;
}

int main(int argc, char **argv) {
    int64_t n = argc > 1 ? strtoll(argv[1], NULL, 10) : 200000;
    uint8_t corpus[4096];
    size_t offs[16];
    size_t lens[16];
    size_t cur = 0;
    for (int k = 0; k < 16; k++) {
        int d = (k >> 1) & 7;
        offs[k] = cur;
        int w = 0;
        if ((k & 1) == 0) {
            w = snprintf((char *)corpus + cur, sizeof(corpus) - cur,
                "GET /v1/kv/items?limit=50&cursor=abc HTTP/1.1\\r\\n"
                "Host: api%d.rain.local\\r\\n"
                "User-Agent: bench/1.0\\r\\n"
                "Accept: application/json\\r\\n"
                "X-Request-Id: req-000123\\r\\n"
                "Connection: keep-alive\\r\\n\\r\\n", d);
        } else {
            w = snprintf((char *)corpus + cur, sizeof(corpus) - cur,
                "POST /v1/kv/put HTTP/1.1\\r\\n"
                "Host: api%d.rain.local\\r\\n"
                "Content-Type: application/json\\r\\n"
                "Content-Length: 42\\r\\n"
                "Connection: keep-alive\\r\\n\\r\\n"
                "{\\"key\\":\\"alpha\\",\\"val\\":\\"0123456789abcdefgh\\"}", d);
        }
        lens[k] = (size_t)w;
        cur += (size_t)w;
    }
    double t0 = now_ms();
    uint64_t acc = 1469598103934665603ull;
    for (int64_t i = 0; i < n; i++) {
        size_t idx = (size_t)((acc ^ (uint64_t)i) & 15ull);
        ParsedReq req;
        if (!parse_req(corpus + offs[idx], lens[idx], &req)) { return 2; }
        uint64_t step = (uint64_t)req.method_len * 7ull
            + (uint64_t)req.target_len * 11ull
            + (uint64_t)req.version_minor * 13ull
            + (uint64_t)req.content_length * 17ull
            + (uint64_t)req.body_offset * 19ull
            + (uint64_t)req.host_len * 23ull
            + (uint64_t)req.host_b3 * 29ull
            + (uint64_t)req.keep_alive * 31ull;
        acc = acc * 131ull + step;
    }
    double dt = now_ms() - t0;
    printf("%.2f\\n%lld\\n", dt, (long long)(int64_t)acc);
    return 0;
}
"""

HTTP_PARSE_CPP = """#include <array>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <string_view>

struct ParsedReq {
    size_t method_len;
    size_t target_len;
    int64_t version_minor;
    int64_t content_length;
    size_t body_offset;
    size_t host_len;
    uint8_t host_b3;
    int64_t keep_alive;
};

static inline char to_lower(char c) {
    return (c >= 'A' && c <= 'Z') ? static_cast<char>(c + 32) : c;
}

static bool eq_ci(std::string_view a, std::string_view b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i) {
        if (to_lower(a[i]) != b[i]) return false;
    }
    return true;
}

static bool parse_req(std::string_view raw, ParsedReq &out) {
    size_t hend = raw.find("\\r\\n\\r\\n");
    if (hend == std::string_view::npos) return false;
    size_t rl_end = raw.find("\\r\\n");
    if (rl_end == std::string_view::npos || rl_end > hend) return false;
    std::string_view rl = raw.substr(0, rl_end);
    size_t sp1 = rl.find(' ');
    if (sp1 == std::string_view::npos || sp1 == 0) return false;
    size_t sp2 = rl.find(' ', sp1 + 1);
    if (sp2 == std::string_view::npos || sp2 <= sp1 + 1) return false;
    std::string_view ver = rl.substr(sp2 + 1);
    if (ver.size() != 8 || !ver.starts_with("HTTP/1.")) return false;
    int64_t minor = static_cast<int64_t>(ver[7] - '0');
    int64_t clen = 0;
    int64_t ka = (minor == 1) ? 1 : 0;
    size_t hlen = 0;
    uint8_t hb3 = 0;
    size_t pos = rl_end + 2;
    while (pos < hend) {
        size_t le = raw.find("\\r\\n", pos);
        if (le == std::string_view::npos || le > hend) le = hend;
        std::string_view line = raw.substr(pos, le - pos);
        size_t col = line.find(':');
        if (col != std::string_view::npos) {
            std::string_view nm = line.substr(0, col);
            std::string_view vp = line.substr(col + 1);
            while (!vp.empty() && (vp.front() == ' ' || vp.front() == '\\t')) vp.remove_prefix(1);
            while (!vp.empty() && (vp.back() == ' ' || vp.back() == '\\t')) vp.remove_suffix(1);
            if (eq_ci(nm, "host")) {
                hlen = vp.size();
                hb3 = vp.size() > 3 ? static_cast<uint8_t>(vp[3]) : 0;
            } else if (eq_ci(nm, "content-length")) {
                int64_t v = 0;
                for (char ch : vp) v = v * 10 + static_cast<int64_t>(ch - '0');
                clen = v;
            } else if (eq_ci(nm, "connection")) {
                if (eq_ci(vp, "close")) ka = 0;
                else if (eq_ci(vp, "keep-alive")) ka = 1;
            }
        }
        pos = le + 2;
    }
    out = ParsedReq{sp1, sp2 - sp1 - 1, minor, clen, hend + 4, hlen, hb3, ka};
    return true;
}

int main(int argc, char **argv) {
    int64_t n = argc > 1 ? std::strtoll(argv[1], nullptr, 10) : 200000;
    std::string corpus;
    corpus.reserve(4096);
    std::array<size_t, 16> offs{};
    std::array<size_t, 16> lens{};
    for (int k = 0; k < 16; ++k) {
        char d = static_cast<char>('0' + ((k >> 1) & 7));
        offs[k] = corpus.size();
        if ((k & 1) == 0) {
            corpus += "GET /v1/kv/items?limit=50&cursor=abc HTTP/1.1\\r\\nHost: api";
            corpus += d;
            corpus += ".rain.local\\r\\nUser-Agent: bench/1.0\\r\\nAccept: application/json\\r\\nX-Request-Id: req-000123\\r\\nConnection: keep-alive\\r\\n\\r\\n";
        } else {
            corpus += "POST /v1/kv/put HTTP/1.1\\r\\nHost: api";
            corpus += d;
            corpus += ".rain.local\\r\\nContent-Type: application/json\\r\\nContent-Length: 42\\r\\nConnection: keep-alive\\r\\n\\r\\n{\\"key\\":\\"alpha\\",\\"val\\":\\"0123456789abcdefgh\\"}";
        }
        lens[k] = corpus.size() - offs[k];
    }
    std::string_view all(corpus);
    auto t0 = std::chrono::steady_clock::now();
    uint64_t acc = 1469598103934665603ull;
    for (int64_t i = 0; i < n; ++i) {
        size_t idx = static_cast<size_t>((acc ^ static_cast<uint64_t>(i)) & 15ull);
        ParsedReq req{};
        if (!parse_req(all.substr(offs[idx], lens[idx]), req)) return 2;
        uint64_t step = static_cast<uint64_t>(req.method_len) * 7ull
            + static_cast<uint64_t>(req.target_len) * 11ull
            + static_cast<uint64_t>(req.version_minor) * 13ull
            + static_cast<uint64_t>(req.content_length) * 17ull
            + static_cast<uint64_t>(req.body_offset) * 19ull
            + static_cast<uint64_t>(req.host_len) * 23ull
            + static_cast<uint64_t>(req.host_b3) * 29ull
            + static_cast<uint64_t>(req.keep_alive) * 31ull;
        acc = acc * 131ull + step;
    }
    double dt = std::chrono::duration<double, std::milli>(
        std::chrono::steady_clock::now() - t0).count();
    std::printf("%.2f\\n%lld\\n", dt, static_cast<long long>(static_cast<int64_t>(acc)));
    return 0;
}
"""

HTTP_PARSE_RS = """use std::time::Instant;

struct ParsedReq {
    method_len: usize,
    target_len: usize,
    version_minor: i64,
    content_length: i64,
    body_offset: usize,
    host_len: usize,
    host_b3: u8,
    keep_alive: i64,
}

fn find_crlf2(b: &[u8]) -> Option<usize> {
    let mut i = 0;
    while i + 3 < b.len() {
        if b[i] == b'\\r' && b[i + 1] == b'\\n' && b[i + 2] == b'\\r' && b[i + 3] == b'\\n' {
            return Some(i);
        }
        i += 1;
    }
    None
}

fn find_crlf(b: &[u8]) -> Option<usize> {
    let mut i = 0;
    while i + 1 < b.len() {
        if b[i] == b'\\r' && b[i + 1] == b'\\n' {
            return Some(i);
        }
        i += 1;
    }
    None
}

fn trim_ows(mut s: &[u8]) -> &[u8] {
    while let Some(&b) = s.first() {
        if b == b' ' || b == b'\\t' { s = &s[1..]; } else { break; }
    }
    while let Some(&b) = s.last() {
        if b == b' ' || b == b'\\t' { s = &s[..s.len() - 1]; } else { break; }
    }
    s
}

fn parse_req(raw: &[u8]) -> Option<ParsedReq> {
    let hend = find_crlf2(raw)?;
    let head = &raw[..hend];
    let rl_end = find_crlf(head)?;
    let rl = &head[..rl_end];
    let sp1 = rl.iter().position(|&c| c == b' ')?;
    let sp2 = rl[sp1 + 1..].iter().position(|&c| c == b' ')? + sp1 + 1;
    let ver = &rl[sp2 + 1..];
    if ver.len() != 8 || &ver[..7] != b"HTTP/1." {
        return None;
    }
    let minor = (ver[7] - b'0') as i64;
    let mut clen: i64 = 0;
    let mut ka: i64 = if minor == 1 { 1 } else { 0 };
    let mut hlen: usize = 0;
    let mut hb3: u8 = 0;
    let mut pos = rl_end + 2;
    while pos < hend {
        let rem = &head[pos..];
        let le = find_crlf(rem).unwrap_or(rem.len());
        let line = &rem[..le];
        if let Some(col) = line.iter().position(|&c| c == b':') {
            let nm = &line[..col];
            let vp = trim_ows(&line[col + 1..]);
            if nm.eq_ignore_ascii_case(b"host") {
                hlen = vp.len();
                hb3 = if vp.len() > 3 { vp[3] } else { 0 };
            } else if nm.eq_ignore_ascii_case(b"content-length") {
                let mut v: i64 = 0;
                for &ch in vp {
                    v = v * 10 + (ch - b'0') as i64;
                }
                clen = v;
            } else if nm.eq_ignore_ascii_case(b"connection") {
                if vp.eq_ignore_ascii_case(b"close") {
                    ka = 0;
                } else if vp.eq_ignore_ascii_case(b"keep-alive") {
                    ka = 1;
                }
            }
        }
        pos += le + 2;
    }
    Some(ParsedReq {
        method_len: sp1,
        target_len: sp2 - sp1 - 1,
        version_minor: minor,
        content_length: clen,
        body_offset: hend + 4,
        host_len: hlen,
        host_b3: hb3,
        keep_alive: ka,
    })
}

fn main() {
    let n: i64 = std::env::args()
        .nth(1)
        .and_then(|s| s.parse().ok())
        .unwrap_or(200_000);
    let mut corpus = Vec::with_capacity(4096);
    let mut offs = [0usize; 16];
    let mut lens = [0usize; 16];
    for k in 0..16usize {
        let d = ((k >> 1) & 7) as u8;
        offs[k] = corpus.len();
        if (k & 1) == 0 {
            corpus.extend_from_slice(b"GET /v1/kv/items?limit=50&cursor=abc HTTP/1.1\\r\\nHost: api");
            corpus.push(b'0' + d);
            corpus.extend_from_slice(b".rain.local\\r\\nUser-Agent: bench/1.0\\r\\nAccept: application/json\\r\\nX-Request-Id: req-000123\\r\\nConnection: keep-alive\\r\\n\\r\\n");
        } else {
            corpus.extend_from_slice(b"POST /v1/kv/put HTTP/1.1\\r\\nHost: api");
            corpus.push(b'0' + d);
            corpus.extend_from_slice(b".rain.local\\r\\nContent-Type: application/json\\r\\nContent-Length: 42\\r\\nConnection: keep-alive\\r\\n\\r\\n{\\"key\\":\\"alpha\\",\\"val\\":\\"0123456789abcdefgh\\"}");
        }
        lens[k] = corpus.len() - offs[k];
    }
    let t0 = Instant::now();
    let mut acc: i64 = 1469598103934665603;
    let mut i: i64 = 0;
    while i < n {
        let idx = ((acc ^ i) & 15) as usize;
        let req = parse_req(&corpus[offs[idx]..offs[idx] + lens[idx]]).unwrap();
        let step = (req.method_len as i64).wrapping_mul(7)
            .wrapping_add((req.target_len as i64).wrapping_mul(11))
            .wrapping_add(req.version_minor.wrapping_mul(13))
            .wrapping_add(req.content_length.wrapping_mul(17))
            .wrapping_add((req.body_offset as i64).wrapping_mul(19))
            .wrapping_add((req.host_len as i64).wrapping_mul(23))
            .wrapping_add((req.host_b3 as i64).wrapping_mul(29))
            .wrapping_add(req.keep_alive.wrapping_mul(31));
        acc = acc.wrapping_mul(131).wrapping_add(step);
        i = i.wrapping_add(1);
    }
    let dt = t0.elapsed().as_secs_f64() * 1000.0;
    println!("{:.2}\\n{}", dt, acc);
}
"""

HTTP_PARSE_ZIG = """const std = @import("std");

const ParsedReq = struct {
    method_len: usize,
    target_len: usize,
    version_minor: i64,
    content_length: i64,
    body_offset: usize,
    host_len: usize,
    host_b3: u8,
    keep_alive: i64,
};

fn trimOws(s: []const u8) []const u8 {
    var lo: usize = 0;
    while (lo < s.len and (s[lo] == ' ' or s[lo] == '\\t')) : (lo += 1) {}
    var hi: usize = s.len;
    while (hi > lo and (s[hi - 1] == ' ' or s[hi - 1] == '\\t')) : (hi -= 1) {}
    return s[lo..hi];
}

fn parseReq(raw: []const u8) ?ParsedReq {
    const hend = std.mem.indexOf(u8, raw, "\\r\\n\\r\\n") orelse return null;
    const head = raw[0..hend];
    const rl_end = std.mem.indexOf(u8, head, "\\r\\n") orelse return null;
    const rl = head[0..rl_end];
    const sp1 = std.mem.indexOfScalar(u8, rl, ' ') orelse return null;
    const sp2_rel = std.mem.indexOfScalar(u8, rl[sp1 + 1 ..], ' ') orelse return null;
    const sp2 = sp1 + 1 + sp2_rel;
    const ver = rl[sp2 + 1 ..];
    if (ver.len != 8 or !std.mem.eql(u8, ver[0..7], "HTTP/1.")) return null;
    const minor: i64 = @intCast(ver[7] - '0');
    var clen: i64 = 0;
    var ka: i64 = if (minor == 1) 1 else 0;
    var hlen: usize = 0;
    var hb3: u8 = 0;
    var pos: usize = rl_end + 2;
    while (pos < hend) {
        const rem = head[pos..];
        const le = std.mem.indexOf(u8, rem, "\\r\\n") orelse rem.len;
        const line = rem[0..le];
        if (std.mem.indexOfScalar(u8, line, ':')) |col| {
            const nm = line[0..col];
            const vp = trimOws(line[col + 1 ..]);
            if (std.ascii.eqlIgnoreCase(nm, "host")) {
                hlen = vp.len;
                hb3 = if (vp.len > 3) vp[3] else 0;
            } else if (std.ascii.eqlIgnoreCase(nm, "content-length")) {
                var v: i64 = 0;
                for (vp) |ch| {
                    v = v * 10 + @as(i64, ch - '0');
                }
                clen = v;
            } else if (std.ascii.eqlIgnoreCase(nm, "connection")) {
                if (std.ascii.eqlIgnoreCase(vp, "close")) {
                    ka = 0;
                } else if (std.ascii.eqlIgnoreCase(vp, "keep-alive")) {
                    ka = 1;
                }
            }
        }
        pos += le + 2;
    }
    return .{
        .method_len = sp1,
        .target_len = sp2 - sp1 - 1,
        .version_minor = minor,
        .content_length = clen,
        .body_offset = hend + 4,
        .host_len = hlen,
        .host_b3 = hb3,
        .keep_alive = ka,
    };
}

pub fn main(init: std.process.Init) !void {
    var it = init.minimal.args.iterate();
    _ = it.skip();
    const n_str = it.next() orelse "200000";
    const n: i64 = try std.fmt.parseInt(i64, n_str, 10);
    var corpus: std.ArrayList(u8) = .empty;
    defer corpus.deinit(init.gpa);
    var offs: [16]usize = undefined;
    var lens: [16]usize = undefined;
    for (0..16) |k| {
        const d: u8 = @intCast((k >> 1) & 7);
        offs[k] = corpus.items.len;
        if ((k & 1) == 0) {
            try corpus.appendSlice(init.gpa, "GET /v1/kv/items?limit=50&cursor=abc HTTP/1.1\\r\\nHost: api");
            try corpus.append(init.gpa, '0' + d);
            try corpus.appendSlice(init.gpa, ".rain.local\\r\\nUser-Agent: bench/1.0\\r\\nAccept: application/json\\r\\nX-Request-Id: req-000123\\r\\nConnection: keep-alive\\r\\n\\r\\n");
        } else {
            try corpus.appendSlice(init.gpa, "POST /v1/kv/put HTTP/1.1\\r\\nHost: api");
            try corpus.append(init.gpa, '0' + d);
            try corpus.appendSlice(init.gpa, ".rain.local\\r\\nContent-Type: application/json\\r\\nContent-Length: 42\\r\\nConnection: keep-alive\\r\\n\\r\\n{\\"key\\":\\"alpha\\",\\"val\\":\\"0123456789abcdefgh\\"}");
        }
        lens[k] = corpus.items.len - offs[k];
    }
    const all = corpus.items;
    const t0 = std.Io.Clock.awake.now(init.io);
    var acc: i64 = 1469598103934665603;
    var i: i64 = 0;
    while (i < n) : (i +%= 1) {
        const idx: usize = @intCast((acc ^ i) & 15);
        const req = parseReq(all[offs[idx] .. offs[idx] + lens[idx]]) orelse return error.ParseFailed;
        const step: i64 = @as(i64, @intCast(req.method_len)) *% 7
            +% @as(i64, @intCast(req.target_len)) *% 11
            +% req.version_minor *% 13
            +% req.content_length *% 17
            +% @as(i64, @intCast(req.body_offset)) *% 19
            +% @as(i64, @intCast(req.host_len)) *% 23
            +% @as(i64, req.host_b3) *% 29
            +% req.keep_alive *% 31;
        acc = acc *% 131 +% step;
    }
    const t1 = std.Io.Clock.awake.now(init.io);
    const dt_ms: f64 = @as(f64, @floatFromInt(t0.durationTo(t1).toNanoseconds())) / 1_000_000.0;
    var out_buf: [256]u8 = undefined;
    var w = std.Io.File.stdout().writer(init.io, &out_buf);
    try w.interface.print("{d:.2}\\n{d}\\n", .{ dt_ms, acc });
    try w.interface.flush();
}
"""

HTTP_PARSE_GO = """package main

import (
    "bytes"
    "fmt"
    "os"
    "strconv"
    "time"
)

type parsedReq struct {
    methodLen     int
    targetLen     int
    versionMinor  int64
    contentLength int64
    bodyOffset    int
    hostLen       int
    hostB3        byte
    keepAlive     int64
}

func eqCI(a []byte, lit string) bool {
    if len(a) != len(lit) {
        return false
    }
    for i := 0; i < len(a); i++ {
        c := a[i]
        if c >= 'A' && c <= 'Z' {
            c += 32
        }
        if c != lit[i] {
            return false
        }
    }
    return true
}

func trimOWS(s []byte) []byte {
    lo := 0
    for lo < len(s) && (s[lo] == ' ' || s[lo] == '\\t') {
        lo++
    }
    hi := len(s)
    for hi > lo && (s[hi-1] == ' ' || s[hi-1] == '\\t') {
        hi--
    }
    return s[lo:hi]
}

var crlf2 = []byte("\\r\\n\\r\\n")
var crlf = []byte("\\r\\n")
var http1 = []byte("HTTP/1.")

func parseReq(raw []byte) (parsedReq, bool) {
    hend := bytes.Index(raw, crlf2)
    if hend < 0 {
        return parsedReq{}, false
    }
    head := raw[:hend]
    rlEnd := bytes.Index(head, crlf)
    if rlEnd < 0 {
        return parsedReq{}, false
    }
    rl := head[:rlEnd]
    sp1 := bytes.IndexByte(rl, ' ')
    if sp1 <= 0 {
        return parsedReq{}, false
    }
    sp2Rel := bytes.IndexByte(rl[sp1+1:], ' ')
    if sp2Rel <= 0 {
        return parsedReq{}, false
    }
    sp2 := sp1 + 1 + sp2Rel
    ver := rl[sp2+1:]
    if len(ver) != 8 || !bytes.Equal(ver[:7], http1) {
        return parsedReq{}, false
    }
    minor := int64(ver[7] - '0')
    var clen int64
    var ka int64
    if minor == 1 {
        ka = 1
    }
    var hlen int
    var hb3 byte
    pos := rlEnd + 2
    for pos < hend {
        rem := head[pos:]
        le := bytes.Index(rem, crlf)
        if le < 0 {
            le = len(rem)
        }
        line := rem[:le]
        if col := bytes.IndexByte(line, ':'); col >= 0 {
            nm := line[:col]
            vp := trimOWS(line[col+1:])
            if eqCI(nm, "host") {
                hlen = len(vp)
                if len(vp) > 3 {
                    hb3 = vp[3]
                }
            } else if eqCI(nm, "content-length") {
                var v int64
                for _, ch := range vp {
                    v = v*10 + int64(ch-'0')
                }
                clen = v
            } else if eqCI(nm, "connection") {
                if eqCI(vp, "close") {
                    ka = 0
                } else if eqCI(vp, "keep-alive") {
                    ka = 1
                }
            }
        }
        pos += le + 2
    }
    return parsedReq{
        methodLen:     sp1,
        targetLen:     sp2 - sp1 - 1,
        versionMinor:  minor,
        contentLength: clen,
        bodyOffset:    hend + 4,
        hostLen:       hlen,
        hostB3:        hb3,
        keepAlive:     ka,
    }, true
}

func main() {
    var n int64 = 200000
    if len(os.Args) > 1 {
        if v, err := strconv.ParseInt(os.Args[1], 10, 64); err == nil {
            n = v
        }
    }
    corpus := make([]byte, 0, 4096)
    var offs [16]int
    var lens [16]int
    for k := 0; k < 16; k++ {
        d := byte('0' + ((k >> 1) & 7))
        offs[k] = len(corpus)
        if (k & 1) == 0 {
            corpus = append(corpus, "GET /v1/kv/items?limit=50&cursor=abc HTTP/1.1\\r\\nHost: api"...)
            corpus = append(corpus, d)
            corpus = append(corpus, ".rain.local\\r\\nUser-Agent: bench/1.0\\r\\nAccept: application/json\\r\\nX-Request-Id: req-000123\\r\\nConnection: keep-alive\\r\\n\\r\\n"...)
        } else {
            corpus = append(corpus, "POST /v1/kv/put HTTP/1.1\\r\\nHost: api"...)
            corpus = append(corpus, d)
            corpus = append(corpus, ".rain.local\\r\\nContent-Type: application/json\\r\\nContent-Length: 42\\r\\nConnection: keep-alive\\r\\n\\r\\n{\\"key\\":\\"alpha\\",\\"val\\":\\"0123456789abcdefgh\\"}"...)
        }
        lens[k] = len(corpus) - offs[k]
    }
    t0 := time.Now()
    var acc int64 = 1469598103934665603
    for i := int64(0); i < n; i++ {
        idx := (acc ^ i) & 15
        req, ok := parseReq(corpus[offs[idx] : offs[idx]+lens[idx]])
        if !ok {
            os.Exit(2)
        }
        step := int64(req.methodLen)*7 +
            int64(req.targetLen)*11 +
            req.versionMinor*13 +
            req.contentLength*17 +
            int64(req.bodyOffset)*19 +
            int64(req.hostLen)*23 +
            int64(req.hostB3)*29 +
            req.keepAlive*31
        acc = acc*131 + step
    }
    dt := float64(time.Since(t0).Nanoseconds()) / 1e6
    fmt.Printf("%.2f\\n%d\\n", dt, acc)
}
"""

JSON_RAIN = """module BenchJson

import std.Json

fn jcode(e: JsonError) -> Int {
    return 1
}

fn build_payload(out: inout ByteBuf) -> Result(Unit, Int) {
    try buf_push_byte(inout out, 91)
    for i in 0 .. 1000 {
        if i > 0 {
            try buf_push_byte(inout out, 44)
        }
        try buf_append_slice(inout out, str_slice("{\\"id\\":"))
        try buf_append_int(inout out, 9007199254740000 +% i)
        try buf_append_slice(inout out, str_slice(",\\"name\\":\\"node-"))
        try buf_append_int(inout out, i)
        try buf_append_slice(inout out, str_slice("\\",\\"ok\\":true,\\"score\\":"))
        try buf_append_int(inout out, (i *% 17) & 1023)
        try buf_push_byte(inout out, 125)
    }
    return buf_push_byte(inout out, 93)
}

fn run_bench() -> Result(Int, Int) with Clock {
    with var raw = try buf_new(65536) {
        try build_payload(inout raw)
        let sl = try buf_slice(read raw, 0, buf_len(read raw))
        let t0 = clock_now_ms()
        var checksum = 0
        with var out = try buf_new(65536) {
            for r in 0 .. 20 {
                _ = r
                with var doc = try map_err(Json.parse(sl), jcode) {
                    let root = Json.root_idx(read doc)
                    let n = try map_err(Json.arr_len(read doc, root), jcode)
                    for i in 0 .. n {
                        let oi = try map_err(Json.arr_get(read doc, root, i), jcode)
                        let idi = try map_err(Json.obj_get(read doc, oi, "id"), jcode)
                        let sci = try map_err(Json.obj_get(read doc, oi, "score"), jcode)
                        let idn = try map_err(Json.get_node(read doc, idi), jcode)
                        let idv = try map_err(Json.as_int(idn), jcode)
                        let scn = try map_err(Json.get_node(read doc, sci), jcode)
                        let scv = try map_err(Json.as_int(scn), jcode)
                        checksum +%= (idv & 65535) +% scv
                    }
                    buf_clear(inout out)
                    try map_err(Json.encode(read doc, inout out), jcode)
                    checksum +%= buf_len(read out)
                } close Json.free_doc(take doc)
            }
        } close buf_free(take out)
        print_int(clock_now_ms() -% t0)
        return ok(checksum)
    } close buf_free(take raw)
}

fn main() -> Int {
    var sum = 0
    handle Clock with OsClock {
        sum = unwrap_or(run_bench(), -1)
    }
    print_int(sum)
    return 0
}
"""

JSON_ZIG = """const std = @import("std");

const Item = struct {
    id: i64,
    name: []const u8,
    ok: bool,
    score: i64,
};

fn buildPayload(alloc: std.mem.Allocator) ![]u8 {
    var out: std.Io.Writer.Allocating = .init(alloc);
    errdefer out.deinit();
    const w = &out.writer;
    try w.writeByte('[');
    var i: i64 = 0;
    while (i < 1000) : (i += 1) {
        if (i > 0) try w.writeByte(',');
        try w.print("{{\\"id\\":{d},\\"name\\":\\"node-{d}\\",\\"ok\\":true,\\"score\\":{d}}}", .{
            9007199254740000 + i,
            i,
            (i * 17) & 1023,
        });
    }
    try w.writeByte(']');
    return out.toOwnedSlice();
}

pub fn main(init: std.process.Init) !void {
    const alloc = init.gpa;
    const raw = try buildPayload(alloc);
    defer alloc.free(raw);
    const t0 = std.Io.Clock.awake.now(init.io);
    var checksum: i64 = 0;
    var enc: std.Io.Writer.Allocating = .init(alloc);
    defer enc.deinit();
    var r: usize = 0;
    while (r < 20) : (r += 1) {
        const parsed = try std.json.parseFromSlice([]Item, alloc, raw, .{});
        defer parsed.deinit();
        for (parsed.value) |it| {
            checksum +%= (it.id & 65535) +% it.score;
        }
        enc.clearRetainingCapacity();
        try std.json.Stringify.value(parsed.value, .{}, &enc.writer);
        checksum +%= @intCast(enc.written().len);
    }
    const t1 = std.Io.Clock.awake.now(init.io);
    const dt_ms: f64 = @as(f64, @floatFromInt(t0.durationTo(t1).toNanoseconds())) / 1_000_000.0;
    var out_buf: [256]u8 = undefined;
    var w = std.Io.File.stdout().writer(init.io, &out_buf);
    try w.interface.print("{d:.2}\\n{d}\\n", .{ dt_ms, checksum });
    try w.interface.flush();
}
"""

JSON_GO = """package main

import (
    "bytes"
    "encoding/json"
    "fmt"
    "os"
    "strconv"
    "time"
)

type Item struct {
    ID    int64  `json:"id"`
    Name  string `json:"name"`
    OK    bool   `json:"ok"`
    Score int64  `json:"score"`
}

func buildPayload() []byte {
    var b bytes.Buffer
    b.Grow(65536)
    b.WriteByte('[')
    for i := int64(0); i < 1000; i++ {
        if i > 0 {
            b.WriteByte(',')
        }
        b.WriteString(`{"id":`)
        b.WriteString(strconv.FormatInt(9007199254740000+i, 10))
        b.WriteString(`,"name":"node-`)
        b.WriteString(strconv.FormatInt(i, 10))
        b.WriteString(`","ok":true,"score":`)
        b.WriteString(strconv.FormatInt((i*17)&1023, 10))
        b.WriteByte('}')
    }
    b.WriteByte(']')
    return b.Bytes()
}

func main() {
    raw := buildPayload()
    t0 := time.Now()
    var checksum int64
    for r := 0; r < 20; r++ {
        var items []Item
        if err := json.Unmarshal(raw, &items); err != nil {
            os.Exit(1)
        }
        for _, it := range items {
            checksum += (it.ID & 65535) + it.Score
        }
        enc, err := json.Marshal(items)
        if err != nil {
            os.Exit(2)
        }
        checksum += int64(len(enc))
    }
    dt := float64(time.Since(t0).Nanoseconds()) / 1e6
    fmt.Printf("%.2f\\n%d\\n", dt, checksum)
}
"""

JSON_RS_SERDE_TOML = """[package]
name = "bench_json_serde"
version = "0.1.0"
edition = "2021"

[dependencies]
serde = { version = "1", features = ["derive"] }
serde_json = "1"
"""

JSON_RS_SERDE = """use serde::{Deserialize, Serialize};
use std::fmt::Write;
use std::time::Instant;

#[derive(Serialize, Deserialize)]
struct Item {
    id: i64,
    name: String,
    ok: bool,
    score: i64,
}

fn build_payload() -> String {
    let mut s = String::with_capacity(65536);
    s.push('[');
    for i in 0..1000i64 {
        if i > 0 {
            s.push(',');
        }
        let _ = write!(
            &mut s,
            "{{\\"id\\":{},\\"name\\":\\"node-{}\\",\\"ok\\":true,\\"score\\":{}}}",
            9007199254740000 + i,
            i,
            (i * 17) & 1023
        );
    }
    s.push(']');
    s
}

fn main() {
    let raw = build_payload();
    let t0 = Instant::now();
    let mut checksum: i64 = 0;
    let mut out = Vec::with_capacity(65536);
    for _ in 0..20 {
        let items: Vec<Item> = serde_json::from_str(&raw).unwrap();
        for it in &items {
            checksum = checksum.wrapping_add((it.id & 65535) + it.score);
        }
        out.clear();
        serde_json::to_writer(&mut out, &items).unwrap();
        checksum = checksum.wrapping_add(out.len() as i64);
    }
    let dt = t0.elapsed().as_secs_f64() * 1000.0;
    println!("{:.2}\\n{}", dt, checksum);
}
"""

TCP_RAIN = """module BenchTcp

struct TcpStats {
    total: Int,
    lats: List(Int)
}

value struct TcpOut {
    total: Int,
    p50: Int,
    p99: Int
}

fn free_stats(s: take TcpStats) -> Unit {
    let TcpStats { total: _, lats: ls } = s
    list_free(take ls)
}

fn recv_exact(s: read TcpStream, buf: inout ByteBuf, want: Int) -> Result(Int, Int) with Net {
    buf_clear(inout buf)
    while buf_len(read buf) < want {
        let rem = want -% buf_len(read buf)
        let got = try tcp_recv_buf(read s, inout buf, rem)
        if got == 0 {
            return err(1)
        }
    }
    return ok(buf_len(read buf))
}

fn serve_client(s: take TcpStream, rounds: Int) -> Unit with Net {
    with conn = s {
        match buf_new(64) {
            ok(b0) => {
                with var buf = b0 {
                    var i = 0
                    while i < rounds {
                        match recv_exact(read conn, inout buf, 16) {
                            ok(_) => {
                                _ = tcp_send_buf(read conn, read buf)
                            }
                            err(_) => {
                                break
                            }
                        }
                        i = i +% 1
                    }
                } close buf_free(take buf)
            }
            err(_) => {}
        }
    } close tcp_close_stream(take conn)
}

fn sort_ints(xs: inout List(Int)) -> Unit {
    let n = list_len(read xs)
    var i = 1
    while i < n {
        let key = unwrap_or(list_get(read xs, i), 0)
        var j = i -% 1
        while j >= 0 {
            let cur = unwrap_or(list_get(read xs, j), 0)
            if cur > key {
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

fn run_tcp() -> Result(Int, Int) with Net, Clock {
    let clients = 100
    let rounds = 500
    let ls0 = try list_new(Int, 100)
    errdefer list_free(take ls0)
    let lst = try tcp_listen(0)
    let port = tcp_local_port(read lst)
    let t0 = clock_now_ms()
    let st0 = TcpStats { total: 0, lats: ls0 }
    with cown stats = st0 {
        scope {
            spawn [take lst, clients, rounds] {
                with l = lst {
                    scope {
                        var a = 0
                        while a < clients {
                            match tcp_accept(read l) {
                                ok(c) => {
                                    spawn [take c, rounds] {
                                        serve_client(take c, rounds)
                                    }
                                }
                                err(_) => {}
                            }
                            a = a +% 1
                        }
                    }
                } close tcp_close_listener(take l)
            }
            var k = 0
            while k < clients {
                spawn [port, rounds, stats] {
                    let c0 = clock_now_ms()
                    match tcp_connect_local(port) {
                        ok(c0s) => {
                            with c = c0s {
                                match buf_new(64) {
                                    ok(rx0) => {
                                        with var rx = rx0 {
                                            var got_bytes = 0
                                            let msg: Bytes = "0123456789abcdef"
                                            var r = 0
                                            while r < rounds {
                                                _ = tcp_send(read c, read msg)
                                                let rxr = recv_exact(read c, inout rx, 16)
                                                got_bytes +%= unwrap_or(rxr, 0)
                                                r = r +% 1
                                            }
                                            let gb = got_bytes
                                            let cdt = clock_now_ms() -% c0
                                            when (inout stats) {
                                                stats.total = stats.total +% gb
                                                _ = list_push(inout stats.lats, cdt)
                                            }
                                        } close buf_free(take rx)
                                    }
                                    err(_) => {}
                                }
                            } close tcp_close_stream(take c)
                        }
                        err(_) => {}
                    }
                }
                k = k +% 1
            }
        }
        let dt = clock_now_ms() -% t0
        let out = when (inout stats) {
            sort_ints(inout stats.lats)
            let n = list_len(read stats.lats)
            var p50 = 0
            if n > 0 {
                p50 = unwrap_or(list_get(read stats.lats, n >> 1), 0)
            }
            var p99 = 0
            if n > 1 {
                p99 = unwrap_or(list_get(read stats.lats, unwrap_or(div_checked(n *% 99, 100), 0)), 0)
            }
            yield TcpOut { total: stats.total, p50: p50, p99: p99 }
        }
        print_int(dt)
        print_int(out.total)
        print_int(out.p50)
        print_int(out.p99)
        return ok(out.total)
    } close free_stats(take stats)
}

fn main() -> Int {
    handle Clock with OsClock {
        handle Net with Evented {
            _ = run_tcp()
        }
    }
    return 0
}
"""

TCP_C_EPOLL = """#define _GNU_SOURCE
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/epoll.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

enum { CLIENTS = 100, ROUNDS = 500, MAX_EV = 128 };
enum { KIND_LISTEN = 1, KIND_SRV = 2, KIND_CLI = 3 };

typedef struct {
    int fd;
    int kind;
    int rounds;
    int state;
    size_t off;
    uint8_t buf[16];
    double t0_ms;
} Conn;

static double now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec * 1000.0 + (double)ts.tv_nsec / 1000000.0;
}

static void set_nonblock_nodelay(int fd) {
    int fl = fcntl(fd, F_GETFL, 0);
    if (fl >= 0) { fcntl(fd, F_SETFL, fl | O_NONBLOCK); }
    int one = 1;
    setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
}

static int cmp_dbl(const void *a, const void *b) {
    double x = *(const double *)a;
    double y = *(const double *)b;
    return (x > y) - (x < y);
}

static void ep_add(int ep, Conn *c, uint32_t evs) {
    struct epoll_event ev;
    memset(&ev, 0, sizeof(ev));
    ev.events = evs;
    ev.data.ptr = c;
    epoll_ctl(ep, EPOLL_CTL_ADD, c->fd, &ev);
}

int main(void) {
    int lfd = socket(AF_INET, SOCK_STREAM | SOCK_NONBLOCK, 0);
    if (lfd < 0) { return 1; }
    struct sockaddr_in sa;
    memset(&sa, 0, sizeof(sa));
    sa.sin_family = AF_INET;
    sa.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (bind(lfd, (struct sockaddr *)&sa, sizeof(sa)) != 0 || listen(lfd, 512) != 0) {
        close(lfd);
        return 2;
    }
    socklen_t sl = sizeof(sa);
    getsockname(lfd, (struct sockaddr *)&sa, &sl);
    int ep = epoll_create1(0);
    if (ep < 0) { return 3; }

    Conn lconn;
    memset(&lconn, 0, sizeof(lconn));
    lconn.fd = lfd;
    lconn.kind = KIND_LISTEN;
    ep_add(ep, &lconn, EPOLLIN);

    Conn srvs[CLIENTS];
    Conn clis[CLIENTS];
    memset(srvs, 0, sizeof(srvs));
    memset(clis, 0, sizeof(clis));
    double lats[CLIENTS];
    int lat_n = 0;

    double t0 = now_ms();
    const uint8_t msg[16] = "0123456789abcdef";
    for (int i = 0; i < CLIENTS; i++) {
        int cfd = socket(AF_INET, SOCK_STREAM | SOCK_NONBLOCK, 0);
        if (cfd < 0) { return 4; }
        set_nonblock_nodelay(cfd);
        int rc = connect(cfd, (struct sockaddr *)&sa, sizeof(sa));
        if (rc != 0 && errno != EINPROGRESS) { return 5; }
        clis[i].fd = cfd;
        clis[i].kind = KIND_CLI;
        clis[i].rounds = 0;
        clis[i].state = 0;
        clis[i].off = 0;
        memcpy(clis[i].buf, msg, 16);
        clis[i].t0_ms = now_ms();
        ep_add(ep, &clis[i], EPOLLIN | EPOLLOUT | EPOLLET);
    }

    int accepted = 0;
    int srv_done = 0;
    int cli_done = 0;
    int64_t total = 0;
    struct epoll_event events[MAX_EV];

    while (cli_done < CLIENTS || srv_done < CLIENTS) {
        int nev = epoll_wait(ep, events, MAX_EV, 5000);
        if (nev < 0) {
            if (errno == EINTR) { continue; }
            return 6;
        }
        for (int i = 0; i < nev; i++) {
            Conn *c = (Conn *)events[i].data.ptr;
            uint32_t evs = events[i].events;
            if (c->kind == KIND_LISTEN) {
                while (accepted < CLIENTS) {
                    int afd = accept(lfd, NULL, NULL);
                    if (afd < 0) { break; }
                    set_nonblock_nodelay(afd);
                    Conn *sc = &srvs[accepted++];
                    sc->fd = afd;
                    sc->kind = KIND_SRV;
                    sc->rounds = 0;
                    sc->state = 0;
                    sc->off = 0;
                    ep_add(ep, sc, EPOLLIN | EPOLLOUT | EPOLLET);
                }
            } else if (c->kind == KIND_SRV) {
                int progress = 1;
                while (progress && c->rounds < ROUNDS) {
                    progress = 0;
                    if (c->state == 0) {
                        ssize_t r = read(c->fd, c->buf + c->off, 16 - c->off);
                        if (r > 0) {
                            c->off += (size_t)r;
                            if (c->off == 16) { c->state = 1; c->off = 0; progress = 1; }
                        } else if (r == 0) {
                            c->rounds = ROUNDS;
                        }
                    } else {
                        ssize_t w = write(c->fd, c->buf + c->off, 16 - c->off);
                        if (w > 0) {
                            c->off += (size_t)w;
                            if (c->off == 16) {
                                c->rounds++;
                                c->state = 0;
                                c->off = 0;
                                progress = 1;
                            }
                        }
                    }
                }
                if (c->rounds >= ROUNDS) {
                    epoll_ctl(ep, EPOLL_CTL_DEL, c->fd, NULL);
                    close(c->fd);
                    srv_done++;
                }
            } else if (c->kind == KIND_CLI) {
                (void)evs;
                int progress = 1;
                while (progress && c->rounds < ROUNDS) {
                    progress = 0;
                    if (c->state == 0) {
                        ssize_t w = write(c->fd, msg + c->off, 16 - c->off);
                        if (w > 0) {
                            c->off += (size_t)w;
                            if (c->off == 16) { c->state = 1; c->off = 0; progress = 1; }
                        }
                    } else {
                        ssize_t r = read(c->fd, c->buf + c->off, 16 - c->off);
                        if (r > 0) {
                            c->off += (size_t)r;
                            if (c->off == 16) {
                                total += 16;
                                c->rounds++;
                                c->state = 0;
                                c->off = 0;
                                progress = 1;
                            }
                        } else if (r == 0) {
                            c->rounds = ROUNDS;
                        }
                    }
                }
                if (c->rounds >= ROUNDS) {
                    lats[lat_n++] = now_ms() - c->t0_ms;
                    epoll_ctl(ep, EPOLL_CTL_DEL, c->fd, NULL);
                    close(c->fd);
                    cli_done++;
                }
            }
        }
    }
    double dt = now_ms() - t0;
    close(lfd);
    close(ep);
    qsort(lats, (size_t)lat_n, sizeof(double), cmp_dbl);
    double p50 = lat_n > 0 ? lats[lat_n / 2] : 0.0;
    double p99 = lat_n > 1 ? lats[(lat_n * 99) / 100] : 0.0;
    printf("%.2f\\n%lld\\n%.2f\\n%.2f\\n", dt, (long long)total, p50, p99);
    return 0;
}
"""

TCP_CPP_EPOLL = """#include <algorithm>
#include <arpa/inet.h>
#include <array>
#include <cerrno>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fcntl.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/epoll.h>
#include <sys/socket.h>
#include <unistd.h>
#include <vector>

namespace {
constexpr int CLIENTS = 100;
constexpr int ROUNDS = 500;
constexpr int MAX_EV = 128;
enum Kind { KIND_LISTEN = 1, KIND_SRV = 2, KIND_CLI = 3 };

struct Conn {
    int fd = -1;
    Kind kind = KIND_LISTEN;
    int rounds = 0;
    int state = 0;
    size_t off = 0;
    std::array<uint8_t, 16> buf{};
    std::chrono::steady_clock::time_point t0{};
};

void set_nonblock_nodelay(int fd) {
    int fl = fcntl(fd, F_GETFL, 0);
    if (fl >= 0) fcntl(fd, F_SETFL, fl | O_NONBLOCK);
    int one = 1;
    setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
}

void ep_ctl(int ep, int op, Conn *c, uint32_t evs) {
    epoll_event ev{};
    ev.events = evs;
    ev.data.ptr = c;
    epoll_ctl(ep, op, c->fd, &ev);
}
}

int main() {
    int lfd = socket(AF_INET, SOCK_STREAM | SOCK_NONBLOCK, 0);
    if (lfd < 0) return 1;
    sockaddr_in sa{};
    sa.sin_family = AF_INET;
    sa.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (bind(lfd, reinterpret_cast<sockaddr *>(&sa), sizeof(sa)) != 0 || listen(lfd, 512) != 0) {
        close(lfd);
        return 2;
    }
    socklen_t sl = sizeof(sa);
    getsockname(lfd, reinterpret_cast<sockaddr *>(&sa), &sl);
    int ep = epoll_create1(0);
    if (ep < 0) return 3;

    Conn lconn{};
    lconn.fd = lfd;
    lconn.kind = KIND_LISTEN;
    ep_ctl(ep, EPOLL_CTL_ADD, &lconn, EPOLLIN);

    std::vector<Conn> srvs(CLIENTS);
    std::vector<Conn> clis(CLIENTS);
    std::vector<double> lats;
    lats.reserve(CLIENTS);

    constexpr uint8_t msg[16] = {'0','1','2','3','4','5','6','7','8','9','a','b','c','d','e','f'};
    auto t0 = std::chrono::steady_clock::now();
    for (int i = 0; i < CLIENTS; ++i) {
        int cfd = socket(AF_INET, SOCK_STREAM | SOCK_NONBLOCK, 0);
        if (cfd < 0) return 4;
        set_nonblock_nodelay(cfd);
        int rc = connect(cfd, reinterpret_cast<sockaddr *>(&sa), sizeof(sa));
        if (rc != 0 && errno != EINPROGRESS) return 5;
        clis[i].fd = cfd;
        clis[i].kind = KIND_CLI;
        clis[i].t0 = std::chrono::steady_clock::now();
        ep_ctl(ep, EPOLL_CTL_ADD, &clis[i], EPOLLIN | EPOLLOUT | EPOLLET);
    }

    int accepted = 0, srv_done = 0, cli_done = 0;
    int64_t total = 0;
    std::array<epoll_event, MAX_EV> events{};

    while (cli_done < CLIENTS || srv_done < CLIENTS) {
        int nev = epoll_wait(ep, events.data(), MAX_EV, 5000);
        if (nev < 0) {
            if (errno == EINTR) continue;
            return 6;
        }
        for (int i = 0; i < nev; ++i) {
            auto *c = static_cast<Conn *>(events[i].data.ptr);
            if (c->kind == KIND_LISTEN) {
                while (accepted < CLIENTS) {
                    int afd = accept(lfd, nullptr, nullptr);
                    if (afd < 0) break;
                    set_nonblock_nodelay(afd);
                    Conn &sc = srvs[accepted++];
                    sc.fd = afd;
                    sc.kind = KIND_SRV;
                    ep_ctl(ep, EPOLL_CTL_ADD, &sc, EPOLLIN | EPOLLOUT | EPOLLET);
                }
            } else if (c->kind == KIND_SRV) {
                bool progress = true;
                while (progress && c->rounds < ROUNDS) {
                    progress = false;
                    if (c->state == 0) {
                        ssize_t r = read(c->fd, c->buf.data() + c->off, 16 - c->off);
                        if (r > 0) {
                            c->off += static_cast<size_t>(r);
                            if (c->off == 16) { c->state = 1; c->off = 0; progress = true; }
                        } else if (r == 0) {
                            c->rounds = ROUNDS;
                        }
                    } else {
                        ssize_t w = write(c->fd, c->buf.data() + c->off, 16 - c->off);
                        if (w > 0) {
                            c->off += static_cast<size_t>(w);
                            if (c->off == 16) {
                                c->rounds++;
                                c->state = 0;
                                c->off = 0;
                                progress = true;
                            }
                        }
                    }
                }
                if (c->rounds >= ROUNDS) {
                    epoll_ctl(ep, EPOLL_CTL_DEL, c->fd, nullptr);
                    close(c->fd);
                    srv_done++;
                }
            } else {
                bool progress = true;
                while (progress && c->rounds < ROUNDS) {
                    progress = false;
                    if (c->state == 0) {
                        ssize_t w = write(c->fd, msg + c->off, 16 - c->off);
                        if (w > 0) {
                            c->off += static_cast<size_t>(w);
                            if (c->off == 16) { c->state = 1; c->off = 0; progress = true; }
                        }
                    } else {
                        ssize_t r = read(c->fd, c->buf.data() + c->off, 16 - c->off);
                        if (r > 0) {
                            c->off += static_cast<size_t>(r);
                            if (c->off == 16) {
                                total += 16;
                                c->rounds++;
                                c->state = 0;
                                c->off = 0;
                                progress = true;
                            }
                        } else if (r == 0) {
                            c->rounds = ROUNDS;
                        }
                    }
                }
                if (c->rounds >= ROUNDS) {
                    double lms = std::chrono::duration<double, std::milli>(
                        std::chrono::steady_clock::now() - c->t0).count();
                    lats.push_back(lms);
                    epoll_ctl(ep, EPOLL_CTL_DEL, c->fd, nullptr);
                    close(c->fd);
                    cli_done++;
                }
            }
        }
    }
    double dt = std::chrono::duration<double, std::milli>(
        std::chrono::steady_clock::now() - t0).count();
    close(lfd);
    close(ep);
    std::sort(lats.begin(), lats.end());
    double p50 = !lats.empty() ? lats[lats.size() / 2] : 0.0;
    double p99 = lats.size() > 1 ? lats[(lats.size() * 99) / 100] : 0.0;
    std::printf("%.2f\\n%lld\\n%.2f\\n%.2f\\n", dt, static_cast<long long>(total), p50, p99);
    return 0;
}
"""

TCP_ZIG_EPOLL = """const std = @import("std");
const linux = std.os.linux;

const CLIENTS = 100;
const ROUNDS = 500;
const MAX_EV = 128;

const Kind = enum(u8) { listen, srv, cli };

const Conn = struct {
    fd: i32 = -1,
    kind: Kind = .listen,
    rounds: usize = 0,
    state: u8 = 0,
    off: usize = 0,
    buf: [16]u8 = undefined,
    t0: std.Io.Timestamp = .zero,
};

fn isErr(rc: usize) bool {
    return @as(isize, @bitCast(rc)) < 0;
}

fn setNodelay(fd: i32) void {
    const one: i32 = 1;
    _ = linux.setsockopt(fd, linux.IPPROTO.TCP, linux.TCP.NODELAY, @ptrCast(&one), @sizeOf(i32));
}

fn epCtl(ep: i32, op: u32, c: *Conn, evs: u32) void {
    var ev = linux.epoll_event{
        .events = evs,
        .data = .{ .ptr = @intFromPtr(c) },
    };
    _ = linux.epoll_ctl(ep, op, c.fd, &ev);
}

pub fn main(init: std.process.Init) !void {
    const lfd_rc = linux.socket(linux.AF.INET, linux.SOCK.STREAM | linux.SOCK.NONBLOCK, 0);
    if (isErr(lfd_rc)) return error.SocketFailed;
    const lfd: i32 = @intCast(lfd_rc);
    defer _ = linux.close(lfd);

    var sa = linux.sockaddr.in{
        .family = linux.AF.INET,
        .port = 0,
        .addr = std.mem.nativeToBig(u32, 0x7f000001),
    };
    if (isErr(linux.bind(lfd, @ptrCast(&sa), @sizeOf(linux.sockaddr.in)))) return error.BindFailed;
    if (isErr(linux.listen(lfd, 512))) return error.ListenFailed;
    var sl: linux.socklen_t = @sizeOf(linux.sockaddr.in);
    if (isErr(linux.getsockname(lfd, @ptrCast(&sa), &sl))) return error.GetSockNameFailed;

    const ep_rc = linux.epoll_create1(0);
    if (isErr(ep_rc)) return error.EpollFailed;
    const ep: i32 = @intCast(ep_rc);
    defer _ = linux.close(ep);

    var lconn = Conn{ .fd = lfd, .kind = .listen };
    epCtl(ep, linux.EPOLL.CTL_ADD, &lconn, linux.EPOLL.IN);

    var srvs: [CLIENTS]Conn = @splat(.{});
    var clis: [CLIENTS]Conn = @splat(.{});
    var lats: [CLIENTS]f64 = undefined;
    var lat_n: usize = 0;

    const msg = "0123456789abcdef";
    const t0 = std.Io.Clock.awake.now(init.io);
    for (0..CLIENTS) |i| {
        const cfd_rc = linux.socket(linux.AF.INET, linux.SOCK.STREAM | linux.SOCK.NONBLOCK, 0);
        if (isErr(cfd_rc)) return error.ClientSockFailed;
        const cfd: i32 = @intCast(cfd_rc);
        setNodelay(cfd);
        _ = linux.connect(cfd, @ptrCast(&sa), @sizeOf(linux.sockaddr.in));
        clis[i] = .{
            .fd = cfd,
            .kind = .cli,
            .t0 = std.Io.Clock.awake.now(init.io),
        };
        epCtl(ep, linux.EPOLL.CTL_ADD, &clis[i], linux.EPOLL.IN | linux.EPOLL.OUT | linux.EPOLL.ET);
    }

    var accepted: usize = 0;
    var srv_done: usize = 0;
    var cli_done: usize = 0;
    var total: i64 = 0;
    var events: [MAX_EV]linux.epoll_event = undefined;

    while (cli_done < CLIENTS or srv_done < CLIENTS) {
        const nev_rc = linux.epoll_wait(ep, &events, MAX_EV, 5000);
        if (isErr(nev_rc)) continue;
        const nev: usize = nev_rc;
        for (events[0..nev]) |ev| {
            const c: *Conn = @ptrFromInt(ev.data.ptr);
            switch (c.kind) {
                .listen => {
                    while (accepted < CLIENTS) {
                        const afd_rc = linux.accept4(lfd, null, null, linux.SOCK.NONBLOCK);
                        if (isErr(afd_rc)) break;
                        const afd: i32 = @intCast(afd_rc);
                        setNodelay(afd);
                        const sc = &srvs[accepted];
                        accepted += 1;
                        sc.* = .{ .fd = afd, .kind = .srv };
                        epCtl(ep, linux.EPOLL.CTL_ADD, sc, linux.EPOLL.IN | linux.EPOLL.OUT | linux.EPOLL.ET);
                    }
                },
                .srv => {
                    var progress = true;
                    while (progress and c.rounds < ROUNDS) {
                        progress = false;
                        if (c.state == 0) {
                            const rc = linux.read(c.fd, @ptrCast(&c.buf[c.off]), 16 - c.off);
                            if (!isErr(rc) and rc > 0) {
                                c.off += rc;
                                if (c.off == 16) {
                                    c.state = 1;
                                    c.off = 0;
                                    progress = true;
                                }
                            } else if (rc == 0) {
                                c.rounds = ROUNDS;
                            }
                        } else {
                            const rc = linux.write(c.fd, @ptrCast(&c.buf[c.off]), 16 - c.off);
                            if (!isErr(rc) and rc > 0) {
                                c.off += rc;
                                if (c.off == 16) {
                                    c.rounds += 1;
                                    c.state = 0;
                                    c.off = 0;
                                    progress = true;
                                }
                            }
                        }
                    }
                    if (c.rounds >= ROUNDS) {
                        _ = linux.epoll_ctl(ep, linux.EPOLL.CTL_DEL, c.fd, null);
                        _ = linux.close(c.fd);
                        srv_done += 1;
                    }
                },
                .cli => {
                    var progress = true;
                    while (progress and c.rounds < ROUNDS) {
                        progress = false;
                        if (c.state == 0) {
                            const rc = linux.write(c.fd, @ptrCast(&msg[c.off]), 16 - c.off);
                            if (!isErr(rc) and rc > 0) {
                                c.off += rc;
                                if (c.off == 16) {
                                    c.state = 1;
                                    c.off = 0;
                                    progress = true;
                                }
                            }
                        } else {
                            const rc = linux.read(c.fd, @ptrCast(&c.buf[c.off]), 16 - c.off);
                            if (!isErr(rc) and rc > 0) {
                                c.off += rc;
                                if (c.off == 16) {
                                    total += 16;
                                    c.rounds += 1;
                                    c.state = 0;
                                    c.off = 0;
                                    progress = true;
                                }
                            } else if (rc == 0) {
                                c.rounds = ROUNDS;
                            }
                        }
                    }
                    if (c.rounds >= ROUNDS) {
                        const t1c = std.Io.Clock.awake.now(init.io);
                        lats[lat_n] = @as(f64, @floatFromInt(c.t0.durationTo(t1c).toNanoseconds())) / 1_000_000.0;
                        lat_n += 1;
                        _ = linux.epoll_ctl(ep, linux.EPOLL.CTL_DEL, c.fd, null);
                        _ = linux.close(c.fd);
                        cli_done += 1;
                    }
                },
            }
        }
    }
    const t1 = std.Io.Clock.awake.now(init.io);
    const dt_ms: f64 = @as(f64, @floatFromInt(t0.durationTo(t1).toNanoseconds())) / 1_000_000.0;
    std.sort.pdq(f64, lats[0..lat_n], {}, std.sort.asc(f64));
    const p50: f64 = if (lat_n > 0) lats[lat_n / 2] else 0.0;
    const p99: f64 = if (lat_n > 1) lats[(lat_n * 99) / 100] else 0.0;
    var out_buf: [256]u8 = undefined;
    var w = std.Io.File.stdout().writer(init.io, &out_buf);
    try w.interface.print("{d:.2}\\n{d}\\n{d:.2}\\n{d:.2}\\n", .{ dt_ms, total, p50, p99 });
    try w.interface.flush();
}
"""

TCP_RS_THREAD = """use std::io::{Read, Write};
use std::net::{TcpListener, TcpStream};
use std::sync::atomic::{AtomicI64, Ordering};
use std::sync::{Arc, Mutex};
use std::thread;
use std::time::Instant;

fn main() {
    const CLIENTS: usize = 100;
    const ROUNDS: usize = 500;
    let ln = TcpListener::bind("127.0.0.1:0").unwrap();
    let addr = ln.local_addr().unwrap();
    let t0 = Instant::now();
    let srv = thread::spawn(move || {
        let mut hs = Vec::with_capacity(CLIENTS);
        for _ in 0..CLIENTS {
            let (mut s, _) = ln.accept().unwrap();
            let _ = s.set_nodelay(true);
            hs.push(thread::spawn(move || {
                let mut buf = [0u8; 16];
                for _ in 0..ROUNDS {
                    if s.read_exact(&mut buf).is_err() || s.write_all(&buf).is_err() {
                        break;
                    }
                }
            }));
        }
        for h in hs {
            let _ = h.join();
        }
    });
    let total = Arc::new(AtomicI64::new(0));
    let lats = Arc::new(Mutex::new(Vec::with_capacity(CLIENTS)));
    let mut cs = Vec::with_capacity(CLIENTS);
    for _ in 0..CLIENTS {
        let tot = Arc::clone(&total);
        let lats_c = Arc::clone(&lats);
        cs.push(thread::spawn(move || {
            let c0 = Instant::now();
            let mut s = TcpStream::connect(addr).unwrap();
            let _ = s.set_nodelay(true);
            let msg = b"0123456789abcdef";
            let mut rx = [0u8; 16];
            let mut got: i64 = 0;
            for _ in 0..ROUNDS {
                if s.write_all(msg).is_err() || s.read_exact(&mut rx).is_err() {
                    break;
                }
                got += 16;
            }
            let cdt = c0.elapsed().as_secs_f64() * 1000.0;
            tot.fetch_add(got, Ordering::Relaxed);
            lats_c.lock().unwrap().push(cdt);
        }));
    }
    for h in cs {
        let _ = h.join();
    }
    let _ = srv.join();
    let dt = t0.elapsed().as_secs_f64() * 1000.0;
    let mut ls = lats.lock().unwrap();
    ls.sort_by(|a, b| a.total_cmp(b));
    let p50 = if !ls.is_empty() { ls[ls.len() / 2] } else { 0.0 };
    let p99 = if ls.len() > 1 { ls[(ls.len() * 99) / 100] } else { 0.0 };
    println!("{:.2}\\n{}\\n{:.2}\\n{:.2}", dt, total.load(Ordering::Relaxed), p50, p99);
}
"""

TCP_RS_TOKIO_TOML = """[package]
name = "bench_tcp_tokio"
version = "0.1.0"
edition = "2021"

[dependencies]
tokio = { version = "1", features = ["rt-multi-thread", "macros", "net", "io-util"] }
"""

TCP_RS_TOKIO = """use std::sync::atomic::{AtomicI64, Ordering};
use std::sync::{Arc, Mutex};
use std::time::Instant;
use tokio::io::{AsyncReadExt, AsyncWriteExt};
use tokio::net::{TcpListener, TcpStream};

#[tokio::main]
async fn main() {
    const CLIENTS: usize = 100;
    const ROUNDS: usize = 500;
    let ln = TcpListener::bind("127.0.0.1:0").await.unwrap();
    let addr = ln.local_addr().unwrap();
    let t0 = Instant::now();
    let srv = tokio::spawn(async move {
        let mut hs = Vec::with_capacity(CLIENTS);
        for _ in 0..CLIENTS {
            let (mut s, _) = ln.accept().await.unwrap();
            let _ = s.set_nodelay(true);
            hs.push(tokio::spawn(async move {
                let mut buf = [0u8; 16];
                for _ in 0..ROUNDS {
                    if s.read_exact(&mut buf).await.is_err() || s.write_all(&buf).await.is_err() {
                        break;
                    }
                }
            }));
        }
        for h in hs {
            let _ = h.await;
        }
    });
    let total = Arc::new(AtomicI64::new(0));
    let lats = Arc::new(Mutex::new(Vec::with_capacity(CLIENTS)));
    let mut cs = Vec::with_capacity(CLIENTS);
    for _ in 0..CLIENTS {
        let tot = Arc::clone(&total);
        let lats_c = Arc::clone(&lats);
        cs.push(tokio::spawn(async move {
            let c0 = Instant::now();
            let mut s = TcpStream::connect(addr).await.unwrap();
            let _ = s.set_nodelay(true);
            let msg = b"0123456789abcdef";
            let mut rx = [0u8; 16];
            let mut got: i64 = 0;
            for _ in 0..ROUNDS {
                if s.write_all(msg).await.is_err() || s.read_exact(&mut rx).await.is_err() {
                    break;
                }
                got += 16;
            }
            let cdt = c0.elapsed().as_secs_f64() * 1000.0;
            tot.fetch_add(got, Ordering::Relaxed);
            lats_c.lock().unwrap().push(cdt);
        }));
    }
    for h in cs {
        let _ = h.await;
    }
    let _ = srv.await;
    let dt = t0.elapsed().as_secs_f64() * 1000.0;
    let mut ls = lats.lock().unwrap();
    ls.sort_by(|a, b| a.total_cmp(b));
    let p50 = if !ls.is_empty() { ls[ls.len() / 2] } else { 0.0 };
    let p99 = if ls.len() > 1 { ls[(ls.len() * 99) / 100] } else { 0.0 };
    println!("{:.2}\\n{}\\n{:.2}\\n{:.2}", dt, total.load(Ordering::Relaxed), p50, p99);
}
"""

TCP_GO = """package main

import (
    "fmt"
    "io"
    "net"
    "os"
    "slices"
    "sync"
    "sync/atomic"
    "time"
)

func main() {
    const clients = 100
    const rounds = 500
    ln, err := net.Listen("tcp", "127.0.0.1:0")
    if err != nil {
        os.Exit(1)
    }
    addr := ln.Addr().String()
    t0 := time.Now()
    var srvWG sync.WaitGroup
    srvWG.Add(1)
    go func() {
        defer srvWG.Done()
        var connWG sync.WaitGroup
        for i := 0; i < clients; i++ {
            c, err := ln.Accept()
            if err != nil {
                continue
            }
            connWG.Add(1)
            go func(conn net.Conn) {
                defer connWG.Done()
                defer conn.Close()
                var buf [16]byte
                for r := 0; r < rounds; r++ {
                    if _, err := io.ReadFull(conn, buf[:]); err != nil {
                        return
                    }
                    if _, err := conn.Write(buf[:]); err != nil {
                        return
                    }
                }
            }(c)
        }
        connWG.Wait()
        ln.Close()
    }()
    var total atomic.Int64
    lats := make([]float64, clients)
    var cliWG sync.WaitGroup
    for i := 0; i < clients; i++ {
        cliWG.Add(1)
        go func(idx int) {
            defer cliWG.Done()
            c0 := time.Now()
            c, err := net.Dial("tcp", addr)
            if err != nil {
                return
            }
            defer c.Close()
            msg := []byte("0123456789abcdef")
            var rx [16]byte
            var got int64
            for r := 0; r < rounds; r++ {
                if _, err := c.Write(msg); err != nil {
                    break
                }
                if _, err := io.ReadFull(c, rx[:]); err != nil {
                    break
                }
                got += 16
            }
            lats[idx] = float64(time.Since(c0).Nanoseconds()) / 1e6
            total.Add(got)
        }(i)
    }
    cliWG.Wait()
    srvWG.Wait()
    dt := float64(time.Since(t0).Nanoseconds()) / 1e6
    slices.Sort(lats)
    p50 := lats[len(lats)/2]
    p99 := lats[(len(lats)*99)/100]
    fmt.Printf("%.2f\\n%d\\n%.2f\\n%.2f\\n", dt, total.Load(), p50, p99)
}
"""
