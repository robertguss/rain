from dataclasses import dataclass, field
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


FREE_PRIMITIVES = {"Int", "Bool", "Unit", "Handle"}
OWNED_PRIMITIVES = {"Bytes", "Str"}


@dataclass(frozen=True)
class Diagnostic:
    code: str
    message: str
    line: int


@dataclass
class Binding:
    ty: TypeRef
    mutable: bool
    is_local: bool
    is_linear: bool
    is_free: bool
    moved: bool = False
    moved_line: int = 0
    borrows_from: Set[str] = field(default_factory=set)
    mut_borrows_from: Set[str] = field(default_factory=set)
    via_param_mode: Optional[str] = None


def type_key(ty: TypeRef) -> str:
    if not ty.args:
        return ty.name
    inner = ", ".join(type_key(a) for a in ty.args)
    return f"{ty.name}({inner})"


def root_var(expr: Expr) -> Optional[str]:
    if isinstance(expr, VarExpr):
        return expr.name
    if isinstance(expr, FieldAccess):
        return root_var(expr.base)
    return None


class CheckerA:
    def __init__(self, program: Program):
        self.program = program
        self.structs: Dict[str, StructDef] = {}
        self.fns: Dict[str, FnDef] = {}
        self.errors: List[Diagnostic] = []

    def err(self, code: str, message: str, line: int) -> None:
        self.errors.append(Diagnostic(code=code, message=message, line=line))

    def check(self) -> List[Diagnostic]:
        for s in self.program.structs:
            if s.regions:
                self.err("A001", f"variant A forbids region parameters on struct '{s.name}'", s.line)
            self.structs[s.name] = s
        for f in self.program.fns:
            if f.regions:
                self.err("A002", f"variant A forbids region parameters on fn '{f.name}'", f.line)
            self.fns[f.name] = f
        for s in self.program.structs:
            self.check_struct_def(s)
        for f in self.program.fns:
            if not f.is_extern:
                self.check_fn(f)
        return self.errors

    def is_local_type(self, ty: TypeRef) -> bool:
        if ty.mode in ("read", "inout"):
            return True
        if ty.name == "Slice":
            return True
        if ty.name == "Result" and ty.args:
            return any(self.is_local_type(a) for a in ty.args)
        s = self.structs.get(ty.name)
        return s is not None and s.kind == "local"

    def is_linear_type(self, ty: TypeRef) -> bool:
        if ty.mode in ("read", "inout"):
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
        if s.kind == "local":
            return False
        return any(self.is_linear_type(f.ty) for f in s.fields)

    def is_free_type(self, ty: TypeRef) -> bool:
        if ty.mode in ("read", "inout"):
            return False
        if ty.name in FREE_PRIMITIVES:
            return True
        if ty.name in OWNED_PRIMITIVES or ty.name in ("Arena", "Slice"):
            return False
        if ty.name == "Result" and ty.args:
            return all(self.is_free_type(a) for a in ty.args)
        s = self.structs.get(ty.name)
        if s is None:
            return False
        return s.kind == "value" and all(self.is_free_type(f.ty) for f in s.fields)

    def check_struct_def(self, s: StructDef) -> None:
        for f in s.fields:
            if f.ty.mode in ("read", "inout") or self.is_local_type(f.ty):
                if s.kind != "local":
                    self.err(
                        "A101",
                        f"non-local struct '{s.name}' cannot store borrowed/local field '{f.name}'",
                        f.line,
                    )

    def clone_env(self, env: Dict[str, Binding]) -> Dict[str, Binding]:
        return {
            k: Binding(
                ty=b.ty,
                mutable=b.mutable,
                is_local=b.is_local,
                is_linear=b.is_linear,
                is_free=b.is_free,
                moved=b.moved,
                moved_line=b.moved_line,
                borrows_from=set(b.borrows_from),
                mut_borrows_from=set(b.mut_borrows_from),
                via_param_mode=b.via_param_mode,
            )
            for k, b in env.items()
        }

    def active_borrowers_of(self, env: Dict[str, Binding], target: str) -> Tuple[List[str], List[str]]:
        readers: List[str] = []
        writers: List[str] = []
        for name, b in env.items():
            if not b.moved:
                if target in b.mut_borrows_from:
                    writers.append(name)
                elif target in b.borrows_from:
                    readers.append(name)
        return readers, writers

    def check_fn(self, fn: FnDef) -> None:
        if self.is_local_type(fn.ret):
            self.err("A102", f"function '{fn.name}' cannot return local view type '{type_key(fn.ret)}'", fn.line)
        env: Dict[str, Binding] = {}
        for p in fn.params:
            mode = p.mode or "take"
            is_local = (mode in ("read", "inout")) or self.is_local_type(p.ty)
            is_linear = (mode == "take") and self.is_linear_type(p.ty)
            is_free = (mode == "take") and self.is_free_type(p.ty)
            env[p.name] = Binding(
                ty=p.ty,
                mutable=(mode == "inout"),
                is_local=is_local,
                is_linear=is_linear,
                is_free=is_free,
                via_param_mode=mode,
            )
        returned = self.check_block(fn.body, env, fn.ret, set())
        if not returned:
            self.check_unconsumed_linear(env, fn.line, "function exit", set())

    def check_unconsumed_linear(
        self, env: Dict[str, Binding], line: int, context: str, managed: Set[str]
    ) -> None:
        for name, b in env.items():
            if b.is_linear and not b.moved and name not in managed:
                self.err("A201", f"linear value '{name}' not consumed before {context}", line)

    def check_block(
        self,
        stmts: List[Stmt],
        env: Dict[str, Binding],
        ret_ty: TypeRef,
        managed: Set[str],
    ) -> bool:
        returned = False
        for stmt in stmts:
            if returned:
                break
            if isinstance(stmt, BorrowStmt):
                self.err("A003", "variant A does not use lexical region borrow blocks", stmt.line)
                continue
            if isinstance(stmt, LetStmt):
                ty, is_local, r_deps, w_deps = self.check_expr(stmt.expr, env, ret_ty, managed, expect_mode=None)
                env[stmt.name] = Binding(
                    ty=ty,
                    mutable=stmt.mutable,
                    is_local=is_local or self.is_local_type(ty),
                    is_linear=self.is_linear_type(ty) and not is_local,
                    is_free=self.is_free_type(ty) and not is_local,
                    borrows_from=r_deps,
                    mut_borrows_from=w_deps,
                )
            elif isinstance(stmt, AssignStmt):
                b = env.get(stmt.target)
                if b is None:
                    self.err("A301", f"unknown variable '{stmt.target}'", stmt.line)
                    continue
                if not b.mutable:
                    self.err("A302", f"cannot assign to immutable binding '{stmt.target}'", stmt.line)
                readers, writers = self.active_borrowers_of(env, stmt.target)
                if readers or writers:
                    self.err(
                        "A103",
                        f"cannot mutate '{stmt.target}' while borrowed by local views {readers + writers}",
                        stmt.line,
                    )
                if b.is_linear and not b.moved:
                    self.err("A202", f"cannot overwrite unconsumed linear value '{stmt.target}'", stmt.line)
                ty, is_local, r_deps, w_deps = self.check_expr(stmt.expr, env, ret_ty, managed, expect_mode=None)
                b.ty = ty
                b.moved = False
                b.is_local = is_local or self.is_local_type(ty)
                b.is_linear = self.is_linear_type(ty) and not b.is_local
                b.is_free = self.is_free_type(ty) and not b.is_local
                b.borrows_from = r_deps
                b.mut_borrows_from = w_deps
            elif isinstance(stmt, ReturnStmt):
                ty, is_local, _, _ = self.check_expr(stmt.expr, env, ret_ty, managed, expect_mode="take")
                if is_local or self.is_local_type(ty):
                    self.err("A102", "cannot return local view from function", stmt.line)
                if type_key(ty) != type_key(ret_ty):
                    self.err("A303", f"return type mismatch: expected {type_key(ret_ty)}, got {type_key(ty)}", stmt.line)
                self.check_unconsumed_linear(env, stmt.line, "return", managed)
                returned = True
            elif isinstance(stmt, ExprStmt):
                ty, is_local, _, _ = self.check_expr(stmt.expr, env, ret_ty, managed, expect_mode=None)
                if self.is_linear_type(ty) and not is_local:
                    self.err("A201", "discarded linear expression result", stmt.line)
            elif isinstance(stmt, IfStmt):
                cond_ty, _, _, _ = self.check_expr(stmt.cond, env, ret_ty, managed, expect_mode="read")
                if cond_ty.name != "Bool":
                    self.err("A304", f"if condition must be Bool, got {type_key(cond_ty)}", stmt.line)
                then_env = self.clone_env(env)
                else_env = self.clone_env(env)
                then_ret = self.check_block(stmt.then_body, then_env, ret_ty, managed)
                else_ret = self.check_block(stmt.else_body, else_env, ret_ty, managed) if stmt.else_body else False
                for name in list(env.keys()):
                    tb = then_env[name]
                    eb = else_env[name]
                    if not then_ret and not else_ret:
                        if env[name].is_linear and tb.moved != eb.moved:
                            self.err("A203", f"linear value '{name}' consumed inconsistently across if/else", stmt.line)
                        env[name].moved = tb.moved or eb.moved
                    elif then_ret and not else_ret:
                        env[name] = eb
                    elif else_ret and not then_ret:
                        env[name] = tb
                if then_ret and else_ret:
                    returned = True
            elif isinstance(stmt, WithStmt):
                ty, is_local, r_deps, w_deps = self.check_expr(stmt.expr, env, ret_ty, managed, expect_mode=None)
                inner_env = self.clone_env(env)
                inner_env[stmt.name] = Binding(
                    ty=ty,
                    mutable=True,
                    is_local=is_local or self.is_local_type(ty),
                    is_linear=self.is_linear_type(ty) and not is_local,
                    is_free=self.is_free_type(ty) and not is_local,
                    borrows_from=r_deps,
                    mut_borrows_from=w_deps,
                )
                close_fn = self.fns.get(stmt.close_callee)
                if close_fn is None or len(close_fn.params) != 1 or (close_fn.params[0].mode or "take") != "take":
                    self.err("A204", f"with-close '{stmt.close_callee}' must take 1 owned/linear argument", stmt.line)
                inner_managed = set(managed) | {stmt.name}
                body_ret = self.check_block(stmt.body, inner_env, ret_ty, inner_managed)
                if inner_env[stmt.name].moved:
                    self.err("A205", f"with-managed resource '{stmt.name}' was already consumed inside block", stmt.line)
                for k in list(env.keys()):
                    env[k] = inner_env[k]
                if body_ret:
                    returned = True
        return returned

    def check_expr(
        self,
        expr: Expr,
        env: Dict[str, Binding],
        ret_ty: TypeRef,
        managed: Set[str],
        expect_mode: Optional[str],
    ) -> Tuple[TypeRef, bool, Set[str], Set[str]]:
        if isinstance(expr, IntLit):
            return TypeRef("Int"), False, set(), set()
        if isinstance(expr, BoolLit):
            return TypeRef("Bool"), False, set(), set()
        if isinstance(expr, VarExpr):
            b = env.get(expr.name)
            if b is None:
                self.err("A301", f"unknown variable '{expr.name}'", expr.line)
                return TypeRef("Unit"), False, set(), set()
            if b.moved:
                self.err("A206", f"use of moved value '{expr.name}' (moved at line {b.moved_line})", expr.line)
            if expect_mode == "read":
                _, writers = self.active_borrowers_of(env, expr.name)
                if writers:
                    self.err("A104", f"cannot read '{expr.name}' while mutably borrowed by {writers}", expr.line)
                return b.ty, True, ({expr.name} | b.borrows_from), set(b.mut_borrows_from)
            if expect_mode == "inout":
                if not b.mutable and b.via_param_mode != "inout":
                    self.err("A302", f"cannot pass immutable '{expr.name}' as inout", expr.line)
                readers, writers = self.active_borrowers_of(env, expr.name)
                if readers or writers:
                    self.err("A104", f"cannot borrow '{expr.name}' as inout while borrowed by {readers + writers}", expr.line)
                return b.ty, True, set(b.borrows_from), ({expr.name} | b.mut_borrows_from)
            if b.via_param_mode in ("read", "inout") and not b.is_free:
                if expect_mode == "take":
                    self.err("A105", f"cannot move borrowed parameter '{expr.name}'", expr.line)
                    return b.ty, True, set(b.borrows_from), set(b.mut_borrows_from)
                return b.ty, True, ({expr.name} | b.borrows_from), set(b.mut_borrows_from)
            if not b.is_free and not b.is_local:
                readers, writers = self.active_borrowers_of(env, expr.name)
                if readers or writers:
                    self.err("A106", f"cannot move '{expr.name}' while borrowed by local views {readers + writers}", expr.line)
                b.moved = True
                b.moved_line = expr.line
            return b.ty, b.is_local, set(b.borrows_from), set(b.mut_borrows_from)
        if isinstance(expr, FieldAccess):
            base_ty, base_local, r_deps, w_deps = self.check_expr(expr.base, env, ret_ty, managed, expect_mode="read")
            s = self.structs.get(base_ty.name)
            if s is None:
                self.err("A305", f"type '{type_key(base_ty)}' has no fields", expr.line)
                return TypeRef("Unit"), False, set(), set()
            for f in s.fields:
                if f.name == expr.field_name:
                    fld_local = base_local and not self.is_free_type(f.ty)
                    return f.ty, fld_local or self.is_local_type(f.ty), r_deps, w_deps
            self.err("A305", f"struct '{s.name}' has no field '{expr.field_name}'", expr.line)
            return TypeRef("Unit"), False, set(), set()
        if isinstance(expr, TryExpr):
            inner_ty, is_local, r_deps, w_deps = self.check_expr(expr.inner, env, ret_ty, managed, expect_mode="take")
            if inner_ty.name != "Result" or len(inner_ty.args) != 2:
                self.err("A306", f"try expects Result(T, E), got {type_key(inner_ty)}", expr.line)
                return TypeRef("Unit"), False, set(), set()
            if ret_ty.name != "Result":
                self.err("A306", "try used in function not returning Result", expr.line)
            self.check_unconsumed_linear(env, expr.line, "try early error return", managed)
            return inner_ty.args[0], is_local, r_deps, w_deps
        if isinstance(expr, ResultExpr):
            inner_ty, is_local, r_deps, w_deps = self.check_expr(expr.inner, env, ret_ty, managed, expect_mode="take")
            if ret_ty.name != "Result" or len(ret_ty.args) != 2:
                self.err("A306", f"{expr.tag}(...) used when return type is {type_key(ret_ty)}", expr.line)
                return TypeRef("Result", [inner_ty, TypeRef("Unit")]), is_local, r_deps, w_deps
            expected = ret_ty.args[0] if expr.tag == "ok" else ret_ty.args[1]
            if type_key(inner_ty) != type_key(expected):
                self.err("A303", f"{expr.tag} payload mismatch: expected {type_key(expected)}, got {type_key(inner_ty)}", expr.line)
            return ret_ty, is_local, r_deps, w_deps
        if isinstance(expr, StructLit):
            s = self.structs.get(expr.name)
            if s is None:
                self.err("A307", f"unknown struct '{expr.name}'", expr.line)
                return TypeRef("Unit"), False, set(), set()
            r_all: Set[str] = set()
            w_all: Set[str] = set()
            field_map = {f.name: f.ty for f in s.fields}
            for fname, fexpr in expr.fields:
                fty_expected = field_map.get(fname)
                if fty_expected is None:
                    self.err("A305", f"unknown field '{fname}' on '{s.name}'", expr.line)
                    continue
                emode = fty_expected.mode or ("read" if self.is_local_type(fty_expected) else "take")
                fty, floc, r_d, w_d = self.check_expr(fexpr, env, ret_ty, managed, expect_mode=emode)
                if type_key(fty) != type_key(fty_expected):
                    self.err("A303", f"field '{fname}' mismatch: expected {type_key(fty_expected)}, got {type_key(fty)}", expr.line)
                if floc and s.kind != "local":
                    self.err("A101", f"cannot store local value in non-local struct '{s.name}'", expr.line)
                r_all |= r_d
                w_all |= w_d
            return TypeRef(s.name), (s.kind == "local"), r_all, w_all
        if isinstance(expr, CallExpr):
            if expr.regions:
                self.err("A002", f"variant A forbids region arguments on call '{expr.callee}'", expr.line)
            fn = self.fns.get(expr.callee)
            if fn is None:
                self.err("A308", f"unknown function '{expr.callee}'", expr.line)
                return TypeRef("Unit"), False, set(), set()
            if len(expr.args) != len(fn.params):
                self.err("A309", f"call '{expr.callee}' expects {len(fn.params)} args, got {len(expr.args)}", expr.line)
                return fn.ret, self.is_local_type(fn.ret), set(), set()
            seen_reads: Set[str] = set()
            seen_writes: Set[str] = set()
            r_all: Set[str] = set()
            w_all: Set[str] = set()
            for arg, param in zip(expr.args, fn.params):
                pmode = param.mode or "take"
                if arg.mode is not None and arg.mode != pmode:
                    self.err("A310", f"arg mode '{arg.mode}' does not match param '{param.name}' mode '{pmode}'", arg.line)
                rv = root_var(arg.expr)
                if rv is not None:
                    if pmode == "inout":
                        if rv in seen_writes or rv in seen_reads:
                            self.err("A107", f"aliasing conflict on '{rv}' in call to '{expr.callee}'", arg.line)
                        seen_writes.add(rv)
                    elif pmode == "read":
                        if rv in seen_writes:
                            self.err("A107", f"aliasing conflict on '{rv}' (inout + read) in call to '{expr.callee}'", arg.line)
                        seen_reads.add(rv)
                    elif pmode == "take":
                        if rv in seen_writes or rv in seen_reads:
                            self.err("A107", f"cannot both borrow and move '{rv}' in call to '{expr.callee}'", arg.line)
                aty, aloc, r_d, w_d = self.check_expr(arg.expr, env, ret_ty, managed, expect_mode=pmode)
                if expr.callee == "spawn_send" and aloc:
                    self.err("A108", "cannot send local view across thread boundary", arg.line)
                if param.ty.name != "Any" and type_key(aty) != type_key(param.ty):
                    self.err("A303", f"arg '{param.name}' mismatch: expected {type_key(param.ty)}, got {type_key(aty)}", arg.line)
                r_all |= r_d
                w_all |= w_d
            ret_local = self.is_local_type(fn.ret)
            return fn.ret, ret_local, (r_all if ret_local else set()), (w_all if ret_local else set())
        return TypeRef("Unit"), False, set(), set()


def check_source_a(source: str) -> List[Diagnostic]:
    prog = parse_source(source)
    return CheckerA(prog).check()
