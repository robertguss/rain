BLOOD_HELLO = """namespace bench_hello

pub fn main() -> u8 {
    provide { std.sys.SystemStdio } {
        let _ = try std.sys.Stdio.write_out("42\\n")
        0
    }
}
"""

WUFFS_BLOOD = """namespace bench_bounds

@overflow(wrap)
priv fn run_loop(data: [u8], n: i64) -> i64 {
    let acc: i64 = 1469598103934665603
    let i: i64 = 0
    let len = data.len()
    while i < n {
        let idx = ((acc ^ i) & 4095).to_u64()
        if idx < len {
            acc = acc * 131 + data[idx].to_i64() + 1
        }
        i += 1
    }
    acc
}

@overflow(wrap)
priv fn init_buf() -> Vec<u8> {
    let buf: Vec<u8> = Vec.with_capacity(4096)
    let seed: i64 = 2463534242
    for _ in 0..4096u64 {
        seed = seed * 1103515245 + 12345
        buf.push(((seed >> 16) & 255).to_u8())
    }
    buf
}

pub fn main() -> u8 {
    provide { std.sys.SystemEnv, std.sys.SystemStdio } {
        let args = std.os.args()
        let n: i64 = if args.len() > 0 { std.num.parse_i64(args[0]) ?? 100000000 } else { 100000000 }
        let buf = init_buf()
        let t0 = std.perf.now_ns()
        let acc = run_loop(buf.view_of(), n)
        let dt_ns = std.perf.now_ns() - t0
        let _ = try std.sys.Stdio.write_out("${dt_ns / 1_000_000}.${(dt_ns % 1_000_000) / 1000}\\n$acc\\n")
        0
    }
}
"""

SORT_BLOOD = """namespace bench_sort

@overflow(wrap)
priv fn gen_nums(count: u64) -> Vec<i64> {
    let nums: Vec<i64> = Vec.with_capacity(count)
    let seed: i64 = 123456789
    for _ in 0..count {
        seed = seed * 6364136223846793005 + 1442695040888963407
        nums.push(seed)
    }
    nums
}

@overflow(wrap)
priv fn fold_nums(nums: Vec<i64>) -> i64 {
    let checksum: i64 = 0
    for n in nums {
        checksum = (checksum * 1099511628211) ^ n
    }
    checksum
}

pub fn main() -> u8 {
    provide { std.sys.SystemEnv, std.sys.SystemStdio } {
        let args = std.os.args()
        let count: u64 = if args.len() > 0 { std.num.parse_u64(args[0]) ?? 2000000 } else { 2000000 }
        let nums = gen_nums(count)
        let mask: i64 = 1431655765
        let t0 = std.perf.now_ns()
        nums.sort_unstable_by { a, b =>
            let la = a ^ mask
            let lb = b ^ mask
            if la < lb { Ordering.Less } else if la > lb { Ordering.Greater } else { Ordering.Equal }
        }
        let dt_ns = std.perf.now_ns() - t0
        let checksum = fold_nums(nums)
        let _ = try std.sys.Stdio.write_out("${dt_ns / 1_000_000}.${(dt_ns % 1_000_000) / 1000}\\n$checksum\\n")
        0
    }
}
"""

HASHMAP_BLOOD = """namespace bench_hashmap

pub fn main() -> u8 {
    provide { std.sys.SystemStdio } {
        let count: u64 = 200000
        let m: Map<str, str> = Map.with_capacity(count)
        let checksum: i64 = 0
        let t0 = std.perf.now_ns()
        for i in 0..count {
            let k: str = "key-"
            std.text.push_u64(mut k, i)
            let v = k.clone()
            m.insert(move k, move v)
        }
        for _ in 0..2u64 {
            for i in 0..count {
                let q: str = "key-"
                std.text.push_u64(mut q, i)
                match m.get_view(q) {
                    .Some(found) => {
                        if found != q {
                            return 3
                        }
                        checksum += found.len().to_i64()
                    }
                    .None => {
                        return 2
                    }
                }
            }
        }
        let dt_ns = std.perf.now_ns() - t0
        let _ = try std.sys.Stdio.write_out("${dt_ns / 1_000_000}.${(dt_ns % 1_000_000) / 1000}\\n$checksum\\n")
        if checksum != 3777780 { return 1 }
        0
    }
}
"""

HTTP_PARSE_BLOOD = """namespace bench_http

priv struct ParsedReq {
    ok: bool,
    method_len: u64,
    target_len: u64,
    version_minor: i64,
    content_length: i64,
    body_offset: u64,
    host_len: u64,
    host_b3: u8,
    keep_alive: i64,
}

priv fn to_lower(c: u8) -> u8 {
    if c >= 65u8 && c <= 90u8 { c + 32u8 } else { c }
}

priv fn eq_ci(raw: [u8], lo: u64, hi: u64, lit: [u8]) -> bool {
    let n = hi - lo
    if n != lit.len() { return false }
    let i: u64 = 0
    while i < n {
        if to_lower(raw[lo + i]) != lit[i] { return false }
        i += 1
    }
    true
}

priv fn parse_req(raw: [u8], start: u64, end: u64) -> ParsedReq {
    let bad = ParsedReq {
        ok: false, method_len: 0, target_len: 0, version_minor: 0,
        content_length: 0, body_offset: 0, host_len: 0, host_b3: 0, keep_alive: 0,
    }
    let hend: u64 = start
    let found = false
    while hend + 3 < end {
        if raw[hend] == 13u8 && raw[hend + 1] == 10u8 && raw[hend + 2] == 13u8 && raw[hend + 3] == 10u8 {
            found = true
            break
        }
        hend += 1
    }
    if !found { return bad }
    let rl_end: u64 = start
    while rl_end + 1 < hend && !(raw[rl_end] == 13u8 && raw[rl_end + 1] == 10u8) {
        rl_end += 1
    }
    let sp1: u64 = start
    while sp1 < rl_end && raw[sp1] != 32u8 { sp1 += 1 }
    if sp1 == start || sp1 >= rl_end { return bad }
    let sp2: u64 = sp1 + 1
    while sp2 < rl_end && raw[sp2] != 32u8 { sp2 += 1 }
    if sp2 <= sp1 + 1 || sp2 + 9 > rl_end { return bad }
    let vp: u64 = sp2 + 1
    if raw[vp] != 72u8 || raw[vp + 1] != 84u8 || raw[vp + 2] != 84u8 || raw[vp + 3] != 80u8
        || raw[vp + 4] != 47u8 || raw[vp + 5] != 49u8 || raw[vp + 6] != 46u8 {
        return bad
    }
    let minor: i64 = (raw[vp + 7] - 48u8).to_i64()
    let clen: i64 = 0
    let ka: i64 = if minor == 1 { 1 } else { 0 }
    let hlen: u64 = 0
    let hb3: u8 = 0
    let host_lit: [u8; 4] = b"host"
    let cl_lit: [u8; 14] = b"content-length"
    let conn_lit: [u8; 10] = b"connection"
    let close_lit: [u8; 5] = b"close"
    let ka_lit: [u8; 10] = b"keep-alive"
    let pos: u64 = rl_end + 2
    while pos < hend {
        let le: u64 = pos
        while le + 1 < hend && !(raw[le] == 13u8 && raw[le + 1] == 10u8) { le += 1 }
        if le + 1 >= hend { le = hend }
        let col: u64 = pos
        while col < le && raw[col] != 58u8 { col += 1 }
        if col < le {
            let vs: u64 = col + 1
            while vs < le && (raw[vs] == 32u8 || raw[vs] == 9u8) { vs += 1 }
            let ve: u64 = le
            while ve > vs && (raw[ve - 1] == 32u8 || raw[ve - 1] == 9u8) { ve -= 1 }
            if eq_ci(raw, pos, col, host_lit) {
                hlen = ve - vs
                hb3 = if hlen > 3 { raw[vs + 3] } else { 0u8 }
            } else if eq_ci(raw, pos, col, cl_lit) {
                let v: i64 = 0
                let k: u64 = vs
                while k < ve {
                    v = v * 10 + (raw[k] - 48u8).to_i64()
                    k += 1
                }
                clen = v
            } else if eq_ci(raw, pos, col, conn_lit) {
                if eq_ci(raw, vs, ve, close_lit) {
                    ka = 0
                } else if eq_ci(raw, vs, ve, ka_lit) {
                    ka = 1
                }
            }
        }
        pos = le + 2
    }
    ParsedReq {
        ok: true,
        method_len: sp1 - start,
        target_len: sp2 - sp1 - 1,
        version_minor: minor,
        content_length: clen,
        body_offset: (hend - start) + 4,
        host_len: hlen,
        host_b3: hb3,
        keep_alive: ka,
    }
}

@overflow(wrap)
priv fn run_loop(raw: [u8], offs: [u64], lens: [u64], n: i64) -> i64 {
    let acc: i64 = 1469598103934665603
    let i: i64 = 0
    while i < n {
        let idx = ((acc ^ i) & 15).to_u64()
        let off = offs[idx]
        let req = parse_req(raw, off, off + lens[idx])
        if !req.ok { return -1 }
        let step = req.method_len.to_i64() * 7
            + req.target_len.to_i64() * 11
            + req.version_minor * 13
            + req.content_length * 17
            + req.body_offset.to_i64() * 19
            + req.host_len.to_i64() * 23
            + req.host_b3.to_i64() * 29
            + req.keep_alive * 31
        acc = acc * 131 + step
        i += 1
    }
    acc
}

pub fn main() -> u8 {
    provide { std.sys.SystemEnv, std.sys.SystemStdio } {
        let args = std.os.args()
        let n: i64 = if args.len() > 0 { std.num.parse_i64(args[0]) ?? 200000 } else { 200000 }
        let corpus = std.bytes.Bytes.with_capacity(4096)
        let offs: Vec<u64> = Vec.with_capacity(16)
        let lens: Vec<u64> = Vec.with_capacity(16)
        for k in 0..16u64 {
            let start = corpus.len()
            let d: u8 = ((k >> 1) & 7).to_u8()
            if (k & 1) == 0 {
                corpus.push_str("GET /v1/kv/items?limit=50&cursor=abc HTTP/1.1\\r\\nHost: api")
                corpus.push_byte(48u8 + d)
                corpus.push_str(".rain.local\\r\\nUser-Agent: bench/1.0\\r\\nAccept: application/json\\r\\nX-Request-Id: req-000123\\r\\nConnection: keep-alive\\r\\n\\r\\n")
            } else {
                corpus.push_str("POST /v1/kv/put HTTP/1.1\\r\\nHost: api")
                corpus.push_byte(48u8 + d)
                corpus.push_str(".rain.local\\r\\nContent-Type: application/json\\r\\nContent-Length: 42\\r\\nConnection: keep-alive\\r\\n\\r\\n{\\"key\\":\\"alpha\\",\\"val\\":\\"0123456789abcdefgh\\"}")
            }
            offs.push(start)
            lens.push(corpus.len() - start)
        }
        let t0 = std.perf.now_ns()
        let acc = run_loop(corpus.view_of(), offs.view_of(), lens.view_of(), n)
        let dt_ns = std.perf.now_ns() - t0
        let _ = try std.sys.Stdio.write_out("${dt_ns / 1_000_000}.${(dt_ns % 1_000_000) / 1000}\\n$acc\\n")
        0
    }
}
"""

JSON_BLOOD = """namespace bench_json

@derive(std.Json)
priv struct Item {
    id: i64,
    name: str,
    active: bool,
    score: i64,
}

@derive(std.Json)
priv struct Batch {
    items: Vec<Item>,
}

priv fn build_payload() -> str {
    let out = std.bytes.Bytes.with_capacity(65536)
    out.push_str("{\\"items\\":[")
    for i in 0..1000i64 {
        if i > 0 { out.push_byte(',') }
        out.push_str("{\\"id\\":")
        out.push_i64(9007199254740000 + i)
        out.push_str(",\\"name\\":\\"node-")
        out.push_i64(i)
        out.push_str("\\",\\"active\\":true,\\"score\\":")
        out.push_i64((i * 17) & 1023)
        out.push_byte('}')
    }
    out.push_str("]}")
    out.to_str() ?? ""
}

pub fn main() -> u8 {
    provide { std.sys.SystemStdio } {
        let raw = build_payload()
        let raw_bytes: [u8] = raw
        let t0 = std.perf.now_ns()
        let checksum: i64 = 0
        for _ in 0..100u64 {
            let batch = try std.json.decode_bytes<Batch>(raw_bytes)
            match batch {
                .Ok(b) => {
                    for it in b.items {
                        checksum += (it.id & 65535) + it.score
                    }
                    let enc = std.json.encode(b)
                    checksum += enc.len().to_i64()
                }
                .Err(_) => {
                    return 2
                }
            }
        }
        let dt_ns = std.perf.now_ns() - t0
        let _ = try std.sys.Stdio.write_out("${dt_ns / 1_000_000}.${(dt_ns % 1_000_000) / 1000}\\n$checksum\\n")
        0
    }
}
"""

MUTEX_BLOOD = """namespace bench_mutex

@overflow(wrap)
priv fn mix(x: u64) -> u64 {
    let a = x + 0x9e3779b97f4a7c15
    let b = (a ^ (a >> 30)) * 0xbf58476d1ce4e5b9
    let c = (b ^ (b >> 27)) * 0x94d049bb133111eb
    c ^ (c >> 31)
}

@derive(Copy)
priv struct Counter { n: u64, acc: u64 }

priv fn worker(m: std.sync.Mutex<Counter>) {
    for _ in 0..20000u64 {
        m.with { mut c =>
            c.n += 1
            c.acc ^= mix(c.n)
        }
    }
}

priv fn run_mutex() -> u64 needs { std.tasks.Tasks } {
    let m = std.sync.Mutex.new<Counter>(Counter { n: 0, acc: 0 })
    scope {
        let jobs: Vec<std.tasks.Task<(), std.tasks.NoError>> = Vec.with_capacity(64)
        for _ in 0..64u64 {
            let job: std.tasks.Task<(), std.tasks.NoError> = fork { worker(m) }
            jobs.push_linear(move job)
        }
        for job in move jobs {
            let _ = std.tasks.Task.join(move job)
        }
    }
    let c = std.sync.Mutex.into_inner(move m)
    mix(c.acc ^ c.n)
}

pub fn main() -> u8 {
    provide { std.sys.SystemStdio, std.tasks.PoolTasks } {
        let t0 = std.perf.now_ns()
        let checksum = run_mutex()
        let dt_ns = std.perf.now_ns() - t0
        let _ = try std.sys.Stdio.write_out("${dt_ns / 1_000_000}.${(dt_ns % 1_000_000) / 1000}\\n${checksum.to_i64()}\\n")
        0
    }
}
"""


def make_tcp_blood_poll(clients: int, rounds: int) -> str:
    return f"""namespace bench_tcp_poll

const CLIENTS: u64 = {clients}
const ROUNDS: u64 = {rounds}
const LOOPBACK: u32 = 0x7f00_0001

priv struct ConnState {{
    fd: Option<std.os.Fd>,
    rounds: u64,
    phase: u8,
    off: u64,
    buf: std.bytes.Bytes,
    connecting: bool,
    t0_ns: u64,
}}

@derive(Copy)
priv struct TcpOut {{
    total: i64,
    p50_ns: i64,
    p99_ns: i64,
}}

priv fn make_empty_conn() -> ConnState {{
    ConnState {{
        fd: .None,
        rounds: 0,
        phase: 0,
        off: 0,
        buf: std.bytes.Bytes.with_capacity(32),
        connecting: false,
        t0_ns: 0,
    }}
}}

priv fn make_conn(move fd: std.os.Fd, connecting: bool, t0_ns: u64) -> ConnState {{
    ConnState {{
        fd: .Some(move fd),
        rounds: 0,
        phase: 0,
        off: 0,
        buf: std.bytes.Bytes.with_capacity(32),
        connecting,
        t0_ns,
    }}
}}

priv fn step_server(mut c: ConnState) -> bool needs {{ std.sys.Net }} fails {{ std.sys.IoError }} {{
    if c.fd is .Some(fd) {{
        let progress = true
        while progress && c.rounds < ROUNDS {{
            progress = false
            if c.phase == 0 {{
                let want = 16 - c.buf.len()
                let got = try {{ std.sys.Net.recv_upto(fd, mut c.buf, want)? }} catch {{
                    std.sys.IoError {{ kind: .WouldBlock, .. }} => {{ 0 }}
                    e => {{ fail e }}
                }}
                if got > 0 {{
                    if c.buf.len() == 16 {{
                        c.phase = 1
                        c.off = 0
                        progress = true
                    }}
                }}
            }} else {{
                let sent = try {{ std.sys.Net.send_from(fd, c.buf, c.off)? }} catch {{
                    std.sys.IoError {{ kind: .WouldBlock, .. }} => {{ 0 }}
                    e => {{ fail e }}
                }}
                if sent > 0 {{
                    c.off += sent
                    if c.off == 16 {{
                        c.rounds += 1
                        c.phase = 0
                        c.off = 0
                        c.buf.clear()
                        progress = true
                    }}
                }}
            }}
        }}
    }}
    c.rounds >= ROUNDS
}}

priv fn step_client(mut c: ConnState, msg: std.bytes.Bytes, mut total: i64) -> bool needs {{ std.sys.Net }} fails {{ std.sys.IoError }} {{
    if c.fd is .Some(fd) {{
        if c.connecting {{
            let ok_conn = try {{ std.sys.Net.connect_finish(fd)?; true }} catch {{
                std.sys.IoError {{ kind: .WouldBlock, .. }} => {{ false }}
                e => {{ fail e }}
            }}
            if !ok_conn {{ return false }}
            c.connecting = false
        }}
        let progress = true
        while progress && c.rounds < ROUNDS {{
            progress = false
            if c.phase == 0 {{
                let sent = try {{ std.sys.Net.send_from(fd, msg, c.off)? }} catch {{
                    std.sys.IoError {{ kind: .WouldBlock, .. }} => {{ 0 }}
                    e => {{ fail e }}
                }}
                if sent > 0 {{
                    c.off += sent
                    if c.off == 16 {{
                        c.phase = 1
                        c.off = 0
                        c.buf.clear()
                        progress = true
                    }}
                }}
            }} else {{
                let want = 16 - c.buf.len()
                let got = try {{ std.sys.Net.recv_upto(fd, mut c.buf, want)? }} catch {{
                    std.sys.IoError {{ kind: .WouldBlock, .. }} => {{ 0 }}
                    e => {{ fail e }}
                }}
                if got > 0 {{
                    if c.buf.len() == 16 {{
                        total += 16
                        c.rounds += 1
                        c.phase = 0
                        c.off = 0
                        c.buf.clear()
                        progress = true
                    }}
                }}
            }}
        }}
    }}
    c.rounds >= ROUNDS
}}

priv fn close_conn_in_place(mut poll: std.sys.Poller, mut c: ConnState) needs {{ std.sys.Poll, std.sys.Net }} {{
    let old = std.mem.replace(mut c.fd, .None)
    if move old is .Some(fd) {{
        let _ = try std.sys.Poll.deregister_fd(mut poll, fd.borrow())
        std.sys.Net.close_quiet(move fd)
    }}
}}

priv fn consume_conn(mut poll: std.sys.Poller, move c: ConnState) needs {{ std.sys.Poll, std.sys.Net }} {{
    let ConnState {{ fd, .. }} = move c
    if move fd is .Some(f) {{
        let _ = try std.sys.Poll.deregister_fd(mut poll, f.borrow())
        std.sys.Net.close_quiet(move f)
    }}
}}

priv fn run_tcp() -> TcpOut needs {{ std.sys.Net, std.sys.Poll }} fails {{ std.sys.IoError }} {{
    let addr = std.sys.SocketAddr.v4(std.sys.Ipv4Addr.from_bits(LOOPBACK), 0)
    let listener = std.sys.Net.listen(addr, std.sys.ListenOptions {{ backlog: 1024 }})?
    defer std.sys.Net.close_quiet(move listener)
    std.sys.Net.set_nonblocking(listener, true)?
    let port = std.sys.Net.local_port(listener)?
    let target = std.sys.SocketAddr.v4(std.sys.Ipv4Addr.from_bits(LOOPBACK), port)

    let poll = std.sys.Poll.open()?
    defer {{ let _ = try std.sys.Poll.close(mut poll) }}
    std.sys.Poll.register_fd(mut poll, listener.borrow(), std.sys.Token {{ raw: 0 }}, std.sys.Interest.of(.Readable))?

    let rw_edge = std.sys.Interest.of(.Readable).with(.Writable).with(.Edge)
    let srvs: Vec<ConnState> = Vec.new_linear()
    let clis: Vec<ConnState> = Vec.new_linear()
    let lats: Vec<i64> = Vec.with_capacity(CLIENTS)
    defer {{
        srvs.drain_with {{ move s => consume_conn(mut poll, move s) }}
        clis.drain_with {{ move c => consume_conn(mut poll, move c) }}
    }}
    for _ in 0..CLIENTS {{
        srvs.push_linear(make_empty_conn())
        clis.push_linear(make_empty_conn())
    }}

    let msg = std.bytes.Bytes.with_capacity(16)
    msg.push_str("0123456789abcdef")

    for i in 0..CLIENTS {{
        let ct0 = std.perf.now_ns()
        let st = std.sys.Net.connect_start(target)?
        let c = match move st {{
            .Connected(fd) => {{
                let reg = try std.sys.Poll.register_fd(mut poll, fd.borrow(), std.sys.Token {{ raw: 1000 + i }}, rw_edge)
                if reg is .Err(e) {{
                    std.sys.Net.close_quiet(move fd)
                    fail e
                }}
                make_conn(move fd, false, ct0)
            }}
            .InProgress(fd) => {{
                let reg = try std.sys.Poll.register_fd(mut poll, fd.borrow(), std.sys.Token {{ raw: 1000 + i }}, rw_edge)
                if reg is .Err(e) {{
                    std.sys.Net.close_quiet(move fd)
                    fail e
                }}
                make_conn(move fd, true, ct0)
            }}
        }}
        let prev = std.mem.replace(mut clis[i], move c)
        consume_conn(mut poll, move prev)
    }}

    let accepted: u64 = 0
    let srv_done: u64 = 0
    let cli_done: u64 = 0
    let total: i64 = 0
    let events: Vec<std.sys.PollEvent> = Vec.with_capacity(512)

    while cli_done < CLIENTS || srv_done < CLIENTS {{
        let _ = std.sys.Poll.wait(mut poll, mut events, .Some(5_000_000_000))?
        for ev in events {{
            let tok = ev.token.raw
            if tok == 0 {{
                while accepted < CLIENTS {{
                    let acc_res: Option<std.os.Fd> = try {{ .Some(std.sys.Net.accept_nonblocking(listener)?) }} catch {{
                        std.sys.IoError {{ kind: .WouldBlock, .. }} => {{ .None }}
                        e => {{ fail e }}
                    }}
                    if move acc_res is .Some(afd) {{
                        let idx = accepted
                        accepted += 1
                        let reg = try std.sys.Poll.register_fd(mut poll, afd.borrow(), std.sys.Token {{ raw: 10000 + idx }}, rw_edge)
                        if reg is .Err(e) {{
                            std.sys.Net.close_quiet(move afd)
                            fail e
                        }}
                        let s = make_conn(move afd, false, 0)
                        let old = std.mem.replace(mut srvs[idx], move s)
                        consume_conn(mut poll, move old)
                    }} else {{
                        break
                    }}
                }}
            }} else if tok >= 10000 {{
                let idx = tok - 10000
                let done = step_server(mut srvs[idx])?
                if done {{
                    close_conn_in_place(mut poll, mut srvs[idx])
                    srv_done += 1
                }}
            }} else if tok >= 1000 {{
                let idx = tok - 1000
                let done = step_client(mut clis[idx], msg, mut total)?
                if done {{
                    let lns = (std.perf.now_ns() - clis[idx].t0_ns).to_i64()
                    lats.push(lns)
                    close_conn_in_place(mut poll, mut clis[idx])
                    cli_done += 1
                }}
            }}
        }}
    }}

    lats.sort_unstable_by {{ a, b =>
        if a < b {{ Ordering.Less }} else if a > b {{ Ordering.Greater }} else {{ Ordering.Equal }}
    }}
    let n = lats.len()
    let p50 = if n > 0 {{ lats[n / 2] }} else {{ 0 }}
    let p99 = if n > 1 {{ lats[(n * 99) / 100] }} else {{ 0 }}
    TcpOut {{ total, p50_ns: p50, p99_ns: p99 }}
}}

pub fn main() -> u8 {{
    provide {{ std.sys.SystemStdio, std.sys.Net.Live, std.sys.Poll.Live }} {{
        let t0 = std.perf.now_ns()
        let res = try run_tcp()
        let dt_ns = std.perf.now_ns() - t0
        match res {{
            .Ok(o) => {{
                let _ = try std.sys.Stdio.write_out("${{dt_ns / 1_000_000}}.${{(dt_ns % 1_000_000) / 1000}}\\n${{o.total}}\\n${{o.p50_ns / 1_000_000}}.${{(o.p50_ns % 1_000_000) / 1000}}\\n${{o.p99_ns / 1_000_000}}.${{(o.p99_ns % 1_000_000) / 1000}}\\n")
                0
            }}
            .Err(_) => {{ 1 }}
        }}
    }}
}}
"""


def make_tcp_blood_pool(clients: int, rounds: int) -> str:
    return f"""namespace bench_tcp_pool

const CLIENTS: u64 = {clients}
const ROUNDS: u64 = {rounds}
const LOOPBACK: u32 = 0x7f00_0001

@derive(Copy)
priv struct ClientRes {{
    got: i64,
    dt_ns: i64,
}}

@derive(Copy)
priv struct TcpOut {{
    total: i64,
    p50_ns: i64,
    p99_ns: i64,
}}

priv fn recv_exact(fd: std.os.Fd, mut buf: std.bytes.Bytes, want: u64) -> bool needs {{ std.sys.Net }} fails {{ std.sys.IoError }} {{
    buf.clear()
    while buf.len() < want {{
        let got = std.sys.Net.recv_upto(fd, mut buf, want - buf.len())?
        if got == 0 {{ return false }}
    }}
    true
}}

priv fn serve_one(move fd: std.os.Fd) needs {{ std.sys.Net }} {{
    defer std.sys.Net.close_quiet(move fd)
    let buf = std.bytes.Bytes.with_capacity(64)
    for _ in 0..ROUNDS {{
        let ok = try {{ recv_exact(fd, mut buf, 16)? }} catch {{ _ => false }}
        if !ok {{ break }}
        let _ = try std.sys.Net.send(fd, buf.view_of())
    }}
}}

priv fn client_one(target: std.sys.SocketAddr) -> ClientRes needs {{ std.sys.Net }} {{
    let ct0 = std.perf.now_ns()
    let fd_res = try std.sys.Net.connect(target, .None)
    let .Ok(fd) = move fd_res else {{ return ClientRes {{ got: 0, dt_ns: 0 }} }}
    defer std.sys.Net.close_quiet(move fd)
    let buf = std.bytes.Bytes.with_capacity(64)
    let msg: [u8; 16] = b"0123456789abcdef"
    let got_bytes: i64 = 0
    for _ in 0..ROUNDS {{
        let s_res = try std.sys.Net.send(fd, msg)
        if s_res is .Err(_) {{ break }}
        let ok = try {{ recv_exact(fd, mut buf, 16)? }} catch {{ _ => false }}
        if !ok {{ break }}
        got_bytes += 16
    }}
    let dt = (std.perf.now_ns() - ct0).to_i64()
    ClientRes {{ got: got_bytes, dt_ns: dt }}
}}

priv fn run_tcp() -> TcpOut needs {{ std.sys.Net, std.tasks.Tasks }} fails {{ std.sys.IoError }} {{
    let addr = std.sys.SocketAddr.v4(std.sys.Ipv4Addr.from_bits(LOOPBACK), 0)
    let listener = std.sys.Net.listen(addr, std.sys.ListenOptions {{ backlog: 1024 }})?
    defer std.sys.Net.close_quiet(move listener)
    let port = std.sys.Net.local_port(listener)?
    let target = std.sys.SocketAddr.v4(std.sys.Ipv4Addr.from_bits(LOOPBACK), port)
    let ch = std.sync.Channel.new<std.os.Fd>(CLIENTS)
    defer std.sync.Channel.close_drain(move ch, {{ move fd => std.sys.Net.close_quiet(move fd) }})
    scope {{
        let clis: Vec<std.tasks.Task<ClientRes, std.tasks.NoError>> = Vec.with_capacity(CLIENTS)
        for _ in 0..CLIENTS {{
            let cj: std.tasks.Task<ClientRes, std.tasks.NoError> = fork {{ client_one(target) }}
            clis.push_linear(move cj)
        }}
        let srvs: Vec<std.tasks.Task<(), std.tasks.NoError>> = Vec.with_capacity(CLIENTS)
        for _ in 0..CLIENTS {{
            let c_res = try std.sys.Net.accept(listener)
            if move c_res is .Ok(cfd) {{
                let sent = ch.send(move cfd)
                match move sent {{
                    .Ok(_) => {{
                        let sj: std.tasks.Task<(), std.tasks.NoError> = fork {{
                            let r_res = try ch.recv()
                            if move r_res is .Ok(fd) {{
                                serve_one(move fd)
                            }}
                        }}
                        srvs.push_linear(move sj)
                    }}
                    .Err(.Full {{ item }}) => {{
                        std.sys.Net.close_quiet(move item)
                    }}
                    .Err(.Closed {{ item }}) => {{
                        std.sys.Net.close_quiet(move item)
                    }}
                }}
            }}
        }}
        let total: i64 = 0
        let lats: Vec<i64> = Vec.with_capacity(CLIENTS)
        for cj in move clis {{
            let r = cj.join_ok()
            total += r.got
            lats.push(r.dt_ns)
        }}
        for sj in move srvs {{
            let _ = std.tasks.Task.join(move sj)
        }}
        lats.sort_unstable_by {{ a, b =>
            if a < b {{ Ordering.Less }} else if a > b {{ Ordering.Greater }} else {{ Ordering.Equal }}
        }}
        let n = lats.len()
        let p50 = if n > 0 {{ lats[n / 2] }} else {{ 0 }}
        let p99 = if n > 1 {{ lats[(n * 99) / 100] }} else {{ 0 }}
        TcpOut {{ total, p50_ns: p50, p99_ns: p99 }}
    }}
}}

pub fn main() -> u8 {{
    provide {{ std.sys.SystemStdio, std.sys.Net.Live, std.tasks.PoolTasks }} {{
        let t0 = std.perf.now_ns()
        let res = try run_tcp()
        let dt_ns = std.perf.now_ns() - t0
        match res {{
            .Ok(o) => {{
                let _ = try std.sys.Stdio.write_out("${{dt_ns / 1_000_000}}.${{(dt_ns % 1_000_000) / 1000}}\\n${{o.total}}\\n${{o.p50_ns / 1_000_000}}.${{(o.p50_ns % 1_000_000) / 1000}}\\n${{o.p99_ns / 1_000_000}}.${{(o.p99_ns % 1_000_000) / 1000}}\\n")
                0
            }}
            .Err(_) => {{ 1 }}
        }}
    }}
}}
"""
