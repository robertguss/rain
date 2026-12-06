from dataclasses import dataclass, field
from typing import Dict, List, Optional, Set, Tuple


KEYWORDS = {
    "extern",
    "fn",
    "with",
    "let",
    "var",
    "when",
    "handle",
    "scope",
    "spawn",
    "lock",
    "return",
    "local",
    "cown",
    "channel",
    "send",
    "recv",
}


@dataclass(frozen=True)
class Token:
    kind: str
    value: str
    line: int


@dataclass(frozen=True)
class Diag:
    code: str
    message: str
    line: int


@dataclass
class Param:
    name: str
    ty: str
    is_local: bool
    is_cown: bool
    line: int


@dataclass
class FnDecl:
    name: str
    is_extern: bool
    params: List[Param]
    effects: Set[str]
    body: List["Stmt"]
    line: int


class Stmt:
    line: int


@dataclass
class LetStmt(Stmt):
    name: str
    is_local: bool
    is_cown: bool
    is_mut: bool
    call_name: Optional[str]
    call_args: List[str]
    line: int


@dataclass
class CallStmt(Stmt):
    callee: str
    args: List[str]
    line: int


@dataclass
class LockStmt(Stmt):
    target: str
    line: int


@dataclass
class WhenStmt(Stmt):
    cowns: List[str]
    body: List[Stmt]
    line: int


@dataclass
class HandleStmt(Stmt):
    effect: str
    handler: str
    body: List[Stmt]
    line: int


@dataclass
class ScopeStmt(Stmt):
    spawns: List["SpawnBlock"]
    line: int


@dataclass
class SpawnBlock:
    reads: List[str]
    writes: List[str]
    body: List[Stmt]
    line: int


@dataclass
class ReturnStmt(Stmt):
    target: str
    line: int


class ParseErr(Exception):
    pass


def tokenize(src: str) -> List[Token]:
    out: List[Token] = []
    i = 0
    line = 1
    n = len(src)
    while i < n:
        ch = src[i]
        if ch == "\n":
            line += 1
            i += 1
            continue
        if ch in " \t\r":
            i += 1
            continue
        if ch in "{}()[],:;=":
            out.append(Token(ch, ch, line))
            i += 1
            continue
        if ch.isdigit():
            s = i
            while i < n and src[i].isdigit():
                i += 1
            out.append(Token("INT", src[s:i], line))
            continue
        if ch.isalpha() or ch == "_":
            s = i
            while i < n and (src[i].isalnum() or src[i] == "_"):
                i += 1
            w = src[s:i]
            out.append(Token(w if w in KEYWORDS else "IDENT", w, line))
            continue
        raise ParseErr(f"line {line}: unexpected char '{ch}'")
    out.append(Token("EOF", "", line))
    return out


class Parser:
    def __init__(self, tokens: List[Token]):
        self.toks = tokens
        self.pos = 0

    def peek(self, off: int = 0) -> Token:
        return self.toks[min(self.pos + off, len(self.toks) - 1)]

    def adv(self) -> Token:
        t = self.toks[self.pos]
        self.pos += 1
        return t

    def expect(self, kind: str) -> Token:
        t = self.peek()
        if t.kind != kind:
            raise ParseErr(f"line {t.line}: expected '{kind}', got '{t.kind}' ({t.value})")
        return self.adv()

    def match(self, kind: str) -> bool:
        if self.peek().kind == kind:
            self.adv()
            return True
        return False

    def parse_program(self) -> List[FnDecl]:
        fns: List[FnDecl] = []
        while self.peek().kind != "EOF":
            fns.append(self.parse_fn())
        return fns

    def parse_fn(self) -> FnDecl:
        line = self.peek().line
        is_extern = self.match("extern")
        self.expect("fn")
        name = self.expect("IDENT").value
        self.expect("(")
        params: List[Param] = []
        if self.peek().kind != ")":
            params.append(self.parse_param())
            while self.match(","):
                if self.peek().kind == ")":
                    break
                params.append(self.parse_param())
        self.expect(")")
        effects: Set[str] = set()
        if self.match("with"):
            effects.add(self.expect("IDENT").value)
            while self.match(","):
                effects.add(self.expect("IDENT").value)
        body: List[Stmt] = []
        if is_extern:
            self.match(";")
        else:
            body = self.parse_block()
        return FnDecl(name=name, is_extern=is_extern, params=params, effects=effects, body=body, line=line)

    def parse_param(self) -> Param:
        line = self.peek().line
        name = self.expect("IDENT").value
        self.expect(":")
        is_local = self.match("local")
        is_cown = self.match("cown")
        ty = self.expect("IDENT").value
        return Param(name=name, ty=ty, is_local=is_local, is_cown=is_cown, line=line)

    def parse_block(self) -> List[Stmt]:
        self.expect("{")
        stmts: List[Stmt] = []
        while self.peek().kind != "}":
            stmts.append(self.parse_stmt())
        self.expect("}")
        return stmts

    def parse_ident_list(self) -> List[str]:
        items: List[str] = []
        self.expect("(")
        if self.peek().kind != ")":
            items.append(self.expect("IDENT").value)
            while self.match(","):
                if self.peek().kind == ")":
                    break
                items.append(self.expect("IDENT").value)
        self.expect(")")
        return items

    def parse_stmt(self) -> Stmt:
        t = self.peek()
        if t.kind in ("let", "var"):
            is_mut = self.adv().kind == "var"
            is_local = self.match("local")
            is_cown = self.match("cown")
            name = self.expect("IDENT").value
            self.expect("=")
            callee = self.expect("IDENT").value
            args = self.parse_ident_list() if self.peek().kind == "(" else []
            self.match(";")
            return LetStmt(
                name=name,
                is_local=is_local,
                is_cown=is_cown,
                is_mut=is_mut,
                call_name=callee if args or callee != "0" else None,
                call_args=args,
                line=t.line,
            )
        if t.kind == "when":
            self.adv()
            cowns = self.parse_ident_list()
            body = self.parse_block()
            return WhenStmt(cowns=cowns, body=body, line=t.line)
        if t.kind == "handle":
            self.adv()
            effect = self.expect("IDENT").value
            self.expect("with")
            handler = self.expect("IDENT").value
            body = self.parse_block()
            return HandleStmt(effect=effect, handler=handler, body=body, line=t.line)
        if t.kind == "scope":
            self.adv()
            self.expect("{")
            spawns: List[SpawnBlock] = []
            while self.peek().kind != "}":
                spawns.append(self.parse_spawn())
            self.expect("}")
            return ScopeStmt(spawns=spawns, line=t.line)
        if t.kind == "lock":
            self.adv()
            self.expect("(")
            target = self.expect("IDENT").value
            self.expect(")")
            self.match(";")
            return LockStmt(target=target, line=t.line)
        if t.kind == "return":
            self.adv()
            target = self.expect("IDENT").value
            self.match(";")
            return ReturnStmt(target=target, line=t.line)
        callee = self.expect("IDENT").value
        args = self.parse_ident_list()
        self.match(";")
        return CallStmt(callee=callee, args=args, line=t.line)

    def parse_spawn(self) -> SpawnBlock:
        line = self.peek().line
        self.expect("spawn")
        reads: List[str] = []
        writes: List[str] = []
        if self.match("["):
            while self.peek().kind != "]":
                if self.match("var"):
                    writes.append(self.expect("IDENT").value)
                else:
                    reads.append(self.expect("IDENT").value)
                self.match(",")
            self.expect("]")
        body = self.parse_block()
        return SpawnBlock(reads=reads, writes=writes, body=body, line=line)


@dataclass
class VarInfo:
    is_local: bool
    is_cown: bool
    is_mut: bool
    from_scope: bool = False


class ConcurrencyChecker:
    def __init__(self, fns: List[FnDecl]):
        self.fns: Dict[str, FnDecl] = {f.name: f for f in fns}
        self.errors: List[Diag] = []

    def err(self, code: str, msg: str, line: int) -> None:
        self.errors.append(Diag(code=code, message=msg, line=line))

    def check(self) -> List[Diag]:
        for f in self.fns.values():
            if not f.is_extern:
                env: Dict[str, VarInfo] = {}
                for p in f.params:
                    env[p.name] = VarInfo(is_local=p.is_local, is_cown=p.is_cown, is_mut=False)
                self.check_stmts(f.body, env, set(f.effects), in_when=False, outer_vars=set())
        return self.errors

    def check_call(self, callee: str, args: List[str], env: Dict[str, VarInfo], allowed_effs: Set[str], in_when: bool, outer_vars: Set[str], line: int) -> None:
        fn = self.fns.get(callee)
        if fn is None:
            self.err("C401", f"unknown function '{callee}'", line)
            return
        missing = fn.effects - allowed_effs
        if missing:
            self.err("C201", f"call '{callee}' requires unhandled effect(s) {sorted(missing)}", line)
        for a in args:
            info = env.get(a)
            if info is None:
                self.err("C402", f"unknown variable '{a}'", line)
                continue
            if in_when and info.is_local:
                self.err("C102", f"when-behaviour cannot capture local borrow '{a}'", line)
            if in_when and a in outer_vars and not info.is_cown:
                self.err("C102", f"when-behaviour cannot capture non-cown outer variable '{a}'", line)

    def check_stmts(self, stmts: List[Stmt], env: Dict[str, VarInfo], allowed_effs: Set[str], in_when: bool, outer_vars: Set[str]) -> None:
        for st in stmts:
            if isinstance(st, LetStmt):
                if st.call_name and st.call_name in self.fns:
                    self.check_call(st.call_name, st.call_args, env, allowed_effs, in_when, outer_vars, st.line)
                env[st.name] = VarInfo(is_local=st.is_local, is_cown=st.is_cown, is_mut=st.is_mut)
            elif isinstance(st, CallStmt):
                self.check_call(st.callee, st.args, env, allowed_effs, in_when, outer_vars, st.line)
            elif isinstance(st, LockStmt):
                if in_when:
                    self.err("C103", f"cannot call blocking lock('{st.target}') inside deadlock-free when-behaviour", st.line)
            elif isinstance(st, WhenStmt):
                seen: Set[str] = set()
                for c in st.cowns:
                    if c in seen:
                        self.err("C101", f"duplicate cown '{c}' in when(...) causes mutable aliasing", st.line)
                    seen.add(c)
                    info = env.get(c)
                    if info is None:
                        self.err("C402", f"unknown cown '{c}'", st.line)
                    elif not info.is_cown:
                        self.err("C104", f"when(...) target '{c}' must be a cown", st.line)
                inner_env = dict(env)
                outer = set(env.keys()) - set(st.cowns)
                self.check_stmts(st.body, inner_env, allowed_effs, in_when=True, outer_vars=outer)
            elif isinstance(st, HandleStmt):
                self.check_stmts(st.body, dict(env), allowed_effs | {st.effect}, in_when=in_when, outer_vars=outer_vars)
            elif isinstance(st, ScopeStmt):
                all_reads: Set[str] = set()
                all_writes: Set[str] = set()
                for sp in st.spawns:
                    for w in sp.writes:
                        if w in all_writes or w in all_reads:
                            self.err("C301", f"data race in scope: '{w}' captured mutably alongside another spawn", sp.line)
                        all_writes.add(w)
                    for r in sp.reads:
                        if r in all_writes:
                            self.err("C301", f"data race in scope: '{r}' read while mutably captured by sibling spawn", sp.line)
                        all_reads.add(r)
                    sp_env = dict(env)
                    self.check_stmts(sp.body, sp_env, allowed_effs, in_when=False, outer_vars=set())
            elif isinstance(st, ReturnStmt):
                info = env.get(st.target)
                if info is None:
                    self.err("C402", f"unknown return variable '{st.target}'", st.line)
                elif info.is_local:
                    self.err("C302", f"cannot return local value '{st.target}'", st.line)


def check_conc(source: str) -> List[Diag]:
    return ConcurrencyChecker(Parser(tokenize(source)).parse_program()).check()
