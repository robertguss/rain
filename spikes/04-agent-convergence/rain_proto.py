from dataclasses import dataclass, field
import json
import os
import pathlib
import sys
import time
from typing import Dict, List, Optional, Set, Tuple


KEYWORDS = {
    "value",
    "linear",
    "arena",
    "struct",
    "extern",
    "fn",
    "let",
    "var",
    "if",
    "else",
    "return",
    "try",
    "with",
    "close",
    "when",
    "handle",
    "scope",
    "spawn",
    "lock",
    "read",
    "inout",
    "take",
    "ok",
    "err",
    "true",
    "false",
}

FREE_PRIMITIVES = {"Int", "Bool", "Unit"}
OWNED_PRIMITIVES = {"Bytes", "Str"}


@dataclass(frozen=True)
class Token:
    kind: str
    value: str
    line: int


@dataclass(frozen=True)
class Diag:
    code: str
    line: int
    message: str
    fix_hint: str


@dataclass
class TypeRef:
    name: str
    args: List["TypeRef"] = field(default_factory=list)
    mode: Optional[str] = None
    region: Optional[str] = None


@dataclass
class FieldDef:
    name: str
    ty: TypeRef
    line: int


@dataclass
class StructDef:
    name: str
    kind: str
    regions: List[str]
    fields: List[FieldDef]
    line: int


@dataclass
class ParamDef:
    name: str
    mode: Optional[str]
    region: Optional[str]
    ty: TypeRef
    line: int


@dataclass
class FnDef:
    name: str
    is_extern: bool
    regions: List[str]
    params: List[ParamDef]
    ret: TypeRef
    effects: Set[str]
    body: List["Stmt"]
    line: int


@dataclass
class Program:
    structs: List[StructDef]
    fns: List[FnDef]


class Expr:
    line: int


@dataclass
class IntLit(Expr):
    value: int
    line: int


@dataclass
class BoolLit(Expr):
    value: bool
    line: int


@dataclass
class VarExpr(Expr):
    name: str
    line: int


@dataclass
class FieldAccess(Expr):
    base: Expr
    field_name: str
    line: int


@dataclass
class CallArg:
    mode: Optional[str]
    expr: Expr
    line: int


@dataclass
class CallExpr(Expr):
    callee: str
    args: List[CallArg]
    line: int


@dataclass
class StructLit(Expr):
    name: str
    fields: List[Tuple[str, Expr]]
    line: int


@dataclass
class TryExpr(Expr):
    inner: Expr
    line: int


@dataclass
class ResultExpr(Expr):
    tag: str
    inner: Expr
    line: int


class Stmt:
    line: int


@dataclass
class LetStmt(Stmt):
    mutable: bool
    name: str
    expr: Expr
    line: int


@dataclass
class AssignStmt(Stmt):
    target: str
    expr: Expr
    line: int


@dataclass
class ReturnStmt(Stmt):
    expr: Expr
    line: int


@dataclass
class ExprStmt(Stmt):
    expr: Expr
    line: int


@dataclass
class IfStmt(Stmt):
    cond: Expr
    then_body: List[Stmt]
    else_body: List[Stmt]
    line: int


@dataclass
class WithStmt(Stmt):
    name: str
    expr: Expr
    body: List[Stmt]
    close_callee: str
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
class SpawnBlock:
    reads: List[str]
    writes: List[str]
    body: List[Stmt]
    line: int


@dataclass
class ScopeStmt(Stmt):
    spawns: List[SpawnBlock]
    line: int


@dataclass
class LockStmt(Stmt):
    target: str
    line: int


class ParseErr(Exception):
    def __init__(self, line: int, message: str, hint: str):
        super().__init__(message)
        self.diag = Diag(code="R001", line=line, message=message, fix_hint=hint)


def tokenize(source: str) -> List[Token]:
    tokens: List[Token] = []
    i = 0
    line = 1
    n = len(source)
    while i < n:
        ch = source[i]
        if ch == "\n":
            line += 1
            i += 1
            continue
        if ch in " \t\r":
            i += 1
            continue
        if ch == "-" and i + 1 < n and source[i + 1] == ">":
            tokens.append(Token("ARROW", "->", line))
            i += 2
            continue
        if ch in "{}()[],:;.=":
            tokens.append(Token(ch, ch, line))
            i += 1
            continue
        if ch.isdigit():
            s = i
            while i < n and source[i].isdigit():
                i += 1
            tokens.append(Token("INT", source[s:i], line))
            continue
        if ch.isalpha() or ch == "_":
            s = i
            while i < n and (source[i].isalnum() or source[i] == "_"):
                i += 1
            w = source[s:i]
            tokens.append(Token(w if w in KEYWORDS else "IDENT", w, line))
            continue
        raise ParseErr(line, f"unexpected character '{ch}'", "remove unsupported punctuation or comments; Rain files have zero comments")
    tokens.append(Token("EOF", "", line))
    return tokens


class Parser:
    def __init__(self, tokens: List[Token]):
        self.tokens = tokens
        self.pos = 0

    def peek(self, off: int = 0) -> Token:
        return self.tokens[min(self.pos + off, len(self.tokens) - 1)]

    def adv(self) -> Token:
        t = self.tokens[self.pos]
        self.pos += 1
        return t

    def expect(self, kind: str, hint: str = "check syntax against GUIDE.md") -> Token:
        t = self.peek()
        if t.kind != kind:
            raise ParseErr(t.line, f"expected '{kind}', got '{t.kind}' ({t.value})", hint)
        return self.adv()

    def match(self, kind: str) -> bool:
        if self.peek().kind == kind:
            self.adv()
            return True
        return False

    def parse_program(self) -> Program:
        structs: List[StructDef] = []
        fns: List[FnDef] = []
        while self.peek().kind != "EOF":
            k = self.peek().kind
            if k in ("value", "linear", "arena", "struct"):
                structs.append(self.parse_struct())
            elif k in ("extern", "fn"):
                fns.append(self.parse_fn())
            else:
                t = self.peek()
                raise ParseErr(t.line, f"unexpected top-level token '{t.value}'", "top-level items must be struct, value struct, linear struct, arena struct, fn, or extern fn")
        return Program(structs=structs, fns=fns)

    def parse_region_list(self) -> List[str]:
        out: List[str] = []
        if self.match("["):
            if self.peek().kind != "]":
                out.append(self.expect("IDENT").value)
                while self.match(","):
                    out.append(self.expect("IDENT").value)
            self.expect("]")
        return out

    def parse_mode_and_region(self) -> Tuple[Optional[str], Optional[str]]:
        mode = None
        reg = None
        if self.peek().kind in ("read", "inout", "take"):
            mode = self.adv().kind
            if self.match("["):
                reg = self.expect("IDENT").value
                self.expect("]")
        return mode, reg

    def parse_struct(self) -> StructDef:
        line = self.peek().line
        kind = "owned"
        if self.peek().kind in ("value", "linear", "arena"):
            kind = self.adv().kind
        self.expect("struct")
        name = self.expect("IDENT").value
        regions = self.parse_region_list()
        self.expect("{")
        fields: List[FieldDef] = []
        while self.peek().kind != "}":
            fl = self.peek().line
            fn = self.expect("IDENT").value
            self.expect(":")
            ft = self.parse_type()
            fields.append(FieldDef(name=fn, ty=ft, line=fl))
            self.match(",")
        self.expect("}")
        return StructDef(name=name, kind=kind, regions=regions, fields=fields, line=line)

    def parse_type(self) -> TypeRef:
        mode, reg = self.parse_mode_and_region()
        name = self.expect("IDENT").value
        args: List[TypeRef] = []
        if self.match("("):
            if self.peek().kind != ")":
                args.append(self.parse_type())
                while self.match(","):
                    args.append(self.parse_type())
            self.expect(")")
        return TypeRef(name=name, args=args, mode=mode, region=reg)

    def parse_fn(self) -> FnDef:
        line = self.peek().line
        is_extern = self.match("extern")
        self.expect("fn")
        name = self.expect("IDENT").value
        regions = self.parse_region_list()
        self.expect("(")
        params: List[ParamDef] = []
        if self.peek().kind != ")":
            params.append(self.parse_param())
            while self.match(","):
                if self.peek().kind == ")":
                    break
                params.append(self.parse_param())
        self.expect(")")
        self.expect("ARROW", "every fn requires '-> ReturnType'")
        ret = self.parse_type()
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
        return FnDef(
            name=name,
            is_extern=is_extern,
            regions=regions,
            params=params,
            ret=ret,
            effects=effects,
            body=body,
            line=line,
        )

    def parse_param(self) -> ParamDef:
        line = self.peek().line
        name = self.expect("IDENT").value
        self.expect(":")
        mode, reg = self.parse_mode_and_region()
        ty = self.parse_type()
        return ParamDef(name=name, mode=mode, region=reg, ty=ty, line=line)

    def parse_block(self) -> List[Stmt]:
        self.expect("{")
        stmts: List[Stmt] = []
        while self.peek().kind != "}":
            stmts.append(self.parse_stmt())
        self.expect("}")
        return stmts

    def parse_stmt(self) -> Stmt:
        t = self.peek()
        if t.kind in ("let", "var"):
            mut = self.adv().kind == "var"
            name = self.expect("IDENT").value
            self.expect("=")
            expr = self.parse_expr()
            self.match(";")
            return LetStmt(mutable=mut, name=name, expr=expr, line=t.line)
        if t.kind == "return":
            self.adv()
            expr = self.parse_expr()
            self.match(";")
            return ReturnStmt(expr=expr, line=t.line)
        if t.kind == "if":
            self.adv()
            cond = self.parse_expr(allow_struct_lit=False)
            then_b = self.parse_block()
            else_b: List[Stmt] = []
            if self.match("else"):
                else_b = self.parse_block()
            return IfStmt(cond=cond, then_body=then_b, else_body=else_b, line=t.line)
        if t.kind == "with":
            self.adv()
            name = self.expect("IDENT").value
            self.expect("=")
            expr = self.parse_expr(allow_struct_lit=False)
            body = self.parse_block()
            self.expect("close", "every with block must end with 'close close_fn(var)'")
            close_fn = self.expect("IDENT").value
            self.expect("(")
            arg = self.expect("IDENT").value
            if arg != name:
                raise ParseErr(t.line, f"close must consume '{name}', got '{arg}'", f"change close argument to '{name}'")
            self.expect(")")
            self.match(";")
            return WithStmt(name=name, expr=expr, body=body, close_callee=close_fn, line=t.line)
        if t.kind == "when":
            self.adv()
            self.expect("(")
            cowns = [self.expect("IDENT").value]
            while self.match(","):
                cowns.append(self.expect("IDENT").value)
            self.expect(")")
            body = self.parse_block()
            return WhenStmt(cowns=cowns, body=body, line=t.line)
        if t.kind == "handle":
            self.adv()
            eff = self.expect("IDENT").value
            self.expect("with")
            handler = self.expect("IDENT").value
            body = self.parse_block()
            return HandleStmt(effect=eff, handler=handler, body=body, line=t.line)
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
        if t.kind == "IDENT" and self.peek(1).kind == "=":
            target = self.adv().value
            self.expect("=")
            expr = self.parse_expr()
            self.match(";")
            return AssignStmt(target=target, expr=expr, line=t.line)
        expr = self.parse_expr()
        self.match(";")
        return ExprStmt(expr=expr, line=t.line)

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

    def parse_expr(self, allow_struct_lit: bool = True) -> Expr:
        t = self.peek()
        if t.kind == "try":
            self.adv()
            return TryExpr(inner=self.parse_expr(allow_struct_lit=allow_struct_lit), line=t.line)
        if t.kind in ("ok", "err"):
            tag = self.adv().kind
            self.expect("(")
            inner = self.parse_expr(allow_struct_lit=True)
            self.expect(")")
            return ResultExpr(tag=tag, inner=inner, line=t.line)
        expr = self.parse_primary(allow_struct_lit=allow_struct_lit)
        while self.match("."):
            fn = self.expect("IDENT").value
            expr = FieldAccess(base=expr, field_name=fn, line=t.line)
        return expr

    def parse_primary(self, allow_struct_lit: bool = True) -> Expr:
        t = self.peek()
        if t.kind == "INT":
            self.adv()
            return IntLit(value=int(t.value), line=t.line)
        if t.kind in ("true", "false"):
            self.adv()
            return BoolLit(value=(t.kind == "true"), line=t.line)
        if t.kind == "IDENT":
            name = self.adv().value
            if self.peek().kind == "(":
                self.adv()
                args: List[CallArg] = []
                if self.peek().kind != ")":
                    args.append(self.parse_call_arg())
                    while self.match(","):
                        if self.peek().kind == ")":
                            break
                        args.append(self.parse_call_arg())
                self.expect(")")
                return CallExpr(callee=name, args=args, line=t.line)
            if allow_struct_lit and self.peek().kind == "{":
                self.adv()
                fields: List[Tuple[str, Expr]] = []
                while self.peek().kind != "}":
                    fn = self.expect("IDENT").value
                    self.expect(":")
                    fv = self.parse_expr(allow_struct_lit=True)
                    fields.append((fn, fv))
                    self.match(",")
                self.expect("}")
                return StructLit(name=name, fields=fields, line=t.line)
            return VarExpr(name=name, line=t.line)
        raise ParseErr(t.line, f"unexpected expression token '{t.kind}' ({t.value})", "expected literal, variable, call, or struct literal")

    def parse_call_arg(self) -> CallArg:
        line = self.peek().line
        mode = None
        if self.peek().kind in ("read", "inout", "take"):
            mode = self.adv().kind
        expr = self.parse_expr(allow_struct_lit=True)
        return CallArg(mode=mode, expr=expr, line=line)


def type_key(ty: TypeRef) -> str:
    if not ty.args:
        return ty.name
    return f"{ty.name}({', '.join(type_key(a) for a in ty.args)})"


def subst_type(ty: TypeRef, mapping: Dict[str, str]) -> TypeRef:
    if not ty.args and ty.name in mapping:
        return TypeRef(mapping[ty.name])
    return TypeRef(
        ty.name,
        [subst_type(a, mapping) for a in ty.args],
        mode=ty.mode,
        region=mapping.get(ty.region, ty.region) if ty.region else None,
    )


def root_var(expr: Expr) -> Optional[str]:
    if isinstance(expr, VarExpr):
        return expr.name
    if isinstance(expr, FieldAccess):
        return root_var(expr.base)
    return None


@dataclass
class Binding:
    ty: TypeRef
    mutable: bool
    is_linear: bool
    is_free: bool
    origin_region: str
    param_mode: Optional[str] = None
    moved: bool = False
    moved_line: int = 0
    pointer_borrows_from: Set[str] = field(default_factory=set)
    handle_refs_from: Set[str] = field(default_factory=set)


class UnifiedChecker:
    def __init__(self, prog: Program):
        self.prog = prog
        self.structs: Dict[str, StructDef] = {}
        self.fns: Dict[str, FnDef] = {}
        self.errors: List[Diag] = []

    def err(self, code: str, line: int, msg: str, hint: str) -> None:
        self.errors.append(Diag(code=code, line=line, message=msg, fix_hint=hint))

    def check(self) -> List[Diag]:
        for s in self.prog.structs:
            self.structs[s.name] = s
        for f in self.prog.fns:
            self.fns[f.name] = f
        for s in self.prog.structs:
            self.check_struct(s)
        for f in self.prog.fns:
            if not f.is_extern:
                self.check_fn(f)
        return self.errors

    def extract_regions(self, ty: TypeRef) -> Set[str]:
        out: Set[str] = set()
        if ty.region:
            out.add(ty.region)
        if ty.name in ("Slice", "Handle") and len(ty.args) >= 1:
            if ty.name == "Slice" and len(ty.args) == 1:
                out.add(ty.args[0].name)
                return out
            if ty.name == "Handle" and len(ty.args) == 2:
                out.add(ty.args[1].name)
                return out
        s = self.structs.get(ty.name)
        if s is not None and s.regions:
            for a in ty.args[: len(s.regions)]:
                out.add(a.name)
            return out
        for a in ty.args:
            out |= self.extract_regions(a)
        return out

    def is_linear_type(self, ty: TypeRef) -> bool:
        if ty.name in ("Slice", "Handle", "Cown"):
            return False
        if ty.name == "Arena":
            return True
        if ty.name == "Result" and ty.args:
            return self.is_linear_type(ty.args[0])
        s = self.structs.get(ty.name)
        if s is None:
            return False
        if s.kind == "linear":
            return True
        return any(self.is_linear_type(f.ty) for f in s.fields)

    def is_free_type(self, ty: TypeRef) -> bool:
        if ty.name in FREE_PRIMITIVES or ty.name in ("Slice", "Handle", "Cown"):
            return True
        if ty.name in OWNED_PRIMITIVES or ty.name == "Arena":
            return False
        if ty.name == "Result" and ty.args:
            return all(self.is_free_type(a) for a in ty.args)
        s = self.structs.get(ty.name)
        if s is None:
            return False
        if s.kind == "linear":
            return False
        if s.kind == "value" or s.regions:
            return all(self.is_free_type(f.ty) for f in s.fields)
        return False

    def check_struct(self, s: StructDef) -> None:
        declared = set(s.regions)
        for f in s.fields:
            for r in self.extract_regions(f.ty):
                if r not in declared:
                    self.err(
                        "R101",
                        f.line,
                        f"struct '{s.name}' field '{f.name}' references undeclared region '{r}'",
                        f"declare region parameter '[{r}]' on struct '{s.name}'",
                    )

    def contains_pointer_view(self, ty: TypeRef) -> bool:
        if ty.name == "Slice":
            return True
        if ty.name == "Handle":
            return False
        if ty.name == "Result" and ty.args:
            return any(self.contains_pointer_view(a) for a in ty.args)
        s = self.structs.get(ty.name)
        if s is not None:
            return any(self.contains_pointer_view(f.ty) for f in s.fields)
        return False

    def contains_handle_ref(self, ty: TypeRef) -> bool:
        if ty.name == "Handle":
            return True
        if ty.name == "Result" and ty.args:
            return any(self.contains_handle_ref(a) for a in ty.args)
        s = self.structs.get(ty.name)
        if s is not None:
            return any(self.contains_handle_ref(f.ty) for f in s.fields)
        return False

    def clone_env(self, env: Dict[str, Binding]) -> Dict[str, Binding]:
        return {
            k: Binding(
                ty=b.ty,
                mutable=b.mutable,
                is_linear=b.is_linear,
                is_free=b.is_free,
                origin_region=b.origin_region,
                param_mode=b.param_mode,
                moved=b.moved,
                moved_line=b.moved_line,
                pointer_borrows_from=set(b.pointer_borrows_from),
                handle_refs_from=set(b.handle_refs_from),
            )
            for k, b in env.items()
        }

    def active_pointer_borrowers_of(self, env: Dict[str, Binding], target: str) -> List[str]:
        return [k for k, b in env.items() if not b.moved and target in b.pointer_borrows_from]

    def active_any_refs_of(self, env: Dict[str, Binding], target: str) -> List[str]:
        return [
            k
            for k, b in env.items()
            if not b.moved and (target in b.pointer_borrows_from or target in b.handle_refs_from)
        ]

    def check_fn(self, fn: FnDef) -> None:
        fn_regions = set(fn.regions)
        for r in self.extract_regions(fn.ret):
            if r not in fn_regions:
                self.err("R102", fn.line, f"return type of '{fn.name}' uses undeclared region '{r}'", f"add '[{r}]' to fn '{fn.name}'")
        env: Dict[str, Binding] = {}
        for p in fn.params:
            mode = p.mode or "take"
            if p.region and p.region not in fn_regions:
                self.err("R102", p.line, f"param '{p.name}' uses undeclared region '{p.region}'", f"add '[{p.region}]' to fn '{fn.name}'")
            for r in self.extract_regions(p.ty):
                if r not in fn_regions:
                    self.err("R102", p.line, f"param '{p.name}' type uses undeclared region '{r}'", f"add '[{r}]' to fn '{fn.name}'")
            origin = p.region or f"@param_{p.name}"
            env[p.name] = Binding(
                ty=p.ty,
                mutable=(mode == "inout"),
                is_linear=(mode == "take") and self.is_linear_type(p.ty),
                is_free=(mode == "take") and self.is_free_type(p.ty),
                origin_region=origin,
                param_mode=mode,
            )
        returned = self.check_block(
            fn.body,
            env,
            fn.ret,
            fn_regions,
            set(fn.effects),
            set(),
            in_when=False,
            outer_for_when=set(),
        )
        if not returned:
            self.check_unconsumed(env, fn.line, "function exit", set())

    def check_unconsumed(self, env: Dict[str, Binding], line: int, ctx: str, managed: Set[str]) -> None:
        for name, b in env.items():
            if b.is_linear and not b.moved and name not in managed:
                self.err(
                    "R201",
                    line,
                    f"linear resource '{name}' not consumed before {ctx}",
                    f"consume '{name}' via take or wrap creation in 'with {name} = ... {{ ... }} close close_fn({name})'",
                )

    def check_block(
        self,
        stmts: List[Stmt],
        env: Dict[str, Binding],
        ret_ty: TypeRef,
        fn_regions: Set[str],
        effs: Set[str],
        managed: Set[str],
        in_when: bool,
        outer_for_when: Set[str],
    ) -> bool:
        returned = False
        for st in stmts:
            if returned:
                break
            if isinstance(st, LetStmt):
                ty, ptr_deps, hdl_deps = self.check_expr(st.expr, env, ret_ty, fn_regions, effs, managed, in_when, outer_for_when, None)
                env[st.name] = Binding(
                    ty=ty,
                    mutable=st.mutable,
                    is_linear=self.is_linear_type(ty),
                    is_free=self.is_free_type(ty),
                    origin_region=f"@var_{st.name}",
                    pointer_borrows_from=ptr_deps,
                    handle_refs_from=hdl_deps,
                )
            elif isinstance(st, AssignStmt):
                b = env.get(st.target)
                if b is None:
                    self.err("R301", st.line, f"unknown variable '{st.target}'", f"declare 'var {st.target} = ...' first")
                    continue
                if not b.mutable:
                    self.err("R302", st.line, f"cannot assign to immutable '{st.target}'", f"declare '{st.target}' with 'var'")
                borrowers = self.active_any_refs_of(env, st.target)
                if borrowers:
                    self.err("R103", st.line, f"cannot reassign '{st.target}' while referenced by {borrowers}", "finish using views/handles before overwriting owner")
                if b.is_linear and not b.moved:
                    self.err("R202", st.line, f"cannot overwrite unconsumed linear '{st.target}'", f"consume '{st.target}' before reassigning")
                ty, ptr_deps, hdl_deps = self.check_expr(st.expr, env, ret_ty, fn_regions, effs, managed, in_when, outer_for_when, None)
                b.ty = ty
                b.moved = False
                b.is_linear = self.is_linear_type(ty)
                b.is_free = self.is_free_type(ty)
                b.pointer_borrows_from = ptr_deps
                b.handle_refs_from = hdl_deps
            elif isinstance(st, ReturnStmt):
                ty, _, _ = self.check_expr(st.expr, env, ret_ty, fn_regions, effs, managed, in_when, outer_for_when, "take")
                used_regs = self.extract_regions(ty)
                allowed_ret = self.extract_regions(ret_ty)
                escaped = {r for r in used_regs if r.startswith("@") or r not in allowed_ret}
                if escaped:
                    self.err(
                        "R105",
                        st.line,
                        f"cannot return value referencing local region(s) {sorted(escaped)}",
                        "return an owned value, or tie the return region to an input 'read[r]'/'inout[r]' parameter",
                    )
                elif type_key(ty) != type_key(ret_ty):
                    self.err(
                        "R303",
                        st.line,
                        f"return type mismatch: expected {type_key(ret_ty)}, got {type_key(ty)}",
                        f"return a value of type {type_key(ret_ty)}",
                    )
                self.check_unconsumed(env, st.line, "return", managed)
                returned = True
            elif isinstance(st, ExprStmt):
                ty, _, _ = self.check_expr(st.expr, env, ret_ty, fn_regions, effs, managed, in_when, outer_for_when, None)
                if self.is_linear_type(ty):
                    self.err("R201", st.line, "discarded linear expression result", "bind to a variable or wrap in 'with ... close'")
            elif isinstance(st, IfStmt):
                cty, _, _ = self.check_expr(st.cond, env, ret_ty, fn_regions, effs, managed, in_when, outer_for_when, "read")
                if cty.name != "Bool":
                    self.err("R304", st.line, f"if condition must be Bool, got {type_key(cty)}", "use a Bool expression")
                tenv = self.clone_env(env)
                eenv = self.clone_env(env)
                tret = self.check_block(st.then_body, tenv, ret_ty, fn_regions, effs, managed, in_when, outer_for_when)
                eret = self.check_block(st.else_body, eenv, ret_ty, fn_regions, effs, managed, in_when, outer_for_when) if st.else_body else False
                for name in list(env.keys()):
                    tb = tenv[name]
                    eb = eenv[name]
                    if not tret and not eret:
                        if env[name].is_linear and tb.moved != eb.moved:
                            self.err("R203", st.line, f"linear '{name}' consumed inconsistently across if/else", f"consume '{name}' in both branches or neither")
                        env[name].moved = tb.moved or eb.moved
                    elif tret and not eret:
                        env[name] = eb
                    elif eret and not tret:
                        env[name] = tb
                if tret and eret:
                    returned = True
            elif isinstance(st, WithStmt):
                ty, ptr_deps, hdl_deps = self.check_expr(st.expr, env, ret_ty, fn_regions, effs, managed, in_when, outer_for_when, None)
                inner_env = self.clone_env(env)
                inner_env[st.name] = Binding(
                    ty=ty,
                    mutable=True,
                    is_linear=self.is_linear_type(ty),
                    is_free=self.is_free_type(ty),
                    origin_region=f"@var_{st.name}",
                    pointer_borrows_from=ptr_deps,
                    handle_refs_from=hdl_deps,
                )
                cfn = self.fns.get(st.close_callee)
                if cfn is None or len(cfn.params) != 1 or (cfn.params[0].mode or "take") != "take":
                    self.err("R204", st.line, f"invalid close fn '{st.close_callee}'", "close fn must take 1 'take' parameter")
                body_ret = self.check_block(
                    st.body,
                    inner_env,
                    ret_ty,
                    fn_regions,
                    effs,
                    managed | {st.name},
                    in_when,
                    outer_for_when,
                )
                if inner_env[st.name].moved:
                    self.err("R205", st.line, f"with-managed '{st.name}' was already consumed inside block", f"do not pass 'take {st.name}' inside its own with block")
                for k in list(env.keys()):
                    env[k] = inner_env[k]
                if body_ret:
                    returned = True
            elif isinstance(st, WhenStmt):
                seen: Set[str] = set()
                for c in st.cowns:
                    if c in seen:
                        self.err("R401", st.line, f"duplicate cown '{c}' in when(...) causes mutable aliasing", "pass distinct cown variables to when(...)")
                    seen.add(c)
                    b = env.get(c)
                    if b is None:
                        self.err("R301", st.line, f"unknown cown '{c}'", "declare the Cown variable first")
                    elif b.ty.name != "Cown":
                        self.err("R401", st.line, f"when target '{c}' must be Cown(T), got {type_key(b.ty)}", "wrap shared state in Cown(T)")
                inner_env = self.clone_env(env)
                for c in st.cowns:
                    if c in inner_env and inner_env[c].ty.name == "Cown" and inner_env[c].ty.args:
                        inner_ty = inner_env[c].ty.args[0]
                        inner_env[c] = Binding(
                            ty=inner_ty,
                            mutable=True,
                            is_linear=False,
                            is_free=self.is_free_type(inner_ty),
                            origin_region=f"@cown_{c}",
                            param_mode="inout",
                        )
                outer_set = set(env.keys()) - set(st.cowns)
                self.check_block(st.body, inner_env, ret_ty, fn_regions, effs, managed, in_when=True, outer_for_when=outer_set)
            elif isinstance(st, HandleStmt):
                self.check_block(st.body, self.clone_env(env), ret_ty, fn_regions, effs | {st.effect}, managed, in_when, outer_for_when)
            elif isinstance(st, ScopeStmt):
                all_reads: Set[str] = set()
                all_writes: Set[str] = set()
                for sp in st.spawns:
                    for w in sp.writes:
                        if w in all_writes or w in all_reads:
                            self.err("R404", sp.line, f"scope data race: '{w}' captured mutably alongside sibling spawn", "capture disjoint variables or wrap shared state in Cown(T)")
                        all_writes.add(w)
                    for r in sp.reads:
                        if r in all_writes:
                            self.err("R404", sp.line, f"scope data race: '{r}' read while mutably captured by sibling spawn", "remove mutable capture or use Cown(T)")
                        all_reads.add(r)
                    self.check_block(sp.body, self.clone_env(env), ret_ty, fn_regions, effs, managed, in_when=False, outer_for_when=set())
            elif isinstance(st, LockStmt):
                if in_when:
                    self.err("R403", st.line, f"blocking lock('{st.target}') forbidden inside deadlock-free when(...)", "list all needed Cowns in when(a, b) instead of locking mid-body")
        return returned

    def unify_regions(self, param_ty: TypeRef, arg_ty: TypeRef, reg_map: Dict[str, str], line: int, callee: str) -> None:
        if param_ty.name == "Any":
            return
        if param_ty.name != arg_ty.name or len(param_ty.args) != len(arg_ty.args):
            self.err("R303", line, f"call '{callee}' type mismatch: expected {type_key(param_ty)}, got {type_key(arg_ty)}", "pass an argument of the matching type")
            return
        if param_ty.name in ("Slice", "Handle") and param_ty.args:
            r_idx = 0 if param_ty.name == "Slice" else 1
            if param_ty.name == "Handle" and len(param_ty.args) == 2:
                if type_key(param_ty.args[0]) != type_key(arg_ty.args[0]):
                    self.err("R303", line, f"handle element mismatch in '{callee}'", "use Handle of matching element type")
            pr = param_ty.args[r_idx].name
            ar = arg_ty.args[r_idx].name
            if pr in reg_map:
                if reg_map[pr] != ar:
                    self.err(
                        "R109",
                        line,
                        f"region mismatch in '{callee}': handle/view from '{ar}' used where '{reg_map[pr]}' is required (wrong arena/buffer)",
                        "pass a handle or view created from the same arena/buffer",
                    )
            else:
                reg_map[pr] = ar
            return
        s = self.structs.get(param_ty.name)
        if s is not None and s.regions:
            for pa, aa in zip(param_ty.args, arg_ty.args):
                if pa.name in reg_map and reg_map[pa.name] != aa.name:
                    self.err("R109", line, f"region mismatch in '{callee}': '{aa.name}' != '{reg_map[pa.name]}'", "ensure region-branded values originate from the same owner")
                else:
                    reg_map[pa.name] = aa.name
            return
        for pa, aa in zip(param_ty.args, arg_ty.args):
            self.unify_regions(pa, aa, reg_map, line, callee)

    def check_expr(
        self,
        expr: Expr,
        env: Dict[str, Binding],
        ret_ty: TypeRef,
        fn_regions: Set[str],
        effs: Set[str],
        managed: Set[str],
        in_when: bool,
        outer_for_when: Set[str],
        expect_mode: Optional[str],
    ) -> Tuple[TypeRef, Set[str], Set[str]]:
        if isinstance(expr, IntLit):
            return TypeRef("Int"), set(), set()
        if isinstance(expr, BoolLit):
            return TypeRef("Bool"), set(), set()
        if isinstance(expr, VarExpr):
            b = env.get(expr.name)
            if b is None:
                self.err("R301", expr.line, f"unknown variable '{expr.name}'", f"declare '{expr.name}' before use")
                return TypeRef("Unit"), set(), set()
            if in_when and expr.name in outer_for_when:
                if (not b.is_free) or b.mutable or self.extract_regions(b.ty):
                    self.err("R402", expr.line, f"when(...) cannot capture outer variable '{expr.name}'", f"wrap '{expr.name}' in a Cown and list it in when(...)")
            if b.moved:
                self.err("R206", expr.line, f"use of moved value '{expr.name}' (moved at line {b.moved_line})", "borrow with 'read'/'inout' instead of moving, or avoid second use")
            if expect_mode == "read":
                return b.ty, ({expr.name} | b.pointer_borrows_from), ({expr.name} | b.handle_refs_from)
            if expect_mode == "inout":
                if not b.mutable and b.param_mode != "inout":
                    self.err("R302", expr.line, f"cannot pass immutable '{expr.name}' as inout", f"declare '{expr.name}' with 'var' or take as 'inout'")
                borrowers = self.active_pointer_borrowers_of(env, expr.name)
                if borrowers:
                    self.err("R104", expr.line, f"cannot borrow '{expr.name}' as inout while pointer-borrowed by {borrowers}", f"finish using pointer view(s) {borrowers} before mutating '{expr.name}'")
                return b.ty, ({expr.name} | b.pointer_borrows_from), ({expr.name} | b.handle_refs_from)
            if b.param_mode in ("read", "inout") and not b.is_free:
                if expect_mode == "take":
                    self.err("R106", expr.line, f"cannot move borrowed parameter '{expr.name}'", "change parameter mode to 'take' or pass by 'read'")
                return b.ty, ({expr.name} | b.pointer_borrows_from), ({expr.name} | b.handle_refs_from)
            if not b.is_free:
                refs = self.active_any_refs_of(env, expr.name)
                if refs:
                    self.err("R106", expr.line, f"cannot move '{expr.name}' while referenced by {refs}", "finish using views/handles before moving owner")
                b.moved = True
                b.moved_line = expr.line
            return b.ty, set(b.pointer_borrows_from), set(b.handle_refs_from)
        if isinstance(expr, FieldAccess):
            bty, pdeps, hdeps = self.check_expr(expr.base, env, ret_ty, fn_regions, effs, managed, in_when, outer_for_when, "read")
            s = self.structs.get(bty.name)
            if s is None:
                self.err("R305", expr.line, f"type '{type_key(bty)}' has no fields", "access fields only on struct values")
                return TypeRef("Unit"), set(), set()
            mapping = {r: a.name for r, a in zip(s.regions, bty.args)}
            for f in s.fields:
                if f.name == expr.field_name:
                    ft = subst_type(f.ty, mapping)
                    return (
                        ft,
                        (pdeps if self.contains_pointer_view(ft) else set()),
                        (hdeps if self.contains_handle_ref(ft) else set()),
                    )
            self.err("R305", expr.line, f"struct '{s.name}' has no field '{expr.field_name}'", f"valid fields: {[f.name for f in s.fields]}")
            return TypeRef("Unit"), set(), set()
        if isinstance(expr, TryExpr):
            ity, pdeps, hdeps = self.check_expr(expr.inner, env, ret_ty, fn_regions, effs, managed, in_when, outer_for_when, "take")
            if ity.name != "Result" or len(ity.args) != 2:
                self.err("R306", expr.line, f"try expects Result(T, E), got {type_key(ity)}", "apply try only to Result expressions")
                return TypeRef("Unit"), set(), set()
            if ret_ty.name != "Result":
                self.err("R306", expr.line, "try used in function not returning Result", "change return type to Result(T, E)")
            self.check_unconsumed(env, expr.line, "try early error return", managed)
            ok_ty = ity.args[0]
            return (
                ok_ty,
                (pdeps if self.contains_pointer_view(ok_ty) else set()),
                (hdeps if self.contains_handle_ref(ok_ty) else set()),
            )
        if isinstance(expr, ResultExpr):
            ity, pdeps, hdeps = self.check_expr(expr.inner, env, ret_ty, fn_regions, effs, managed, in_when, outer_for_when, "take")
            if ret_ty.name != "Result" or len(ret_ty.args) != 2:
                self.err("R306", expr.line, f"{expr.tag}(...) used when return type is {type_key(ret_ty)}", "change return type to Result(T, E)")
                return TypeRef("Result", [ity, TypeRef("Unit")]), pdeps, hdeps
            expected = ret_ty.args[0] if expr.tag == "ok" else ret_ty.args[1]
            if expr.tag == "ok":
                reg_map: Dict[str, str] = {}
                self.unify_regions(expected, ity, reg_map, expr.line, "ok")
                out_ok = subst_type(expected, reg_map)
                return TypeRef("Result", [out_ok, ret_ty.args[1]]), pdeps, hdeps
            if type_key(ity) != type_key(expected):
                self.err("R303", expr.line, f"err payload mismatch: expected {type_key(expected)}, got {type_key(ity)}", f"pass {type_key(expected)}")
            return ret_ty, set(), set()
        if isinstance(expr, StructLit):
            s = self.structs.get(expr.name)
            if s is None:
                self.err("R307", expr.line, f"unknown struct '{expr.name}'", "declare struct before constructing it")
                return TypeRef("Unit"), set(), set()
            reg_map: Dict[str, str] = {}
            pdeps_all: Set[str] = set()
            hdeps_all: Set[str] = set()
            fmap = {f.name: f.ty for f in s.fields}
            for fname, fexpr in expr.fields:
                exp_ty = fmap.get(fname)
                if exp_ty is None:
                    self.err("R305", expr.line, f"unknown field '{fname}' on '{s.name}'", f"valid fields: {list(fmap.keys())}")
                    continue
                fty, fp, fh = self.check_expr(fexpr, env, ret_ty, fn_regions, effs, managed, in_when, outer_for_when, "take")
                self.unify_regions(exp_ty, fty, reg_map, expr.line, s.name)
                pdeps_all |= fp
                hdeps_all |= fh
            inferred_args = [TypeRef(reg_map.get(r, r)) for r in s.regions]
            out_ty = TypeRef(s.name, inferred_args)
            return (
                out_ty,
                (pdeps_all if self.contains_pointer_view(out_ty) else set()),
                (hdeps_all if self.contains_handle_ref(out_ty) else set()),
            )
        if isinstance(expr, CallExpr):
            fn = self.fns.get(expr.callee)
            if fn is None:
                self.err("R308", expr.line, f"unknown function '{expr.callee}'", "check function name or extern declaration")
                return TypeRef("Unit"), set(), set()
            missing_effs = fn.effects - effs
            if missing_effs:
                self.err(
                    "R501",
                    expr.line,
                    f"call '{expr.callee}' requires unhandled effect(s) {sorted(missing_effs)}",
                    f"add 'with {', '.join(sorted(missing_effs))}' to caller, wrap in 'handle', or use a checked/panic-free alternative",
                )
            if len(expr.args) != len(fn.params):
                self.err("R309", expr.line, f"call '{expr.callee}' expects {len(fn.params)} args, got {len(expr.args)}", "fix argument count")
                return fn.ret, set(), set()
            seen_reads: Set[str] = set()
            seen_writes: Set[str] = set()
            reg_map: Dict[str, str] = {}
            pdeps_all: Set[str] = set()
            hdeps_all: Set[str] = set()
            for arg, param in zip(expr.args, fn.params):
                pmode = param.mode or "take"
                if arg.mode is not None and arg.mode != pmode:
                    self.err("R310", arg.line, f"arg mode '{arg.mode}' != param '{param.name}' mode '{pmode}'", f"pass argument with '{pmode}'")
                rv = root_var(arg.expr)
                if rv is not None:
                    if pmode == "inout":
                        if rv in seen_writes or rv in seen_reads:
                            self.err("R107", arg.line, f"aliasing conflict on '{rv}' in call '{expr.callee}'", "do not pass overlapping inout/read paths to the same call")
                        seen_writes.add(rv)
                    elif pmode == "read":
                        if rv in seen_writes:
                            self.err("R107", arg.line, f"aliasing conflict on '{rv}' (inout + read) in call '{expr.callee}'", "separate read and inout calls")
                        seen_reads.add(rv)
                    elif pmode == "take":
                        if rv in seen_writes or rv in seen_reads:
                            self.err("R107", arg.line, f"cannot both borrow and move '{rv}' in call '{expr.callee}'", "separate borrow from move")
                aty, ap, ah = self.check_expr(arg.expr, env, ret_ty, fn_regions, effs, managed, in_when, outer_for_when, pmode)
                if param.region:
                    origin = env[rv].origin_region if (rv is not None and rv in env) else f"@tmp_{arg.line}"
                    if param.region in reg_map and reg_map[param.region] != origin:
                        self.err("R109", arg.line, f"region mismatch on '{param.name}': '{origin}' != '{reg_map[param.region]}'", "pass arguments from the same owner/arena")
                    else:
                        reg_map[param.region] = origin
                self.unify_regions(param.ty, aty, reg_map, arg.line, expr.callee)
                if expr.callee == "spawn_send" and self.extract_regions(aty):
                    self.err("R108", arg.line, f"cannot send region-bound view '{type_key(aty)}' across thread", "send owned value or whole isolated Arena instead")
                pdeps_all |= ap
                hdeps_all |= ah
            out_ty = subst_type(fn.ret, reg_map)
            return (
                out_ty,
                (pdeps_all if self.contains_pointer_view(out_ty) else set()),
                (hdeps_all if self.contains_handle_ref(out_ty) else set()),
            )
        return TypeRef("Unit"), set(), set()


def check_source(source: str) -> List[Diag]:
    try:
        prog = Parser(tokenize(source)).parse_program()
    except ParseErr as e:
        return [e.diag]
    return UnifiedChecker(prog).check()


def main() -> int:
    args = sys.argv[1:]
    as_json = False
    files: List[str] = []
    for a in args:
        if a == "--json":
            as_json = True
        else:
            files.append(a)
    if not files:
        print("usage: python3 rain_proto.py [--json] FILE...", file=sys.stderr)
        return 2
    telemetry_path = os.environ.get("RAIN_TELEMETRY_LOG")
    exit_code = 0
    for f in files:
        p = pathlib.Path(f)
        diags = check_source(p.read_text())
        if diags:
            exit_code = 1
        if telemetry_path:
            rec = {
                "ts": round(time.time(), 3),
                "file": p.name,
                "ok": len(diags) == 0,
                "error_count": len(diags),
                "codes": [d.code for d in diags],
            }
            with open(telemetry_path, "a") as tf:
                tf.write(json.dumps(rec) + "\n")
        if as_json:
            payload = {
                "file": str(p),
                "ok": len(diags) == 0,
                "diagnostics": [
                    {"code": d.code, "line": d.line, "message": d.message, "fix_hint": d.fix_hint}
                    for d in diags
                ],
            }
            print(json.dumps(payload, indent=2))
        else:
            if not diags:
                print(f"OK {p}")
            else:
                for d in diags:
                    print(f"{p}:{d.line}: {d.code}: {d.message} (hint: {d.fix_hint})")
    return exit_code


if __name__ == "__main__":
    sys.exit(main())
