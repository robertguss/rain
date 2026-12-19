from dataclasses import dataclass, field
from typing import Any, Callable, Dict, List, Optional, Tuple


I64_MIN = -(1 << 63)
I64_MAX = (1 << 63) - 1
U64_MASK = (1 << 64) - 1


def i64_wrap(v: int) -> int:
    u = v & U64_MASK
    return u - (1 << 64) if u >= (1 << 63) else u


def i64_check(v: int) -> int:
    if v < I64_MIN or v > I64_MAX:
        raise RainTrap(91)
    return v


def i64_div_trunc(a: int, b: int) -> int:
    q = abs(a) // abs(b)
    return -q if (a < 0) ^ (b < 0) else q


def i64_rem_trunc(a: int, b: int) -> int:
    return a - i64_div_trunc(a, b) * b


class RainTrap(Exception):
    def __init__(self, code: int) -> None:
        super().__init__(f"trap({code})")
        self.code = code


class ReturnSignal(Exception):
    def __init__(self, val: Any) -> None:
        self.val = val


class YieldSignal(Exception):
    def __init__(self, val: Any) -> None:
        self.val = val


class BreakSignal(Exception):
    pass


class ContinueSignal(Exception):
    pass


@dataclass
class ResVal:
    is_ok: bool
    val: Any


@dataclass
class StructVal:
    name: str
    fields: Dict[str, Any]


@dataclass
class EnumVal:
    enum_name: str
    variant: str
    args: List[Any]


@dataclass
class ListVal:
    items: List[int]
    freed: bool = False


@dataclass
class BufVal:
    data: bytearray
    freed: bool = False


@dataclass
class SliceVal:
    data: bytes


@dataclass
class EvalResult:
    exit_code: int
    stdout: str


@dataclass
class Tok:
    kind: str
    text: str
    line: int
    col: int


KEYWORDS = {
    "module", "import", "pub", "value", "linear", "struct", "enum", "const",
    "fn", "let", "var", "if", "else", "while", "for", "in", "break",
    "continue", "match", "return", "try", "with", "close", "defer",
    "errdefer", "yield", "isolate", "read", "inout", "take", "ok", "err",
    "true", "false", "and", "or", "not",
}

MULTI_OPS = (
    "+%=", "-%=", "+=", "-=", "+%", "-%", "*%",
    "==", "!=", "<=", ">=", "<<", ">>", "->", "=>", "..",
)


def tokenize(src: str) -> List[Tok]:
    out: List[Tok] = []
    i = 0
    n = len(src)
    line = 1
    col = 1
    while i < n:
        ch = src[i]
        if ch == "\n":
            out.append(Tok("NL", "\n", line, col))
            i += 1
            line += 1
            col = 1
            continue
        if ch in " \t\r":
            i += 1
            col += 1
            continue
        if ch == '"':
            start_col = col
            i += 1
            col += 1
            chars: List[str] = []
            while i < n and src[i] != '"':
                if src[i] == "\\" and i + 1 < n:
                    esc = src[i + 1]
                    mp = {"n": "\n", "r": "\r", "t": "\t", '"': '"', "\\": "\\"}
                    chars.append(mp.get(esc, esc))
                    i += 2
                    col += 2
                else:
                    chars.append(src[i])
                    i += 1
                    col += 1
            if i >= n:
                raise SyntaxError(f"unterminated string at {line}:{start_col}")
            i += 1
            col += 1
            out.append(Tok("STR", "".join(chars), line, start_col))
            continue
        if ch.isdigit():
            start = i
            start_col = col
            if ch == "0" and i + 1 < n and src[i + 1] in "xX":
                i += 2
                col += 2
                while i < n and src[i] in "0123456789abcdefABCDEF_":
                    i += 1
                    col += 1
            else:
                while i < n and (src[i].isdigit() or src[i] == "_"):
                    i += 1
                    col += 1
            out.append(Tok("INT", src[start:i].replace("_", ""), line, start_col))
            continue
        if ch.isalpha() or ch == "_":
            start = i
            start_col = col
            while i < n and (src[i].isalnum() or src[i] == "_"):
                i += 1
                col += 1
            word = src[start:i]
            out.append(Tok(word if word in KEYWORDS else "ID", word, line, start_col))
            continue
        matched = False
        for op in MULTI_OPS:
            if src.startswith(op, i):
                out.append(Tok(op, op, line, col))
                i += len(op)
                col += len(op)
                matched = True
                break
        if matched:
            continue
        out.append(Tok(ch, ch, line, col))
        i += 1
        col += 1
    out.append(Tok("EOF", "", line, col))
    return out


class Parser:
    def __init__(self, tokens: List[Tok]) -> None:
        self.toks = tokens
        self.pos = 0

    def cur(self) -> Tok:
        return self.toks[self.pos]

    def peek(self, off: int = 1) -> Tok:
        idx = self.pos + off
        return self.toks[idx] if idx < len(self.toks) else self.toks[-1]

    def skip_nl(self) -> None:
        while self.cur().kind == "NL":
            self.pos += 1

    def eat(self, kind: str) -> Tok:
        t = self.cur()
        if t.kind != kind:
            raise SyntaxError(f"expected {kind}, got {t.kind} ({t.text!r}) at {t.line}:{t.col}")
        self.pos += 1
        return t

    def match(self, kind: str) -> bool:
        if self.cur().kind == kind:
            self.pos += 1
            return True
        return False

    def parse_program(self) -> Dict[str, Any]:
        structs: Dict[str, List[str]] = {}
        enums: Dict[str, Dict[str, int]] = {}
        fns: Dict[str, Dict[str, Any]] = {}
        self.skip_nl()
        if self.match("module"):
            self.eat("ID")
            self.skip_nl()
        while self.cur().kind != "EOF":
            self.skip_nl()
            if self.cur().kind == "EOF":
                break
            self.match("pub")
            if self.cur().kind in ("value", "linear"):
                self.pos += 1
            k = self.cur().kind
            if k == "struct":
                name, fields = self.parse_struct()
                structs[name] = fields
            elif k == "enum":
                name, variants = self.parse_enum()
                enums[name] = variants
            elif k == "fn":
                fn = self.parse_fn()
                fns[fn["name"]] = fn
            else:
                raise SyntaxError(f"unexpected top-level {k} at {self.cur().line}:{self.cur().col}")
            self.skip_nl()
        return {"structs": structs, "enums": enums, "fns": fns}

    def skip_type(self) -> None:
        if self.cur().kind in ("read", "inout", "take"):
            self.pos += 1
        if self.cur().kind == "ID":
            self.pos += 1
        if self.match("("):
            depth = 1
            while depth > 0:
                if self.cur().kind == "(":
                    depth += 1
                elif self.cur().kind == ")":
                    depth -= 1
                self.pos += 1

    def parse_struct(self) -> Tuple[str, List[str]]:
        self.eat("struct")
        name = self.eat("ID").text
        self.skip_nl()
        self.eat("{")
        fields: List[str] = []
        self.skip_nl()
        while self.cur().kind != "}":
            fname = self.eat("ID").text
            self.eat(":")
            self.skip_type()
            fields.append(fname)
            self.match(",")
            self.skip_nl()
        self.eat("}")
        return name, fields

    def parse_enum(self) -> Tuple[str, Dict[str, int]]:
        self.eat("enum")
        name = self.eat("ID").text
        self.skip_nl()
        self.eat("{")
        variants: Dict[str, int] = {}
        self.skip_nl()
        while self.cur().kind != "}":
            vname = self.eat("ID").text
            arity = 0
            if self.match("("):
                if self.cur().kind != ")":
                    while True:
                        self.skip_type()
                        arity += 1
                        if not self.match(","):
                            break
                self.eat(")")
            variants[vname] = arity
            self.match(",")
            self.skip_nl()
        self.eat("}")
        return name, variants

    def parse_fn(self) -> Dict[str, Any]:
        self.eat("fn")
        name = self.eat("ID").text
        self.eat("(")
        params: List[Tuple[str, str]] = []
        self.skip_nl()
        while self.cur().kind != ")":
            pname = self.eat("ID").text
            self.eat(":")
            mode = "read"
            if self.cur().kind in ("read", "inout", "take"):
                mode = self.cur().kind
                self.pos += 1
            self.skip_type()
            params.append((pname, mode))
            self.match(",")
            self.skip_nl()
        self.eat(")")
        if self.match("->"):
            self.skip_type()
        if self.match("with"):
            while self.cur().kind == "ID":
                self.pos += 1
                if not self.match(","):
                    break
        body = self.parse_block()
        return {"name": name, "params": params, "body": body}

    def parse_block(self) -> List[Tuple[Any, ...]]:
        self.skip_nl()
        self.eat("{")
        stmts: List[Tuple[Any, ...]] = []
        self.skip_nl()
        while self.cur().kind != "}":
            stmts.append(self.parse_stmt())
            self.skip_nl()
        self.eat("}")
        return stmts

    def parse_stmt(self) -> Tuple[Any, ...]:
        self.skip_nl()
        k = self.cur().kind
        if k in ("let", "var"):
            self.pos += 1
            if self.cur().kind == "ID" and self.peek().kind == "{":
                sname = self.eat("ID").text
                self.eat("{")
                binds: List[Tuple[str, str]] = []
                while self.cur().kind != "}":
                    fnm = self.eat("ID").text
                    self.eat(":")
                    bnm = self.eat("ID").text
                    binds.append((fnm, bnm))
                    self.match(",")
                self.eat("}")
                self.eat("=")
                expr = self.parse_rhs()
                return ("destruct", sname, binds, expr)
            name = self.eat("ID").text
            if self.match(":"):
                self.skip_type()
            self.eat("=")
            expr = self.parse_rhs()
            return ("bind", k == "var", name, expr)
        if k == "return":
            self.pos += 1
            if self.cur().kind in ("NL", "}", "EOF"):
                return ("return", ("unit",))
            return ("return", self.parse_rhs())
        if k == "yield":
            self.pos += 1
            return ("yield", self.parse_rhs())
        if k == "break":
            self.pos += 1
            return ("break",)
        if k == "continue":
            self.pos += 1
            return ("continue",)
        if k == "if":
            return self.parse_if()
        if k == "while":
            self.pos += 1
            cond = self.parse_expr()
            body = self.parse_block()
            return ("while", cond, body)
        if k == "for":
            self.pos += 1
            var_name = self.eat("ID").text
            self.eat("in")
            lo = self.parse_expr()
            self.eat("..")
            hi = self.parse_expr()
            body = self.parse_block()
            return ("for", var_name, lo, hi, body)
        if k == "match":
            return self.parse_match()
        if k == "with":
            self.pos += 1
            is_var = self.match("var")
            if not is_var:
                self.match("let")
            name = self.eat("ID").text
            self.eat("=")
            init = self.parse_rhs()
            body = self.parse_block()
            self.skip_nl()
            self.eat("close")
            closer = self.parse_expr()
            return ("with", name, init, body, closer)
        if k in ("defer", "errdefer"):
            self.pos += 1
            closer = self.parse_expr()
            return (k, closer)
        if k == "ID" and self.cur().text == "_" and self.peek().kind == "=":
            self.pos += 2
            return ("discard", self.parse_rhs())
        if k == "ID" and self.peek().kind in ("=", "+=", "-=", "+%=", "-%="):
            name = self.eat("ID").text
            op = self.cur().kind
            self.pos += 1
            rhs = self.parse_rhs()
            return ("assign", name, op, rhs)
        expr = self.parse_expr()
        return ("expr_stmt", expr)

    def parse_if(self) -> Tuple[Any, ...]:
        self.eat("if")
        cond = self.parse_expr()
        then_b = self.parse_block()
        else_b: List[Tuple[Any, ...]] = []
        self.skip_nl()
        if self.match("else"):
            self.skip_nl()
            if self.cur().kind == "if":
                else_b = [self.parse_if()]
            else:
                else_b = self.parse_block()
        return ("if", cond, then_b, else_b)

    def parse_match(self) -> Tuple[Any, ...]:
        self.eat("match")
        self.match("read")
        scrut = self.parse_expr()
        self.skip_nl()
        self.eat("{")
        arms: List[Tuple[Any, List[Tuple[Any, ...]]]] = []
        self.skip_nl()
        while self.cur().kind != "}":
            pat = self.parse_pat()
            self.eat("=>")
            body = self.parse_block()
            arms.append((pat, body))
            self.skip_nl()
        self.eat("}")
        return ("match", scrut, arms)

    def parse_pat(self) -> Tuple[Any, ...]:
        k = self.cur().kind
        if k in ("ok", "err"):
            self.pos += 1
            self.eat("(")
            inner = self.eat("ID").text
            self.eat(")")
            return ("res_pat", k == "ok", inner)
        if k == "INT":
            v = int(self.eat("INT").text, 0)
            return ("int_pat", v)
        if k == "-":
            self.pos += 1
            v = -int(self.eat("INT").text, 0)
            return ("int_pat", v)
        if k == "true":
            self.pos += 1
            return ("bool_pat", True)
        if k == "false":
            self.pos += 1
            return ("bool_pat", False)
        if k == "ID":
            first = self.eat("ID").text
            if first == "_":
                return ("wild",)
            if self.match("."):
                variant = self.eat("ID").text
                binds: List[str] = []
                if self.match("("):
                    if self.cur().kind != ")":
                        while True:
                            binds.append(self.eat("ID").text)
                            if not self.match(","):
                                break
                    self.eat(")")
                return ("enum_pat", first, variant, binds)
            return ("var_pat", first)
        raise SyntaxError(f"bad pattern {k} at {self.cur().line}:{self.cur().col}")

    def parse_rhs(self) -> Tuple[Any, ...]:
        if self.cur().kind == "isolate":
            self.pos += 1
            return ("isolate", self.parse_block())
        return self.parse_expr()

    def parse_expr(self) -> Tuple[Any, ...]:
        if self.match("try"):
            inner = self.parse_or()
            if self.match("else"):
                fallback = self.parse_expr()
                return ("try_else", inner, fallback)
            return ("try", inner)
        return self.parse_or()

    def parse_or(self) -> Tuple[Any, ...]:
        left = self.parse_and()
        while self.match("or"):
            left = ("bin", "or", left, self.parse_and())
        return left

    def parse_and(self) -> Tuple[Any, ...]:
        left = self.parse_cmp()
        while self.match("and"):
            left = ("bin", "and", left, self.parse_cmp())
        return left

    def parse_cmp(self) -> Tuple[Any, ...]:
        left = self.parse_bitor()
        while self.cur().kind in ("==", "!=", "<", "<=", ">", ">="):
            op = self.cur().kind
            self.pos += 1
            left = ("bin", op, left, self.parse_bitor())
        return left

    def parse_bitor(self) -> Tuple[Any, ...]:
        left = self.parse_bitxor()
        while self.match("|"):
            left = ("bin", "|", left, self.parse_bitxor())
        return left

    def parse_bitxor(self) -> Tuple[Any, ...]:
        left = self.parse_bitand()
        while self.match("^"):
            left = ("bin", "^", left, self.parse_bitand())
        return left

    def parse_bitand(self) -> Tuple[Any, ...]:
        left = self.parse_shift()
        while self.match("&"):
            left = ("bin", "&", left, self.parse_shift())
        return left

    def parse_shift(self) -> Tuple[Any, ...]:
        left = self.parse_add()
        while self.cur().kind in ("<<", ">>"):
            op = self.cur().kind
            self.pos += 1
            left = ("bin", op, left, self.parse_add())
        return left

    def parse_add(self) -> Tuple[Any, ...]:
        left = self.parse_mul()
        while self.cur().kind in ("+", "-", "+%", "-%"):
            op = self.cur().kind
            self.pos += 1
            left = ("bin", op, left, self.parse_mul())
        return left

    def parse_mul(self) -> Tuple[Any, ...]:
        left = self.parse_unary()
        while self.cur().kind in ("*", "*%", "/", "%"):
            op = self.cur().kind
            self.pos += 1
            left = ("bin", op, left, self.parse_unary())
        return left

    def parse_unary(self) -> Tuple[Any, ...]:
        if self.match("not"):
            return ("un", "not", self.parse_unary())
        if self.match("-"):
            return ("un", "-", self.parse_unary())
        if self.match("try"):
            return ("try", self.parse_unary())
        return self.parse_postfix()

    def parse_postfix(self) -> Tuple[Any, ...]:
        expr = self.parse_primary()
        while True:
            if self.match("."):
                fld = self.eat("ID").text
                if expr[0] == "var" and self.cur().kind == "(":
                    args = self.parse_args()
                    expr = ("enum_ctor", expr[1], fld, args)
                elif expr[0] == "var" and expr[1][0].isupper():
                    expr = ("enum_ctor", expr[1], fld, [])
                else:
                    expr = ("field", expr, fld)
            elif self.match("["):
                first = self.parse_expr()
                if self.match(".."):
                    second = self.parse_expr()
                    self.eat("]")
                    expr = ("subslice", expr, first, second)
                else:
                    self.eat("]")
                    expr = ("index", expr, first)
            elif self.cur().kind == "(" and expr[0] == "var":
                args = self.parse_args()
                expr = ("call", expr[1], args)
            else:
                break
        return expr

    def parse_args(self) -> List[Tuple[str, Tuple[Any, ...]]]:
        self.eat("(")
        args: List[Tuple[str, Tuple[Any, ...]]] = []
        if self.cur().kind != ")":
            while True:
                mode = "read"
                if self.cur().kind in ("read", "inout", "take"):
                    mode = self.cur().kind
                    self.pos += 1
                args.append((mode, self.parse_expr()))
                if not self.match(","):
                    break
        self.eat(")")
        return args

    def parse_primary(self) -> Tuple[Any, ...]:
        k = self.cur().kind
        if k == "INT":
            return ("int", int(self.eat("INT").text, 0))
        if k == "STR":
            return ("str", self.eat("STR").text)
        if k == "true":
            self.pos += 1
            return ("bool", True)
        if k == "false":
            self.pos += 1
            return ("bool", False)
        if k in ("ok", "err"):
            self.pos += 1
            self.eat("(")
            val = self.parse_expr()
            self.eat(")")
            return ("res_ctor", k == "ok", val)
        if k == "(":
            self.pos += 1
            if self.match(")"):
                return ("unit",)
            inner = self.parse_expr()
            self.eat(")")
            return inner
        if k == "ID":
            name = self.eat("ID").text
            if name[0].isupper() and self.cur().kind == "{":
                self.eat("{")
                fvals: List[Tuple[str, Tuple[Any, ...]]] = []
                self.skip_nl()
                while self.cur().kind != "}":
                    fnm = self.eat("ID").text
                    self.eat(":")
                    fexpr = self.parse_expr()
                    fvals.append((fnm, fexpr))
                    self.match(",")
                    self.skip_nl()
                self.eat("}")
                return ("struct_lit", name, fvals)
            return ("var", name)
        raise SyntaxError(f"unexpected {k} ({self.cur().text!r}) at {self.cur().line}:{self.cur().col}")


class Env:
    def __init__(self, parent: Optional["Env"] = None) -> None:
        self.parent = parent
        self.slots: Dict[str, Any] = {}

    def define(self, name: str, val: Any) -> None:
        self.slots[name] = val

    def get(self, name: str) -> Any:
        cur: Optional[Env] = self
        while cur is not None:
            if name in cur.slots:
                return cur.slots[name]
            cur = cur.parent
        raise KeyError(f"unbound variable {name}")

    def set(self, name: str, val: Any) -> None:
        cur: Optional[Env] = self
        while cur is not None:
            if name in cur.slots:
                cur.slots[name] = val
                return
            cur = cur.parent
        raise KeyError(f"unbound variable {name}")


class Evaluator:
    def __init__(self, prog: Dict[str, Any], mutate_op: Optional[Tuple[str, str]] = None) -> None:
        self.prog = prog
        self.mutate_op = mutate_op
        self.stdout_lines: List[str] = []
        self.steps = 0
        self.max_steps = 200_000

    def tick(self) -> None:
        self.steps += 1
        if self.steps > self.max_steps:
            raise RuntimeError("reference evaluator step limit exceeded")

    def run_main(self) -> EvalResult:
        try:
            res = self.call_fn("main", [])
        except RainTrap as trap:
            return EvalResult(exit_code=134, stdout="".join(self.stdout_lines))
        code = 0
        if isinstance(res, int) and not isinstance(res, bool):
            code = res & 0xFF
        elif isinstance(res, ResVal):
            code = 0 if res.is_ok else 1
        return EvalResult(exit_code=code, stdout="".join(self.stdout_lines))

    def call_fn(self, name: str, arg_vals: List[Any]) -> Any:
        fn = self.prog["fns"][name]
        env = Env()
        for (pname, _mode), aval in zip(fn["params"], arg_vals):
            env.define(pname, aval)
        try:
            self.exec_block(fn["body"], env, is_fn_root=True)
            return None
        except ReturnSignal as ret:
            return ret.val

    def run_cleanups(
        self,
        cleanups: List[Tuple[str, Tuple[Any, ...], Env, List[bool]]],
        is_err: bool,
    ) -> None:
        for kind, closer, cenv, armed in reversed(cleanups):
            if not armed[0]:
                continue
            if kind == "errdefer" and not is_err:
                continue
            armed[0] = False
            self.eval_expr(closer, cenv)

    def exec_block(
        self,
        stmts: List[Tuple[Any, ...]],
        parent: Env,
        is_fn_root: bool = False,
    ) -> None:
        env = parent if is_fn_root else Env(parent)
        cleanups: List[Tuple[str, Tuple[Any, ...], Env, List[bool]]] = []
        err_exit = False
        try:
            for st in stmts:
                self.tick()
                self.exec_stmt(st, env, cleanups)
        except ReturnSignal as ret:
            err_exit = isinstance(ret.val, ResVal) and not ret.val.is_ok
            self.run_cleanups(cleanups, err_exit)
            raise
        except RainTrap:
            self.run_cleanups(cleanups, True)
            raise
        except (BreakSignal, ContinueSignal, YieldSignal):
            self.run_cleanups(cleanups, False)
            raise
        self.run_cleanups(cleanups, False)

    def exec_stmt(
        self,
        st: Tuple[Any, ...],
        env: Env,
        cleanups: List[Tuple[str, Tuple[Any, ...], Env, List[bool]]],
    ) -> None:
        tag = st[0]
        if tag == "bind":
            _, _is_var, name, expr = st
            val = self.eval_expr(expr, env)
            env.define(name, val)
        elif tag == "destruct":
            _, _sname, binds, expr = st
            sv = self.eval_expr(expr, env)
            for fnm, bnm in binds:
                if bnm != "_":
                    env.define(bnm, sv.fields[fnm])
        elif tag == "assign":
            _, name, op, rhs = st
            rval = self.eval_expr(rhs, env)
            if op == "=":
                env.set(name, rval)
            else:
                cur = env.get(name)
                bop = op[:-1]
                env.set(name, self.eval_bin(bop, cur, rval))
        elif tag == "discard":
            self.eval_expr(st[1], env)
        elif tag == "expr_stmt":
            self.eval_expr(st[1], env)
        elif tag == "return":
            val = self.eval_expr(st[1], env)
            raise ReturnSignal(val)
        elif tag == "yield":
            val = self.eval_expr(st[1], env)
            raise YieldSignal(val)
        elif tag == "break":
            raise BreakSignal()
        elif tag == "continue":
            raise ContinueSignal()
        elif tag == "defer":
            cleanups.append(("defer", st[1], env, [True]))
        elif tag == "errdefer":
            cleanups.append(("errdefer", st[1], env, [True]))
        elif tag == "with":
            _, name, init, body, closer = st
            wenv = Env(env)
            wenv.define(name, self.eval_expr(init, env))
            armed = [True]
            try:
                self.exec_block(body, wenv, is_fn_root=True)
            finally:
                if armed[0]:
                    armed[0] = False
                    self.eval_expr(closer, wenv)
        elif tag == "if":
            _, cond, then_b, else_b = st
            if self.eval_expr(cond, env):
                self.exec_block(then_b, env)
            elif else_b:
                self.exec_block(else_b, env)
        elif tag == "while":
            _, cond, body = st
            while self.eval_expr(cond, env):
                self.tick()
                try:
                    self.exec_block(body, env)
                except BreakSignal:
                    break
                except ContinueSignal:
                    continue
        elif tag == "for":
            _, vname, lo_e, hi_e, body = st
            lo = self.eval_expr(lo_e, env)
            hi = self.eval_expr(hi_e, env)
            cur = lo
            while cur < hi:
                self.tick()
                fenv = Env(env)
                fenv.define(vname, cur)
                try:
                    self.exec_block(body, fenv, is_fn_root=True)
                except BreakSignal:
                    break
                except ContinueSignal:
                    pass
                cur = i64_wrap(cur + 1)
        elif tag == "match":
            _, scrut_e, arms = st
            sv = self.eval_expr(scrut_e, env)
            for pat, body in arms:
                menv = Env(env)
                if self.match_pat(pat, sv, menv):
                    self.exec_block(body, menv, is_fn_root=True)
                    break
        else:
            raise RuntimeError(f"unknown stmt {tag}")

    def match_pat(self, pat: Tuple[Any, ...], val: Any, env: Env) -> bool:
        pk = pat[0]
        if pk == "wild":
            return True
        if pk == "int_pat":
            return isinstance(val, int) and not isinstance(val, bool) and val == pat[1]
        if pk == "bool_pat":
            return isinstance(val, bool) and val == pat[1]
        if pk == "var_pat":
            if pat[1] != "_":
                env.define(pat[1], val)
            return True
        if pk == "res_pat":
            if isinstance(val, ResVal) and val.is_ok == pat[1]:
                if pat[2] != "_":
                    env.define(pat[2], val.val)
                return True
            return False
        if pk == "enum_pat":
            if isinstance(val, EnumVal) and val.enum_name == pat[1] and val.variant == pat[2]:
                for bnm, aval in zip(pat[3], val.args):
                    if bnm != "_":
                        env.define(bnm, aval)
                return True
            return False
        return False

    def eval_bin(self, op: str, a: Any, b: Any) -> Any:
        if self.mutate_op is not None and op == self.mutate_op[0]:
            op = self.mutate_op[1]
        if op == "+":
            return i64_check(a + b)
        if op == "-":
            return i64_check(a - b)
        if op == "*":
            return i64_check(a * b)
        if op == "+%":
            return i64_wrap(a + b)
        if op == "-%":
            return i64_wrap(a - b)
        if op == "*%":
            return i64_wrap(a * b)
        if op == "/":
            if b == 0 or (a == I64_MIN and b == -1):
                raise RainTrap(90)
            return i64_div_trunc(a, b)
        if op == "%":
            if b == 0 or (a == I64_MIN and b == -1):
                raise RainTrap(90)
            return i64_rem_trunc(a, b)
        if op == "&":
            return i64_wrap((a & U64_MASK) & (b & U64_MASK))
        if op == "|":
            return i64_wrap((a & U64_MASK) | (b & U64_MASK))
        if op == "^":
            return i64_wrap((a & U64_MASK) ^ (b & U64_MASK))
        if op == "<<":
            if b < 0 or b >= 64:
                return 0
            return i64_wrap((a & U64_MASK) << b)
        if op == ">>":
            if b < 0 or b >= 64:
                return -1 if a < 0 else 0
            return a >> b
        if op == "==":
            return a == b
        if op == "!=":
            return a != b
        if op == "<":
            return a < b
        if op == "<=":
            return a <= b
        if op == ">":
            return a > b
        if op == ">=":
            return a >= b
        raise RuntimeError(f"unknown binop {op}")

    def eval_expr(self, expr: Tuple[Any, ...], env: Env) -> Any:
        self.tick()
        tag = expr[0]
        if tag == "int":
            return expr[1]
        if tag == "str":
            return expr[1]
        if tag == "bool":
            return expr[1]
        if tag == "unit":
            return None
        if tag == "var":
            return env.get(expr[1])
        if tag == "res_ctor":
            return ResVal(expr[1], self.eval_expr(expr[2], env))
        if tag == "struct_lit":
            fmap = {fnm: self.eval_expr(fe, env) for fnm, fe in expr[2]}
            return StructVal(expr[1], fmap)
        if tag == "enum_ctor":
            vals = [self.eval_expr(ae, env) for _m, ae in expr[3]]
            return EnumVal(expr[1], expr[2], vals)
        if tag == "field":
            sv = self.eval_expr(expr[1], env)
            return sv.fields[expr[2]]
        if tag == "un":
            op, inner = expr[1], self.eval_expr(expr[2], env)
            if op == "not":
                return not inner
            if op == "-":
                if inner == I64_MIN:
                    raise RainTrap(91)
                return -inner
            raise RuntimeError(f"unknown unop {op}")
        if tag == "bin":
            op = expr[1]
            if op == "and":
                lv = self.eval_expr(expr[2], env)
                return False if not lv else bool(self.eval_expr(expr[3], env))
            if op == "or":
                lv = self.eval_expr(expr[2], env)
                return True if lv else bool(self.eval_expr(expr[3], env))
            return self.eval_bin(op, self.eval_expr(expr[2], env), self.eval_expr(expr[3], env))
        if tag == "try":
            rv = self.eval_expr(expr[1], env)
            if not rv.is_ok:
                raise ReturnSignal(rv)
            return rv.val
        if tag == "try_else":
            rv = self.eval_expr(expr[1], env)
            if rv.is_ok:
                return rv.val
            raise ReturnSignal(ResVal(False, self.eval_expr(expr[2], env)))
        if tag == "isolate":
            try:
                self.exec_block(expr[1], env)
                return ResVal(True, None)
            except YieldSignal as y:
                return ResVal(True, y.val)
            except RainTrap as tr:
                return ResVal(False, tr.code)
        if tag == "index":
            base = self.eval_expr(expr[1], env)
            idx = self.eval_expr(expr[2], env)
            if not isinstance(base, SliceVal) or idx < 0 or idx >= len(base.data):
                raise RainTrap(92)
            return base.data[idx]
        if tag == "subslice":
            base = self.eval_expr(expr[1], env)
            lo = self.eval_expr(expr[2], env)
            hi = self.eval_expr(expr[3], env)
            if not isinstance(base, SliceVal) or lo < 0 or hi < lo or hi > len(base.data):
                raise RainTrap(92)
            return SliceVal(base.data[lo:hi])
        if tag == "call":
            return self.eval_call(expr[1], expr[2], env)
        raise RuntimeError(f"unknown expr {tag}")

    def eval_call(
        self,
        name: str,
        raw_args: List[Tuple[str, Tuple[Any, ...]]],
        env: Env,
    ) -> Any:
        if name == "list_new":
            cap = self.eval_expr(raw_args[1][1], env)
            if cap < 0:
                return ResVal(False, 1)
            return ResVal(True, ListVal([]))
        if name == "print_int":
            v = self.eval_expr(raw_args[0][1], env)
            self.stdout_lines.append(f"{v}\n")
            return None
        if name == "panic":
            code = self.eval_expr(raw_args[0][1], env)
            raise RainTrap(code)
        if name == "div_checked":
            a = self.eval_expr(raw_args[0][1], env)
            b = self.eval_expr(raw_args[1][1], env)
            if b == 0 or (a == I64_MIN and b == -1):
                return ResVal(False, 1)
            return ResVal(True, i64_div_trunc(a, b))
        if name == "rem_checked":
            a = self.eval_expr(raw_args[0][1], env)
            b = self.eval_expr(raw_args[1][1], env)
            if b == 0 or (a == I64_MIN and b == -1):
                return ResVal(False, 1)
            return ResVal(True, i64_rem_trunc(a, b))
        if name == "list_free":
            lv = self.eval_expr(raw_args[0][1], env)
            lv.freed = True
            return None
        if name == "list_len":
            lv = self.eval_expr(raw_args[0][1], env)
            return len(lv.items)
        if name == "list_push":
            lv = self.eval_expr(raw_args[0][1], env)
            v = self.eval_expr(raw_args[1][1], env)
            lv.items.append(v)
            return ResVal(True, None)
        if name == "list_pop":
            lv = self.eval_expr(raw_args[0][1], env)
            if not lv.items:
                return ResVal(False, 1)
            return ResVal(True, lv.items.pop())
        if name == "list_get":
            lv = self.eval_expr(raw_args[0][1], env)
            idx = self.eval_expr(raw_args[1][1], env)
            if idx < 0 or idx >= len(lv.items):
                return ResVal(False, 1)
            return ResVal(True, lv.items[idx])
        if name == "list_set":
            lv = self.eval_expr(raw_args[0][1], env)
            idx = self.eval_expr(raw_args[1][1], env)
            val = self.eval_expr(raw_args[2][1], env)
            if idx < 0 or idx >= len(lv.items):
                return ResVal(False, 1)
            lv.items[idx] = val
            return ResVal(True, None)
        if name == "buf_new":
            cap = self.eval_expr(raw_args[0][1], env)
            if cap < 0:
                return ResVal(False, 1)
            return ResVal(True, BufVal(bytearray()))
        if name == "buf_free":
            bv = self.eval_expr(raw_args[0][1], env)
            bv.freed = True
            return None
        if name == "buf_len":
            bv = self.eval_expr(raw_args[0][1], env)
            return len(bv.data)
        if name == "buf_push_byte":
            bv = self.eval_expr(raw_args[0][1], env)
            v = self.eval_expr(raw_args[1][1], env)
            if v < 0 or v > 255:
                return ResVal(False, 1)
            bv.data.append(v)
            return ResVal(True, None)
        if name == "buf_slice":
            bv = self.eval_expr(raw_args[0][1], env)
            lo = self.eval_expr(raw_args[1][1], env)
            hi = self.eval_expr(raw_args[2][1], env)
            if lo < 0 or hi < lo or hi > len(bv.data):
                return ResVal(False, 1)
            return ResVal(True, SliceVal(bytes(bv.data[lo:hi])))
        if name == "slice_len":
            sv = self.eval_expr(raw_args[0][1], env)
            return len(sv.data)
        if name in self.prog["fns"]:
            fn = self.prog["fns"][name]
            vals = [self.eval_expr(ae, env) for _m, ae in raw_args]
            fn_env = Env()
            for (pname, _pm), aval in zip(fn["params"], vals):
                fn_env.define(pname, aval)
            ret_val: Any = None
            try:
                self.exec_block(fn["body"], fn_env, is_fn_root=True)
            except ReturnSignal as ret:
                ret_val = ret.val
            for (pname, pmode), (_am, aexpr) in zip(fn["params"], raw_args):
                if pmode == "inout" and aexpr[0] == "var":
                    env.set(aexpr[1], fn_env.get(pname))
            return ret_val
        raise RuntimeError(f"unknown function {name}")


def eval_rain_source(src: str, mutate_op: Optional[Tuple[str, str]] = None) -> EvalResult:
    toks = tokenize(src)
    prog = Parser(toks).parse_program()
    return Evaluator(prog, mutate_op=mutate_op).run_main()
