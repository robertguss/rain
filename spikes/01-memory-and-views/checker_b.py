from dataclasses import dataclass
from typing import Dict, List, Optional, Set, Tuple
from syntax import (
    AssignStmt,
    BoolLit,
    BorrowStmt,
    CallExpr,
    Expr,
    ExprStmt,
    FieldAccess,
    FnDef,
    IfStmt,
    IntLit,
    LetStmt,
    Program,
    ResultExpr,
    ReturnStmt,
    Stmt,
    StructDef,
    StructLit,
    TryExpr,
    TypeRef,
    VarExpr,
    WithStmt,
    parse_source,
)


FREE_PRIMITIVES = {"Int", "Bool", "Unit"}
OWNED_PRIMITIVES = {"Bytes", "Str"}


@dataclass(frozen=True)
class Diagnostic:
    code: str
    message: str
    line: int


@dataclass
class BindingB:
    ty: TypeRef
    mutable: bool
    is_linear: bool
    is_free: bool
    moved: bool = False
    moved_line: int = 0
    read_locks: int = 0
    mut_locks: int = 0


def type_key(ty: TypeRef) -> str:
    if not ty.args:
        return ty.name
    inner = ", ".join(type_key(a) for a in ty.args)
    return f"{ty.name}({inner})"


def subst_type(ty: TypeRef, mapping: Dict[str, str]) -> TypeRef:
    if not ty.args and ty.name in mapping:
        return TypeRef(mapping[ty.name])
    return TypeRef(ty.name, [subst_type(a, mapping) for a in ty.args], mode=ty.mode)


def collect_regions(ty: TypeRef, live_regions: Set[str]) -> Set[str]:
    found: Set[str] = set()
    if not ty.args and ty.name in live_regions:
        found.add(ty.name)
    for a in ty.args:
        found |= collect_regions(a, live_regions)
    return found


class CheckerB:
    def __init__(self, program: Program):
        self.program = program
        self.structs: Dict[str, StructDef] = {}
        self.fns: Dict[str, FnDef] = {}
        self.errors: List[Diagnostic] = []

    def err(self, code: str, message: str, line: int) -> None:
        self.errors.append(Diagnostic(code=code, message=message, line=line))

    def check(self) -> List[Diagnostic]:
        for s in self.program.structs:
            if s.kind == "local":
                self.err("B001", f"variant B uses explicit region structs instead of 'local' on '{s.name}'", s.line)
            self.structs[s.name] = s
        for f in self.program.fns:
            self.fns[f.name] = f
        for s in self.program.structs:
            self.check_struct_def(s)
        for f in self.program.fns:
            if not f.is_extern:
                self.check_fn(f)
        return self.errors

    def is_ref_type(self, ty: TypeRef) -> bool:
        return ty.name in ("Ref", "MutRef", "Handle")

    def is_linear_type(self, ty: TypeRef) -> bool:
        if ty.name in ("Ref", "MutRef", "Handle"):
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
        if ty.name in FREE_PRIMITIVES or ty.name in ("Ref", "Handle"):
            return True
        if ty.name in OWNED_PRIMITIVES or ty.name in ("Arena", "MutRef"):
            return False
        if ty.name == "Result" and ty.args:
            return all(self.is_free_type(a) for a in ty.args)
        s = self.structs.get(ty.name)
        if s is None:
            return False
        if s.kind == "linear":
            return False
        if s.kind == "value":
            return all(self.is_free_type(f.ty) for f in s.fields)
        if s.regions and all(self.is_free_type(f.ty) for f in s.fields):
            return True
        return False

    def check_struct_def(self, s: StructDef) -> None:
        declared = set(s.regions)
        for f in s.fields:
            if f.ty.mode is not None:
                self.err("B002", f"variant B uses Ref(T, r)/MutRef(T, r), not mode '{f.ty.mode}'", f.line)
            used = self.extract_region_args(f.ty)
            for r in used:
                if r not in declared:
                    self.err("B101", f"struct '{s.name}' field '{f.name}' uses undeclared region '{r}'", f.line)

    def extract_region_args(self, ty: TypeRef) -> Set[str]:
        found: Set[str] = set()
        if ty.name in ("Ref", "MutRef", "Handle") and len(ty.args) == 2:
            found.add(ty.args[1].name)
            found |= self.extract_region_args(ty.args[0])
            return found
        s = self.structs.get(ty.name)
        if s is not None and s.regions:
            for a in ty.args[: len(s.regions)]:
                found.add(a.name)
            return found
        for a in ty.args:
            found |= self.extract_region_args(a)
        return found

    def clone_env(self, env: Dict[str, BindingB]) -> Dict[str, BindingB]:
        return {
            k: BindingB(
                ty=b.ty,
                mutable=b.mutable,
                is_linear=b.is_linear,
                is_free=b.is_free,
                moved=b.moved,
                moved_line=b.moved_line,
                read_locks=b.read_locks,
                mut_locks=b.mut_locks,
            )
            for k, b in env.items()
        }

    def check_fn(self, fn: FnDef) -> None:
        fn_regions = set(fn.regions)
        ret_regions = self.extract_region_args(fn.ret)
        for r in ret_regions:
            if r not in fn_regions:
                self.err("B102", f"function '{fn.name}' return type mentions undeclared region '{r}'", fn.line)
        env: Dict[str, BindingB] = {}
        for p in fn.params:
            if p.mode is not None:
                self.err("B002", f"variant B uses Ref/MutRef instead of mode '{p.mode}' on param '{p.name}'", p.line)
            for r in self.extract_region_args(p.ty):
                if r not in fn_regions:
                    self.err("B102", f"param '{p.name}' uses undeclared region '{r}'", p.line)
            env[p.name] = BindingB(
                ty=p.ty,
                mutable=False,
                is_linear=self.is_linear_type(p.ty),
                is_free=self.is_free_type(p.ty),
            )
        returned = self.check_block(fn.body, env, fn.ret, fn_regions, fn_regions, set())
        if not returned:
            self.check_unconsumed_linear(env, fn.line, "function exit", set())

    def check_unconsumed_linear(
        self, env: Dict[str, BindingB], line: int, context: str, managed: Set[str]
    ) -> None:
        for name, b in env.items():
            if b.is_linear and not b.moved and name not in managed:
                self.err("B201", f"linear value '{name}' not consumed before {context}", line)

    def check_block(
        self,
        stmts: List[Stmt],
        env: Dict[str, BindingB],
        ret_ty: TypeRef,
        live_regions: Set[str],
        outer_regions: Set[str],
        managed: Set[str],
    ) -> bool:
        returned = False
        for stmt in stmts:
            if returned:
                break
            if isinstance(stmt, LetStmt):
                ty = self.check_expr(stmt.expr, env, ret_ty, live_regions, managed)
                env[stmt.name] = BindingB(
                    ty=ty,
                    mutable=stmt.mutable,
                    is_linear=self.is_linear_type(ty),
                    is_free=self.is_free_type(ty),
                )
            elif isinstance(stmt, AssignStmt):
                b = env.get(stmt.target)
                if b is None:
                    self.err("B301", f"unknown variable '{stmt.target}'", stmt.line)
                    continue
                if not b.mutable:
                    self.err("B302", f"cannot assign to immutable binding '{stmt.target}'", stmt.line)
                if b.read_locks > 0 or b.mut_locks > 0:
                    self.err("B103", f"cannot mutate '{stmt.target}' while lexically borrowed", stmt.line)
                if b.is_linear and not b.moved:
                    self.err("B202", f"cannot overwrite unconsumed linear value '{stmt.target}'", stmt.line)
                ty = self.check_expr(stmt.expr, env, ret_ty, live_regions, managed)
                leaked = collect_regions(ty, live_regions) - outer_regions
                if leaked:
                    self.err("B104", f"cannot store value referencing local region {sorted(leaked)} into outer variable '{stmt.target}'", stmt.line)
                b.ty = ty
                b.moved = False
                b.is_linear = self.is_linear_type(ty)
                b.is_free = self.is_free_type(ty)
            elif isinstance(stmt, ReturnStmt):
                ty = self.check_expr(stmt.expr, env, ret_ty, live_regions, managed)
                ret_used = collect_regions(ty, live_regions)
                allowed_ret = self.extract_region_args(ret_ty)
                escaped = ret_used - allowed_ret
                if escaped:
                    self.err("B105", f"cannot return value referencing local region {sorted(escaped)}", stmt.line)
                elif type_key(ty) != type_key(ret_ty):
                    self.err("B303", f"return type mismatch: expected {type_key(ret_ty)}, got {type_key(ty)}", stmt.line)
                self.check_unconsumed_linear(env, stmt.line, "return", managed)
                returned = True
            elif isinstance(stmt, ExprStmt):
                ty = self.check_expr(stmt.expr, env, ret_ty, live_regions, managed)
                if self.is_linear_type(ty):
                    self.err("B201", "discarded linear expression result", stmt.line)
            elif isinstance(stmt, IfStmt):
                cond_ty = self.check_expr(stmt.cond, env, ret_ty, live_regions, managed)
                if cond_ty.name != "Bool":
                    self.err("B304", f"if condition must be Bool, got {type_key(cond_ty)}", stmt.line)
                then_env = self.clone_env(env)
                else_env = self.clone_env(env)
                then_ret = self.check_block(stmt.then_body, then_env, ret_ty, live_regions, outer_regions, managed)
                else_ret = (
                    self.check_block(stmt.else_body, else_env, ret_ty, live_regions, outer_regions, managed)
                    if stmt.else_body
                    else False
                )
                for name in list(env.keys()):
                    tb = then_env[name]
                    eb = else_env[name]
                    if not then_ret and not else_ret:
                        if env[name].is_linear and tb.moved != eb.moved:
                            self.err("B203", f"linear value '{name}' consumed inconsistently across if/else", stmt.line)
                        env[name].moved = tb.moved or eb.moved
                    elif then_ret and not else_ret:
                        env[name] = eb
                    elif else_ret and not then_ret:
                        env[name] = tb
                if then_ret and else_ret:
                    returned = True
            elif isinstance(stmt, WithStmt):
                ty = self.check_expr(stmt.expr, env, ret_ty, live_regions, managed)
                inner_env = self.clone_env(env)
                inner_env[stmt.name] = BindingB(
                    ty=ty,
                    mutable=True,
                    is_linear=self.is_linear_type(ty),
                    is_free=self.is_free_type(ty),
                )
                close_fn = self.fns.get(stmt.close_callee)
                if close_fn is None or len(close_fn.params) != 1:
                    self.err("B204", f"with-close '{stmt.close_callee}' must take 1 owned/linear argument", stmt.line)
                inner_managed = set(managed) | {stmt.name}
                body_ret = self.check_block(stmt.body, inner_env, ret_ty, live_regions, outer_regions, inner_managed)
                if inner_env[stmt.name].moved:
                    self.err("B205", f"with-managed resource '{stmt.name}' was already consumed inside block", stmt.line)
                for k in list(env.keys()):
                    env[k] = inner_env[k]
                if body_ret:
                    returned = True
            elif isinstance(stmt, BorrowStmt):
                src = env.get(stmt.source)
                if src is None:
                    self.err("B301", f"unknown borrow source '{stmt.source}'", stmt.line)
                    continue
                if src.moved:
                    self.err("B206", f"cannot borrow moved value '{stmt.source}'", stmt.line)
                if stmt.region in live_regions:
                    self.err("B106", f"region '{stmt.region}' shadows an active region", stmt.line)
                if stmt.mutable:
                    if not src.mutable and src.ty.name != "MutRef":
                        self.err("B302", f"cannot mutably borrow immutable binding '{stmt.source}'", stmt.line)
                    if src.read_locks > 0 or src.mut_locks > 0:
                        self.err("B107", f"cannot mutably borrow '{stmt.source}' while already borrowed", stmt.line)
                    src.mut_locks += 1
                    ref_ty = TypeRef("MutRef", [src.ty, TypeRef(stmt.region)])
                else:
                    if src.mut_locks > 0:
                        self.err("B107", f"cannot borrow '{stmt.source}' while mutably borrowed", stmt.line)
                    src.read_locks += 1
                    ref_ty = TypeRef("Ref", [src.ty, TypeRef(stmt.region)])
                inner_env = self.clone_env(env)
                inner_env[stmt.alias] = BindingB(
                    ty=ref_ty,
                    mutable=stmt.mutable,
                    is_linear=False,
                    is_free=not stmt.mutable,
                )
                inner_regions = set(live_regions) | {stmt.region}
                body_ret = self.check_block(stmt.body, inner_env, ret_ty, inner_regions, live_regions, managed)
                for k in list(env.keys()):
                    env[k].moved = inner_env[k].moved
                    env[k].moved_line = inner_env[k].moved_line
                if stmt.mutable:
                    env[stmt.source].mut_locks -= 1
                else:
                    env[stmt.source].read_locks -= 1
                if body_ret:
                    returned = True
        return returned

    def check_expr(
        self,
        expr: Expr,
        env: Dict[str, BindingB],
        ret_ty: TypeRef,
        live_regions: Set[str],
        managed: Set[str],
        reborrow_mut: bool = False,
    ) -> TypeRef:
        if isinstance(expr, IntLit):
            return TypeRef("Int")
        if isinstance(expr, BoolLit):
            return TypeRef("Bool")
        if isinstance(expr, VarExpr):
            b = env.get(expr.name)
            if b is None:
                self.err("B301", f"unknown variable '{expr.name}'", expr.line)
                return TypeRef("Unit")
            if b.moved:
                self.err("B206", f"use of moved value '{expr.name}' (moved at line {b.moved_line})", expr.line)
            if not b.is_free:
                if reborrow_mut and b.ty.name == "MutRef":
                    if b.read_locks > 0 or b.mut_locks > 0:
                        self.err("B107", f"cannot reborrow '{expr.name}' while locked", expr.line)
                    return b.ty
                if b.read_locks > 0 or b.mut_locks > 0:
                    self.err("B108", f"cannot move '{expr.name}' while lexically borrowed", expr.line)
                b.moved = True
                b.moved_line = expr.line
            return b.ty
        if isinstance(expr, FieldAccess):
            base_ty = self.check_expr(expr.base, env, ret_ty, live_regions, managed)
            s = self.structs.get(base_ty.name)
            if s is None:
                self.err("B305", f"type '{type_key(base_ty)}' has no fields", expr.line)
                return TypeRef("Unit")
            mapping = {r: a.name for r, a in zip(s.regions, base_ty.args)}
            for f in s.fields:
                if f.name == expr.field_name:
                    return subst_type(f.ty, mapping)
            self.err("B305", f"struct '{s.name}' has no field '{expr.field_name}'", expr.line)
            return TypeRef("Unit")
        if isinstance(expr, TryExpr):
            inner_ty = self.check_expr(expr.inner, env, ret_ty, live_regions, managed)
            if inner_ty.name != "Result" or len(inner_ty.args) != 2:
                self.err("B306", f"try expects Result(T, E), got {type_key(inner_ty)}", expr.line)
                return TypeRef("Unit")
            if ret_ty.name != "Result":
                self.err("B306", "try used in function not returning Result", expr.line)
            self.check_unconsumed_linear(env, expr.line, "try early error return", managed)
            return inner_ty.args[0]
        if isinstance(expr, ResultExpr):
            inner_ty = self.check_expr(expr.inner, env, ret_ty, live_regions, managed)
            if ret_ty.name != "Result" or len(ret_ty.args) != 2:
                self.err("B306", f"{expr.tag}(...) used when return type is {type_key(ret_ty)}", expr.line)
                return TypeRef("Result", [inner_ty, TypeRef("Unit")])
            expected = ret_ty.args[0] if expr.tag == "ok" else ret_ty.args[1]
            if type_key(inner_ty) != type_key(expected):
                self.err("B303", f"{expr.tag} payload mismatch: expected {type_key(expected)}, got {type_key(inner_ty)}", expr.line)
            return ret_ty
        if isinstance(expr, StructLit):
            s = self.structs.get(expr.name)
            if s is None:
                self.err("B307", f"unknown struct '{expr.name}'", expr.line)
                return TypeRef("Unit")
            if len(expr.regions) != len(s.regions):
                self.err("B109", f"struct '{s.name}' expects {len(s.regions)} regions, got {len(expr.regions)}", expr.line)
                return TypeRef(s.name)
            for r in expr.regions:
                if r not in live_regions:
                    self.err("B102", f"unknown region '{r}' in struct literal '{s.name}'", expr.line)
            mapping = dict(zip(s.regions, expr.regions))
            field_map = {f.name: subst_type(f.ty, mapping) for f in s.fields}
            for fname, fexpr in expr.fields:
                fty_expected = field_map.get(fname)
                if fty_expected is None:
                    self.err("B305", f"unknown field '{fname}' on '{s.name}'", expr.line)
                    continue
                fty = self.check_expr(fexpr, env, ret_ty, live_regions, managed)
                if type_key(fty) != type_key(fty_expected):
                    self.err("B303", f"field '{fname}' mismatch: expected {type_key(fty_expected)}, got {type_key(fty)}", expr.line)
            return TypeRef(s.name, [TypeRef(r) for r in expr.regions])
        if isinstance(expr, CallExpr):
            fn = self.fns.get(expr.callee)
            if fn is None:
                self.err("B308", f"unknown function '{expr.callee}'", expr.line)
                return TypeRef("Unit")
            if len(expr.regions) != len(fn.regions):
                self.err("B109", f"call '{expr.callee}' expects {len(fn.regions)} regions, got {len(expr.regions)}", expr.line)
                return fn.ret
            for r in expr.regions:
                if r not in live_regions:
                    self.err("B102", f"unknown region '{r}' in call '{expr.callee}'", expr.line)
            mapping = dict(zip(fn.regions, expr.regions))
            if len(expr.args) != len(fn.params):
                self.err("B309", f"call '{expr.callee}' expects {len(fn.params)} args, got {len(expr.args)}", expr.line)
                return subst_type(fn.ret, mapping)
            seen_mut_args: Set[str] = set()
            for arg, param in zip(expr.args, fn.params):
                if arg.mode is not None:
                    self.err("B002", f"variant B does not use call mode '{arg.mode}'", arg.line)
                expected_ty = subst_type(param.ty, mapping)
                if isinstance(arg.expr, VarExpr) and expected_ty.name == "MutRef":
                    if arg.expr.name in seen_mut_args:
                        self.err("B107", f"duplicate mutable borrow '{arg.expr.name}' in call '{expr.callee}'", arg.line)
                    seen_mut_args.add(arg.expr.name)
                aty = self.check_expr(
                    arg.expr,
                    env,
                    ret_ty,
                    live_regions,
                    managed,
                    reborrow_mut=(expected_ty.name == "MutRef"),
                )
                if expr.callee == "spawn_send" and collect_regions(aty, live_regions):
                    self.err("B110", f"cannot send region-bound value '{type_key(aty)}' across thread boundary", arg.line)
                if param.ty.name != "Any" and type_key(aty) != type_key(expected_ty):
                    self.err("B303", f"arg '{param.name}' mismatch: expected {type_key(expected_ty)}, got {type_key(aty)}", arg.line)
            return subst_type(fn.ret, mapping)
        return TypeRef("Unit")


def check_source_b(source: str) -> List[Diagnostic]:
    prog = parse_source(source)
    return CheckerB(prog).check()
