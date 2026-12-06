from dataclasses import dataclass, field
from typing import List, Optional, Tuple


KEYWORDS = {
    "value",
    "linear",
    "local",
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
    "borrow",
    "borrow_mut",
    "as",
    "in",
    "read",
    "inout",
    "take",
    "ok",
    "err",
    "true",
    "false",
}


@dataclass(frozen=True)
class Token:
    kind: str
    value: str
    line: int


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
    ty: TypeRef
    line: int


@dataclass
class FnDef:
    name: str
    is_extern: bool
    regions: List[str]
    params: List[ParamDef]
    ret: TypeRef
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
    regions: List[str]
    args: List[CallArg]
    line: int


@dataclass
class StructLit(Expr):
    name: str
    regions: List[str]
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
class BorrowStmt(Stmt):
    mutable: bool
    source: str
    alias: str
    region: str
    body: List[Stmt]
    line: int


class ParseError(Exception):
    def __init__(self, message: str, line: int):
        super().__init__(f"line {line}: {message}")
        self.line = line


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
            start = i
            while i < n and source[i].isdigit():
                i += 1
            tokens.append(Token("INT", source[start:i], line))
            continue
        if ch.isalpha() or ch == "_":
            start = i
            while i < n and (source[i].isalnum() or source[i] == "_"):
                i += 1
            word = source[start:i]
            kind = word if word in KEYWORDS else "IDENT"
            tokens.append(Token(kind, word, line))
            continue
        raise ParseError(f"unexpected character '{ch}'", line)
    tokens.append(Token("EOF", "", line))
    return tokens


class Parser:
    def __init__(self, tokens: List[Token]):
        self.tokens = tokens
        self.pos = 0

    def peek(self, offset: int = 0) -> Token:
        idx = min(self.pos + offset, len(self.tokens) - 1)
        return self.tokens[idx]

    def advance(self) -> Token:
        tok = self.tokens[self.pos]
        self.pos += 1
        return tok

    def expect(self, kind: str) -> Token:
        tok = self.peek()
        if tok.kind != kind:
            raise ParseError(f"expected '{kind}', got '{tok.kind}' ({tok.value})", tok.line)
        return self.advance()

    def match(self, kind: str) -> bool:
        if self.peek().kind == kind:
            self.advance()
            return True
        return False

    def parse_program(self) -> Program:
        structs: List[StructDef] = []
        fns: List[FnDef] = []
        while self.peek().kind != "EOF":
            tok = self.peek()
            if tok.kind in ("value", "linear", "local", "arena", "struct"):
                structs.append(self.parse_struct())
            elif tok.kind in ("extern", "fn"):
                fns.append(self.parse_fn())
            else:
                raise ParseError(f"unexpected top-level token '{tok.value}'", tok.line)
        return Program(structs=structs, fns=fns)

    def parse_region_list(self) -> List[str]:
        regions: List[str] = []
        if self.match("["):
            if self.peek().kind != "]":
                regions.append(self.expect("IDENT").value)
                while self.match(","):
                    regions.append(self.expect("IDENT").value)
            self.expect("]")
        return regions

    def parse_struct(self) -> StructDef:
        line = self.peek().line
        kind = "owned"
        if self.peek().kind in ("value", "linear", "local", "arena"):
            kind = self.advance().kind
        self.expect("struct")
        name = self.expect("IDENT").value
        regions = self.parse_region_list()
        self.expect("{")
        fields: List[FieldDef] = []
        while self.peek().kind != "}":
            fline = self.peek().line
            fname = self.expect("IDENT").value
            self.expect(":")
            fty = self.parse_type()
            fields.append(FieldDef(name=fname, ty=fty, line=fline))
            self.match(",")
        self.expect("}")
        return StructDef(name=name, kind=kind, regions=regions, fields=fields, line=line)

    def parse_type(self) -> TypeRef:
        mode = None
        if self.peek().kind in ("read", "inout", "take"):
            mode = self.advance().kind
        name = self.expect("IDENT").value
        args: List[TypeRef] = []
        if self.match("("):
            if self.peek().kind != ")":
                args.append(self.parse_type())
                while self.match(","):
                    args.append(self.parse_type())
            self.expect(")")
        return TypeRef(name=name, args=args, mode=mode)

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
        self.expect("ARROW")
        ret = self.parse_type()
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
            body=body,
            line=line,
        )

    def parse_param(self) -> ParamDef:
        line = self.peek().line
        name = self.expect("IDENT").value
        self.expect(":")
        mode = None
        if self.peek().kind in ("read", "inout", "take"):
            mode = self.advance().kind
        ty = self.parse_type()
        return ParamDef(name=name, mode=mode, ty=ty, line=line)

    def parse_block(self) -> List[Stmt]:
        self.expect("{")
        stmts: List[Stmt] = []
        while self.peek().kind != "}":
            stmts.append(self.parse_stmt())
        self.expect("}")
        return stmts

    def parse_stmt(self) -> Stmt:
        tok = self.peek()
        if tok.kind in ("let", "var"):
            mutable = self.advance().kind == "var"
            name = self.expect("IDENT").value
            self.expect("=")
            expr = self.parse_expr()
            self.match(";")
            return LetStmt(mutable=mutable, name=name, expr=expr, line=tok.line)
        if tok.kind == "return":
            self.advance()
            expr = self.parse_expr()
            self.match(";")
            return ReturnStmt(expr=expr, line=tok.line)
        if tok.kind == "if":
            self.advance()
            cond = self.parse_expr(allow_struct_lit=False)
            then_body = self.parse_block()
            else_body: List[Stmt] = []
            if self.match("else"):
                else_body = self.parse_block()
            return IfStmt(cond=cond, then_body=then_body, else_body=else_body, line=tok.line)
        if tok.kind == "with":
            self.advance()
            name = self.expect("IDENT").value
            self.expect("=")
            expr = self.parse_expr()
            body = self.parse_block()
            self.expect("close")
            close_callee = self.expect("IDENT").value
            self.expect("(")
            close_arg = self.expect("IDENT").value
            if close_arg != name:
                raise ParseError(f"close must consume '{name}', got '{close_arg}'", tok.line)
            self.expect(")")
            self.match(";")
            return WithStmt(name=name, expr=expr, body=body, close_callee=close_callee, line=tok.line)
        if tok.kind in ("borrow", "borrow_mut"):
            mutable = self.advance().kind == "borrow_mut"
            source = self.expect("IDENT").value
            self.expect("as")
            alias = self.expect("IDENT").value
            self.expect("in")
            region = self.expect("IDENT").value
            body = self.parse_block()
            return BorrowStmt(mutable=mutable, source=source, alias=alias, region=region, body=body, line=tok.line)
        if tok.kind == "IDENT" and self.peek(1).kind == "=":
            target = self.advance().value
            self.expect("=")
            expr = self.parse_expr()
            self.match(";")
            return AssignStmt(target=target, expr=expr, line=tok.line)
        expr = self.parse_expr()
        self.match(";")
        return ExprStmt(expr=expr, line=tok.line)

    def parse_expr(self, allow_struct_lit: bool = True) -> Expr:
        tok = self.peek()
        if tok.kind == "try":
            self.advance()
            return TryExpr(inner=self.parse_expr(allow_struct_lit=allow_struct_lit), line=tok.line)
        if tok.kind in ("ok", "err"):
            tag = self.advance().kind
            self.expect("(")
            inner = self.parse_expr(allow_struct_lit=True)
            self.expect(")")
            return ResultExpr(tag=tag, inner=inner, line=tok.line)
        expr = self.parse_primary(allow_struct_lit=allow_struct_lit)
        while self.match("."):
            fname = self.expect("IDENT").value
            expr = FieldAccess(base=expr, field_name=fname, line=tok.line)
        return expr

    def parse_primary(self, allow_struct_lit: bool = True) -> Expr:
        tok = self.peek()
        if tok.kind == "INT":
            self.advance()
            return IntLit(value=int(tok.value), line=tok.line)
        if tok.kind in ("true", "false"):
            self.advance()
            return BoolLit(value=(tok.kind == "true"), line=tok.line)
        if tok.kind == "IDENT":
            name = self.advance().value
            regions: List[str] = []
            if self.peek().kind == "[":
                regions = self.parse_region_list()
            if self.peek().kind == "(":
                self.advance()
                args: List[CallArg] = []
                if self.peek().kind != ")":
                    args.append(self.parse_call_arg())
                    while self.match(","):
                        if self.peek().kind == ")":
                            break
                        args.append(self.parse_call_arg())
                self.expect(")")
                return CallExpr(callee=name, regions=regions, args=args, line=tok.line)
            if allow_struct_lit and self.peek().kind == "{":
                self.advance()
                fields: List[Tuple[str, Expr]] = []
                while self.peek().kind != "}":
                    fname = self.expect("IDENT").value
                    self.expect(":")
                    fval = self.parse_expr(allow_struct_lit=True)
                    fields.append((fname, fval))
                    self.match(",")
                self.expect("}")
                return StructLit(name=name, regions=regions, fields=fields, line=tok.line)
            if regions:
                raise ParseError(f"unexpected region arguments after '{name}'", tok.line)
            return VarExpr(name=name, line=tok.line)
        raise ParseError(f"unexpected expression token '{tok.kind}' ({tok.value})", tok.line)

    def parse_call_arg(self) -> CallArg:
        line = self.peek().line
        mode = None
        if self.peek().kind in ("read", "inout", "take"):
            mode = self.advance().kind
        expr = self.parse_expr()
        return CallArg(mode=mode, expr=expr, line=line)


def parse_source(source: str) -> Program:
    return Parser(tokenize(source)).parse_program()
