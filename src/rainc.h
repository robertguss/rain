#ifndef RAINC_H
#define RAINC_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef enum {
    TK_EOF = 0,
    TK_ILLEGAL,
    TK_MODULE,
    TK_IMPORT,
    TK_PUB,
    TK_VALUE,
    TK_LINEAR,
    TK_ARENA,
    TK_STRUCT,
    TK_EXTERN,
    TK_FN,
    TK_LET,
    TK_VAR,
    TK_IF,
    TK_ELSE,
    TK_WHILE,
    TK_RETURN,
    TK_TRY,
    TK_WITH,
    TK_CLOSE,
    TK_WHEN,
    TK_HANDLE,
    TK_SCOPE,
    TK_SPAWN,
    TK_READ,
    TK_INOUT,
    TK_TAKE,
    TK_OK,
    TK_ERR,
    TK_TRUE,
    TK_FALSE,
    TK_AND,
    TK_OR,
    TK_NOT,
    TK_UPPER,
    TK_LOWER,
    TK_INT,
    TK_ARROW,
    TK_EQEQ,
    TK_BANGEQ,
    TK_LE,
    TK_GE,
    TK_UNDERSCORE,
    TK_LBRACE,
    TK_RBRACE,
    TK_LPAREN,
    TK_RPAREN,
    TK_LBRACKET,
    TK_RBRACKET,
    TK_COMMA,
    TK_COLON,
    TK_DOT,
    TK_EQ,
    TK_LT,
    TK_GT,
    TK_PLUS,
    TK_MINUS,
    TK_STAR,
    TK_SLASH,
    TK_PERCENT
} TokKind;

typedef struct {
    TokKind kind;
    const char *start;
    size_t len;
    int line;
    int col;
    int64_t int_val;
} Token;

typedef enum {
    SK_OWNED = 0,
    SK_VALUE,
    SK_LINEAR,
    SK_ARENA
} StructKind;

typedef enum {
    MODE_TAKE = 0,
    MODE_READ,
    MODE_INOUT
} ParamMode;

typedef struct TypeRef TypeRef;

struct TypeRef {
    char name[64];
    TypeRef *arg0;
    TypeRef *arg1;
};

typedef struct {
    char name[64];
    TypeRef *ty;
    int line;
} FieldDef;

typedef struct {
    char name[64];
    StructKind kind;
    FieldDef *fields;
    size_t field_count;
    int line;
} StructDef;

typedef struct {
    char name[64];
    ParamMode mode;
    TypeRef *ty;
    int line;
} ParamDef;

typedef struct Expr Expr;
typedef struct Stmt Stmt;

typedef enum {
    EX_INT = 0,
    EX_BOOL,
    EX_VAR,
    EX_FIELD,
    EX_UNARY,
    EX_BINARY,
    EX_CALL,
    EX_STRUCT_LIT,
    EX_TRY,
    EX_OK,
    EX_ERR
} ExprKind;

typedef struct {
    ParamMode mode;
    bool has_explicit_mode;
    Expr *expr;
    int line;
} CallArg;

typedef struct {
    char name[64];
    Expr *value;
    int line;
} FieldInit;

struct Expr {
    ExprKind kind;
    int line;
    int col;
    TypeRef *resolved_ty;
    union {
        int64_t int_val;
        bool bool_val;
        char var_name[64];
        struct {
            Expr *base;
            char field_name[64];
        } field;
        struct {
            TokKind op;
            Expr *operand;
        } unary;
        struct {
            TokKind op;
            Expr *lhs;
            Expr *rhs;
        } binary;
        struct {
            char callee[64];
            CallArg *args;
            size_t arg_count;
        } call;
        struct {
            char struct_name[64];
            FieldInit *inits;
            size_t init_count;
        } slit;
        struct {
            Expr *inner;
        } wrap;
    } u;
};

typedef struct {
    char field_name[64];
    char bind_name[64];
    bool is_discard;
    TypeRef *field_ty;
    int line;
} FieldBind;

typedef enum {
    ST_LET = 0,
    ST_UNPACK,
    ST_ASSIGN,
    ST_DISCARD,
    ST_RETURN,
    ST_IF,
    ST_WHILE,
    ST_WITH,
    ST_HANDLE,
    ST_CALL
} StmtKind;

struct Stmt {
    StmtKind kind;
    int line;
    int col;
    union {
        struct {
            bool is_mut;
            char name[64];
            Expr *init;
            TypeRef *inferred_ty;
        } let_st;
        struct {
            char struct_name[64];
            FieldBind *binds;
            size_t bind_count;
            Expr *init;
        } unpack_st;
        struct {
            char target[64];
            Expr *value;
        } assign_st;
        struct {
            Expr *value;
        } discard_st;
        struct {
            Expr *value;
        } ret_st;
        struct {
            Expr *cond;
            Stmt **then_stmts;
            size_t then_count;
            Stmt **else_stmts;
            size_t else_count;
        } if_st;
        struct {
            Expr *cond;
            Stmt **body;
            size_t body_count;
        } while_st;
        struct {
            bool is_mut;
            char name[64];
            Expr *init;
            TypeRef *inferred_ty;
            Stmt **body;
            size_t body_count;
            char close_fn[64];
            char close_arg[64];
        } with_st;
        struct {
            char effect[64];
            char handler[64];
            Stmt **body;
            size_t body_count;
        } handle_st;
        struct {
            Expr *call_expr;
        } call_st;
    } u;
};

enum {
    EFF_NET = 1 << 0,
    EFF_ALLOC = 1 << 1,
    EFF_PANIC = 1 << 2
};

typedef struct {
    char name[64];
    bool is_extern;
    ParamDef *params;
    size_t param_count;
    TypeRef *ret;
    uint32_t effects;
    Stmt **body;
    size_t body_count;
    int line;
} FnDef;

typedef struct {
    char module_name[64];
    StructDef *structs;
    size_t struct_count;
    FnDef *fns;
    size_t fn_count;
} Program;

typedef struct {
    char code[16];
    int line;
    int col;
    char message[256];
    char fix_hint[256];
} Diag;

typedef struct {
    Diag *items;
    size_t count;
    size_t cap;
} DiagList;

void diag_init(DiagList *dl);
void diag_free(DiagList *dl);
void diag_add(DiagList *dl, const char *code, int line, int col, const char *msg, const char *hint);
void diag_print_json(const DiagList *dl, const char *path);
void diag_print_text(const DiagList *dl, const char *path);

Token *lex_source(const char *src, size_t len, size_t *out_count, DiagList *dl);
Program *parse_tokens(const Token *toks, size_t count, DiagList *dl);
void check_program(Program *prog, DiagList *dl);
bool emit_c17(const Program *prog, const char *out_path, DiagList *dl);

#endif
