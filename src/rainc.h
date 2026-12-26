#ifndef RAINC_H
#define RAINC_H

#include <assert.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

enum {
    RAIN_IDENT_LEN_MAX = 64,
    RAIN_STR_LEN_MAX = 65536,
    RAIN_AST_DEPTH_MAX = 128,
    RAIN_ARG_COUNT_MAX = 32,
    RAIN_FIELD_COUNT_MAX = 64,
    RAIN_VARIANT_COUNT_MAX = 32,
    RAIN_VARIANT_ARG_MAX = 4,
    RAIN_TRAIT_BOUND_MAX = 8,
    RAIN_TRAIT_METHOD_MAX = 16,
    RAIN_REGION_PARAM_MAX = 8,
    RAIN_TYPE_PARAM_MAX = 8,
    RAIN_FN_TYPE_PARAM_MAX = 8,
    RAIN_CLOSURE_CAP_MAX = 16,
    RAIN_WIRE_DEPTH_MAX = 16,
    RAIN_WIRE_SIZE_MAX = 1048576,
    RAIN_ARRAY_LEN_MAX = 65536,
    RAIN_ARRAY_BYTES_MAX = 1048576,
    RAIN_WHEN_COWN_MAX = 8,
    RAIN_WHEN_ARM_MAX = 8,
    RAIN_SPAWN_CAP_MAX = 16,
    RAIN_TABLE_HARD_MAX = 65536,
    RAIN_TOKEN_HARD_MAX = 1048576,
    RAIN_SOURCE_BYTES_MAX = 4 * 1024 * 1024,
    RAIN_ENV_SCRATCH_BYTES = 64 * 1024 * 1024,
    RAIN_ARENA_CAP_BYTES = 256 * 1024 * 1024
};

_Static_assert(RAIN_IDENT_LEN_MAX == 64, "identifier buffer size invariant");
_Static_assert(RAIN_STR_LEN_MAX == 65536, "bounded string literal invariant");
_Static_assert(RAIN_AST_DEPTH_MAX >= 64, "minimum AST depth invariant");
_Static_assert(RAIN_ARENA_CAP_BYTES > RAIN_SOURCE_BYTES_MAX, "arena exceeds max source");
_Static_assert(RAIN_ARENA_CAP_BYTES > RAIN_ENV_SCRATCH_BYTES, "arena exceeds checker scratch");
_Static_assert(RAIN_ARG_COUNT_MAX <= 64, "argument bound invariant");
_Static_assert(RAIN_REGION_PARAM_MAX <= 16, "region param bound invariant");
_Static_assert(RAIN_TABLE_HARD_MAX >= 1024, "minimum table hard bound");
_Static_assert(RAIN_TOKEN_HARD_MAX >= 131072, "minimum token hard bound");
#define RAIN_BYTES_MAX_LEN 2147483647LL
#define RAIN_LIST_MAX_LEN 2147483647LL
#define RAIN_MAP_MAX_SLOTS 1073741824LL
#define RAIN_MAP_MAX_ITEMS 939524096LL

_Static_assert(RAIN_WIRE_SIZE_MAX <= RAIN_BYTES_MAX_LEN, "wire struct fits in ByteBuf");
_Static_assert(RAIN_MAP_MAX_ITEMS == (RAIN_MAP_MAX_SLOTS / 8LL) * 7LL, "map 7/8 load");
_Static_assert(RAIN_ARRAY_BYTES_MAX <= RAIN_WIRE_SIZE_MAX, "array fits stack/wire cap");

typedef __int128 rain_i128;

typedef struct {
    uint8_t *base;
    size_t offset_bytes;
    size_t capacity_bytes;
    size_t high_water_bytes;
} RainArena;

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
    TK_ENUM,
    TK_CONST,
    TK_TRAIT,
    TK_IMPL,
    TK_FOR,
    TK_IN,
    TK_DERIVE,
    TK_EXTERN,
    TK_EXPORT,
    TK_FN,
    TK_TEST,
    TK_LET,
    TK_VAR,
    TK_IF,
    TK_ELSE,
    TK_WHILE,
    TK_BREAK,
    TK_CONTINUE,
    TK_MATCH,
    TK_RETURN,
    TK_TRY,
    TK_WITH,
    TK_CLOSE,
    TK_DEFER,
    TK_ERRDEFER,
    TK_WHEN,
    TK_COWN,
    TK_RETRY,
    TK_YIELD,
    TK_ISOLATE,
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
    TK_FLOAT,
    TK_CHAR,
    TK_STR,
    TK_ARROW,
    TK_FAT_ARROW,
    TK_EQEQ,
    TK_BANGEQ,
    TK_LE,
    TK_GE,
    TK_SHL,
    TK_SHR,
    TK_PLUSEQ,
    TK_MINUSEQ,
    TK_PLUS_WRAP_EQ,
    TK_MINUS_WRAP_EQ,
    TK_UNDERSCORE,
    TK_LBRACE,
    TK_RBRACE,
    TK_LPAREN,
    TK_RPAREN,
    TK_LBRACKET,
    TK_RBRACKET,
    TK_COMMA,
    TK_COLON,
    TK_SEMI,
    TK_DOT,
    TK_EQ,
    TK_LT,
    TK_GT,
    TK_PLUS,
    TK_MINUS,
    TK_STAR,
    TK_SLASH,
    TK_PERCENT,
    TK_AMP,
    TK_PIPE,
    TK_CARET,
    TK_TILDE,
    TK_PLUS_WRAP,
    TK_MINUS_WRAP,
    TK_STAR_WRAP,
    TK_DOTDOT
} TokKind;

typedef struct {
    TokKind kind;
    const char *start;
    uint32_t length;
    uint32_t line;
    uint32_t col;
    uint64_t int_value;
    double float_value;
} Token;

typedef enum {
    SK_OWNED = 0,
    SK_VALUE,
    SK_LINEAR,
    SK_ARENA,
    SK_EXTERN
} StructKind;

typedef enum {
    WIRE_NONE = 0,
    WIRE_LE,
    WIRE_BE
} WireEndian;

typedef enum {
    SW_NONE = 0,
    SW_U8,
    SW_U16,
    SW_U32,
    SW_U64,
    SW_I8,
    SW_I16,
    SW_I32,
    SW_I64,
    SW_F32,
    SW_F64
} StorageWidth;

typedef enum {
    MODE_TAKE = 0,
    MODE_READ,
    MODE_INOUT
} ParamMode;

typedef enum {
    EMIT_BIN = 0,
    EMIT_OBJ,
    EMIT_TEST,
    EMIT_LIB
} EmitMode;

typedef struct TypeRef TypeRef;
typedef struct FnTypeSig FnTypeSig;

struct FnTypeSig {
    ParamMode param_modes[RAIN_FN_TYPE_PARAM_MAX];
    TypeRef *param_types[RAIN_FN_TYPE_PARAM_MAX];
    uint32_t param_count;
    TypeRef *ret_type;
    uint32_t effects;
    bool uses_cown_sync;
    bool is_extern_c;
};

struct TypeRef {
    char name[RAIN_IDENT_LEN_MAX];
    TypeRef *arg0;
    TypeRef *arg1;
    TypeRef *extra_args[RAIN_REGION_PARAM_MAX];
    uint32_t extra_arg_count;
    FnTypeSig *fn_sig;
};

typedef struct {
    char name[RAIN_IDENT_LEN_MAX];
    TypeRef *type_ref;
    uint32_t line;
} FieldDef;

typedef struct {
    char name[RAIN_IDENT_LEN_MAX];
    char origin_module[RAIN_IDENT_LEN_MAX];
    char gen_base[RAIN_IDENT_LEN_MAX];
    TypeRef *gen_args[RAIN_TYPE_PARAM_MAX];
    uint32_t gen_arg_count;
    bool is_pub;
    StructKind kind;
    WireEndian wire_endian;
    char type_params[RAIN_TYPE_PARAM_MAX][RAIN_IDENT_LEN_MAX];
    char type_bounds[RAIN_TYPE_PARAM_MAX][RAIN_TRAIT_BOUND_MAX][RAIN_IDENT_LEN_MAX];
    uint32_t type_bound_count[RAIN_TYPE_PARAM_MAX];
    uint32_t type_param_count;
    char region_params[RAIN_REGION_PARAM_MAX][RAIN_IDENT_LEN_MAX];
    uint32_t region_param_count;
    bool generic_is_type[RAIN_REGION_PARAM_MAX];
    uint32_t generic_param_count;
    FieldDef *fields;
    uint32_t field_count;
    char derives[RAIN_TRAIT_BOUND_MAX][RAIN_IDENT_LEN_MAX];
    uint32_t derive_count;
    uint32_t line;
} StructDef;

typedef struct {
    char name[RAIN_IDENT_LEN_MAX];
    ParamMode mode;
    char mode_region[RAIN_IDENT_LEN_MAX];
    TypeRef *type_ref;
    uint32_t line;
} ParamDef;

typedef struct {
    char name[RAIN_IDENT_LEN_MAX];
    TypeRef *fields[RAIN_VARIANT_ARG_MAX];
    uint32_t field_count;
    uint32_t line;
} VariantDef;

typedef struct {
    char name[RAIN_IDENT_LEN_MAX];
    char origin_module[RAIN_IDENT_LEN_MAX];
    char gen_base[RAIN_IDENT_LEN_MAX];
    TypeRef *gen_args[RAIN_TYPE_PARAM_MAX];
    uint32_t gen_arg_count;
    bool is_pub;
    char type_params[RAIN_TYPE_PARAM_MAX][RAIN_IDENT_LEN_MAX];
    char type_bounds[RAIN_TYPE_PARAM_MAX][RAIN_TRAIT_BOUND_MAX][RAIN_IDENT_LEN_MAX];
    uint32_t type_bound_count[RAIN_TYPE_PARAM_MAX];
    uint32_t type_param_count;
    VariantDef *variants;
    uint32_t variant_count;
    char derives[RAIN_TRAIT_BOUND_MAX][RAIN_IDENT_LEN_MAX];
    uint32_t derive_count;
    uint32_t line;
} EnumDef;

typedef struct Expr Expr;
typedef struct Stmt Stmt;

typedef struct {
    char name[RAIN_IDENT_LEN_MAX];
    char origin_module[RAIN_IDENT_LEN_MAX];
    bool is_pub;
    TypeRef *type_ref;
    Expr *init;
    rain_i128 int_val;
    double float_val;
    bool bool_val;
    bool has_const_val;
    bool is_array_const;
    uint32_t line;
} ConstDef;

typedef enum {
    EX_INT = 0,
    EX_FLOAT,
    EX_BOOL,
    EX_UNIT,
    EX_STR,
    EX_TYPE_ARG,
    EX_VAR,
    EX_FIELD,
    EX_INDEX,
    EX_SUBSLICE,
    EX_UNARY,
    EX_BINARY,
    EX_CALL,
    EX_STRUCT_LIT,
    EX_ENUM_LIT,
    EX_ARRAY_LIT,
    EX_ARRAY_REPEAT,
    EX_TRY,
    EX_OK,
    EX_ERR,
    EX_WHEN,
    EX_ISOLATE,
    EX_IF,
    EX_MATCH,
    EX_CLOSURE,
    EX_FN_REF
} ExprKind;

typedef struct {
    char name[RAIN_IDENT_LEN_MAX];
    TypeRef *type_ref;
    bool is_mut;
    uint32_t binding_index;
} ClosureCapture;

typedef struct {
    ParamDef params[RAIN_FN_TYPE_PARAM_MAX];
    bool param_has_type[RAIN_FN_TYPE_PARAM_MAX];
    uint32_t param_count;
    TypeRef *ret_annot;
    uint32_t eff_annot;
    Stmt **body;
    uint32_t body_count;
    ClosureCapture captures[RAIN_CLOSURE_CAP_MAX];
    uint32_t capture_count;
    uint32_t emit_id;
    uint32_t c_tramp_id;
    TypeRef *resolved_ret;
    uint32_t used_effects;
    uint32_t actual_effects;
    bool actual_cown_sync;
    bool actual_uses_scope;
    bool is_expr_body;
    bool is_extern_c;
} ClosureData;

typedef struct {
    char cowns[RAIN_WHEN_COWN_MAX][RAIN_IDENT_LEN_MAX];
    bool is_read[RAIN_WHEN_COWN_MAX];
    TypeRef *elem_types[RAIN_WHEN_COWN_MAX];
    uint32_t cown_count;
    Stmt **body;
    uint32_t body_count;
    uint32_t line;
} WhenArm;

typedef struct {
    ParamMode mode;
    bool has_explicit_mode;
    Expr *expr;
    uint32_t line;
    uint32_t col;
    uint32_t mode_len;
} CallArg;

typedef struct {
    char name[RAIN_IDENT_LEN_MAX];
    Expr *value;
    uint32_t line;
} FieldInit;

struct Expr {
    ExprKind kind;
    uint32_t line;
    uint32_t col;
    TypeRef *resolved_type;
    TypeRef *type_arg_ref;
    bool is_const_ref;
    union {
        uint64_t int_value;
        double float_value;
        bool bool_value;
        struct {
            const char *bytes;
            uint32_t length;
        } str_lit;
        char type_arg_name[RAIN_IDENT_LEN_MAX];
        char var_name[RAIN_IDENT_LEN_MAX];
        struct {
            Expr *base;
            char field_name[RAIN_IDENT_LEN_MAX];
        } field;
        struct {
            Expr *base;
            Expr *index;
        } index_expr;
        struct {
            Expr *base;
            Expr *start;
            Expr *end;
        } subslice;
        struct {
            TokKind op;
            Expr *operand;
            bool neg_proved_safe;
            bool has_unmanaged_linear;
        } unary;
        struct {
            TokKind op;
            Expr *lhs;
            Expr *rhs;
            bool arith_proved_safe;
            bool has_unmanaged_linear;
        } binary;
        struct {
            char callee_mod[RAIN_IDENT_LEN_MAX];
            char callee[RAIN_IDENT_LEN_MAX];
            CallArg *args;
            uint32_t arg_count;
            bool is_closure_call;
            bool closure_is_unsync;
            bool is_builtin;
            bool is_try_else;
            bool swap_bounds_proved;
            TypeRef *closure_type;
        } call;
        struct {
            char struct_name[RAIN_IDENT_LEN_MAX];
            TypeRef *type_args[RAIN_TYPE_PARAM_MAX];
            uint32_t type_arg_count;
            FieldInit *inits;
            uint32_t init_count;
        } slit;
        struct {
            char enum_name[RAIN_IDENT_LEN_MAX];
            TypeRef *type_args[RAIN_TYPE_PARAM_MAX];
            uint32_t type_arg_count;
            char variant_name[RAIN_IDENT_LEN_MAX];
            Expr *args[RAIN_VARIANT_ARG_MAX];
            uint32_t arg_count;
            uint32_t variant_index;
        } elit;
        struct {
            Expr **elems;
            uint32_t count;
        } array_lit;
        struct {
            Expr *value;
            Expr *count_expr;
            uint32_t resolved_count;
        } array_repeat;
        struct {
            Expr *inner;
        } wrap;
        struct {
            WhenArm *arms;
            uint32_t arm_count;
            bool has_retry;
        } when_ex;
        struct {
            Stmt **body;
            uint32_t body_count;
        } isolate_ex;
        Stmt *branch_stmt;
        ClosureData *closure;
        struct {
            char mod_name[RAIN_IDENT_LEN_MAX];
            char fn_name[RAIN_IDENT_LEN_MAX];
            uint32_t emit_id;
            uint32_t c_tramp_id;
            bool sync_required;
            bool is_extern_c;
        } fn_ref;
    } u;
};

typedef struct {
    char field_name[RAIN_IDENT_LEN_MAX];
    char bind_name[RAIN_IDENT_LEN_MAX];
    bool is_discard;
    TypeRef *field_type;
    uint32_t line;
} FieldBind;

typedef enum {
    PAT_ENUM = 0,
    PAT_OK,
    PAT_ERR,
    PAT_INT,
    PAT_BOOL,
    PAT_WILD
} MatchPatKind;

typedef struct {
    MatchPatKind kind;
    char enum_name[RAIN_IDENT_LEN_MAX];
    char variant_name[RAIN_IDENT_LEN_MAX];
    uint32_t variant_index;
    char binds[RAIN_VARIANT_ARG_MAX][RAIN_IDENT_LEN_MAX];
    bool is_discard[RAIN_VARIANT_ARG_MAX];
    TypeRef *bind_types[RAIN_VARIANT_ARG_MAX];
    uint32_t bind_count;
    rain_i128 int_val;
    bool bool_val;
    Stmt **body;
    uint32_t body_count;
    uint32_t line;
} MatchArm;

typedef enum {
    ST_LET = 0,
    ST_UNPACK,
    ST_ASSIGN,
    ST_DISCARD,
    ST_RETURN,
    ST_IF,
    ST_WHILE,
    ST_FOR_RANGE,
    ST_FOR_EACH,
    ST_BREAK,
    ST_CONTINUE,
    ST_MATCH,
    ST_WITH,
    ST_WITH_COWN,
    ST_DEFER,
    ST_WHEN,
    ST_RETRY,
    ST_YIELD,
    ST_SCOPE,
    ST_SPAWN,
    ST_HANDLE,
    ST_CALL
} StmtKind;

typedef struct {
    char name[RAIN_IDENT_LEN_MAX];
    bool is_mut;
    bool is_take;
    bool is_copy;
    TypeRef *resolved_type;
    uint32_t line;
} SpawnCapture;

typedef struct {
    SpawnCapture captures[RAIN_SPAWN_CAP_MAX];
    uint32_t capture_count;
    Stmt **body;
    uint32_t body_count;
    uint32_t emit_id;
    uint32_t line;
} SpawnBlock;

struct Stmt {
    StmtKind kind;
    uint32_t line;
    uint32_t col;
    bool is_dead;
    union {
        struct {
            bool is_mut;
            char name[RAIN_IDENT_LEN_MAX];
            TypeRef *annot_type;
            Expr *init;
            TypeRef *inferred_type;
        } let_st;
        struct {
            char struct_name[RAIN_IDENT_LEN_MAX];
            TypeRef *type_args[RAIN_TYPE_PARAM_MAX];
            uint32_t type_arg_count;
            FieldBind *binds;
            uint32_t bind_count;
            Expr *init;
        } unpack_st;
        struct {
            Expr *lhs;
            TokKind op;
            Expr *value;
            bool arith_proved_safe;
            bool has_unmanaged_linear;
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
            uint32_t then_count;
            Stmt **else_stmts;
            uint32_t else_count;
            bool cswap_safe;
        } if_st;
        struct {
            Expr *cond;
            Stmt **body;
            uint32_t body_count;
        } while_st;
        struct {
            char var_name[RAIN_IDENT_LEN_MAX];
            Expr *start;
            Expr *end;
            Stmt **body;
            uint32_t body_count;
        } for_range_st;
        struct {
            char index_name[RAIN_IDENT_LEN_MAX];
            char item_name[RAIN_IDENT_LEN_MAX];
            bool has_index;
            bool has_read_kw;
            Expr *iter;
            TypeRef *iter_type;
            TypeRef *item_type;
            Stmt **body;
            uint32_t body_count;
        } for_each_st;
        struct {
            bool is_read;
            Expr *scrutinee;
            MatchArm *arms;
            uint32_t arm_count;
        } match_st;
        struct {
            bool is_mut;
            char name[RAIN_IDENT_LEN_MAX];
            Expr *init;
            TypeRef *inferred_type;
            Stmt **body;
            uint32_t body_count;
            char close_mod[RAIN_IDENT_LEN_MAX];
            char close_fn[RAIN_IDENT_LEN_MAX];
            char close_arg[RAIN_IDENT_LEN_MAX];
        } with_st;
        struct {
            char name[RAIN_IDENT_LEN_MAX];
            Expr *init;
            TypeRef *payload_type;
            TypeRef *cown_type;
            Stmt **body;
            uint32_t body_count;
            bool has_close;
            char close_mod[RAIN_IDENT_LEN_MAX];
            char close_fn[RAIN_IDENT_LEN_MAX];
            char close_arg[RAIN_IDENT_LEN_MAX];
        } with_cown_st;
        struct {
            bool is_errdefer;
            char close_mod[RAIN_IDENT_LEN_MAX];
            char close_fn[RAIN_IDENT_LEN_MAX];
            char close_arg[RAIN_IDENT_LEN_MAX];
            TypeRef *arg_type;
        } defer_st;
        struct {
            WhenArm *arms;
            uint32_t arm_count;
            bool has_retry;
        } when_st;
        struct {
            Expr *value;
        } yield_st;
        struct {
            Stmt **body;
            uint32_t body_count;
        } scope_st;
        SpawnBlock *spawn_st;
        struct {
            char effect[RAIN_IDENT_LEN_MAX];
            char handler[RAIN_IDENT_LEN_MAX];
            uint32_t handler_line;
            uint32_t handler_col;
            uint32_t handler_len;
            Stmt **body;
            uint32_t body_count;
        } handle_st;
        struct {
            Expr *call_expr;
        } call_st;
    } u;
};

enum {
    EFF_NET = 1u << 0,
    EFF_PANIC = 1u << 2,
    EFF_FILES = 1u << 3,
    EFF_CLOCK = 1u << 4,
    EFF_ENV = 1u << 5,
    EFF_STDIO = 1u << 6,
    EFF_FFI = 1u << 7,
    EFF_ENTROPY = 1u << 8,
    EFF_PROCESS = 1u << 9,
    EFF_SIGNAL = 1u << 10
};

typedef struct {
    char name[RAIN_IDENT_LEN_MAX];
    char origin_module[RAIN_IDENT_LEN_MAX];
    char gen_base[RAIN_IDENT_LEN_MAX];
    bool is_pub;
    bool is_extern;
    bool is_export;
    bool is_derived;
    char derived_trait[RAIN_IDENT_LEN_MAX];
    char derived_target[RAIN_IDENT_LEN_MAX];
    char type_params[RAIN_TYPE_PARAM_MAX][RAIN_IDENT_LEN_MAX];
    char type_bounds[RAIN_TYPE_PARAM_MAX][RAIN_TRAIT_BOUND_MAX][RAIN_IDENT_LEN_MAX];
    uint32_t type_bound_count[RAIN_TYPE_PARAM_MAX];
    uint32_t type_param_count;
    char region_params[RAIN_REGION_PARAM_MAX][RAIN_IDENT_LEN_MAX];
    uint32_t region_param_count;
    bool generic_is_type[RAIN_REGION_PARAM_MAX];
    uint32_t generic_param_count;
    ParamDef *params;
    uint32_t param_count;
    TypeRef *ret_type;
    uint32_t effects;
    bool uses_cown_sync;
    bool uses_scope;
    uint64_t param_sync_mask;
    uint64_t param_escape_mask;
    const char *debug_path;
    const char *src_start;
    const char *signature_end;
    const char *src_end;
    Stmt **body;
    uint32_t body_count;
    uint32_t line;
} FnDef;

typedef struct {
    char name[RAIN_IDENT_LEN_MAX];
    char origin_module[RAIN_IDENT_LEN_MAX];
    bool is_pub;
    FnDef *methods;
    uint32_t method_count;
    uint32_t line;
} TraitDef;

typedef struct {
    char trait_name[RAIN_IDENT_LEN_MAX];
    char origin_module[RAIN_IDENT_LEN_MAX];
    TypeRef *target_type;
    FnDef *methods;
    uint32_t method_count;
    uint32_t line;
} ImplDef;

typedef struct {
    char name[RAIN_IDENT_LEN_MAX];
    const char *name_bytes;
    uint32_t name_len;
    Stmt **body;
    uint32_t body_count;
    uint32_t line;
} TestDef;

typedef struct {
    uint32_t *slots;
    uint32_t cap;
    uint32_t count;
} SymIndex;

typedef struct {
    char module_name[RAIN_IDENT_LEN_MAX];
    char sha256[65];
} LoadedModSha;

typedef struct {
    char module_name[RAIN_IDENT_LEN_MAX];
    char source_sha256[65];
    char (*imports)[RAIN_IDENT_LEN_MAX];
    const char **import_sources;
    uint32_t import_count;
    uint32_t import_cap;
    LoadedModSha *loaded_mod_shas;
    uint32_t loaded_mod_sha_count;
    bool is_lib_module;
    bool target_wasm;
    StructDef *structs;
    uint32_t struct_count;
    uint32_t struct_cap;
    SymIndex struct_idx;
    EnumDef *enums;
    uint32_t enum_count;
    uint32_t enum_cap;
    SymIndex enum_idx;
    ConstDef *consts;
    uint32_t const_count;
    uint32_t const_cap;
    SymIndex const_idx;
    TraitDef *traits;
    uint32_t trait_count;
    uint32_t trait_cap;
    ImplDef *impls;
    uint32_t impl_count;
    uint32_t impl_cap;
    FnDef *fns;
    uint32_t fn_count;
    uint32_t fn_cap;
    SymIndex fn_idx;
    TestDef *tests;
    uint32_t test_count;
    uint32_t test_cap;
} Program;

#define RAIN_PROOF_FACT_MAX 4u

typedef struct {
    char obligation[160];
    char established[RAIN_PROOF_FACT_MAX][128];
    uint32_t established_count;
    char missing[RAIN_PROOF_FACT_MAX][128];
    uint32_t missing_count;
} ProofGoal;

typedef struct {
    char title[96];
    char safety[32];
    uint32_t line;
    uint32_t col;
    uint32_t end_line;
    uint32_t end_col;
    char replacement[128];
} SuggestedEdit;

typedef struct {
    char code[16];
    uint32_t line;
    uint32_t col;
    uint32_t end_line;
    uint32_t end_col;
    char message[256];
    char fix_hint[256];
    const ProofGoal *proof;
    SuggestedEdit *edits;
    uint32_t edit_count;
} Diag;

typedef struct {
    RainArena *arena;
    Diag *items;
    uint32_t count;
    uint32_t capacity;
} DiagList;

typedef struct {
    char formal[RAIN_REGION_PARAM_MAX][RAIN_IDENT_LEN_MAX];
    char actual[RAIN_REGION_PARAM_MAX][RAIN_IDENT_LEN_MAX];
    uint32_t count;
} RegionMap;

bool arena_init(RainArena *arena, size_t capacity_bytes);
void *arena_alloc(RainArena *arena, size_t size_bytes);
void *arena_grow_array(RainArena *arena, const void *old_ptr, uint32_t old_count,
                       uint32_t *cap, size_t elem_size, uint32_t hard_max);
RainArena arena_carve_top(RainArena *arena, size_t scratch_bytes);
void arena_release_top(RainArena *arena, RainArena *scratch);
void arena_destroy(RainArena *arena);
void rain_sha256_hex(const uint8_t *data, size_t len, char out_hex[65]);

bool prog_push_import(RainArena *arena, Program *prog, const char *name, const char *src);
bool prog_push_struct(RainArena *arena, Program *prog, StructDef sd);
bool prog_push_enum(RainArena *arena, Program *prog, EnumDef ed);
bool prog_push_const(RainArena *arena, Program *prog, ConstDef cd);
bool prog_push_trait(RainArena *arena, Program *prog, TraitDef td);
bool prog_push_impl(RainArena *arena, Program *prog, ImplDef imp);
bool prog_push_fn(RainArena *arena, Program *prog, FnDef fn);
bool prog_push_test(RainArena *arena, Program *prog, TestDef td);
uint32_t sym_hash_str(const char *s);
void prog_rebuild_indexes(RainArena *arena, Program *prog);

void diag_init(DiagList *dl, RainArena *arena);
void diag_add(DiagList *dl, const char *code, uint32_t line, uint32_t col,
              const char *msg, const char *hint);
void diag_add_span(DiagList *dl, const char *code, uint32_t line, uint32_t col,
                   uint32_t end_line, uint32_t end_col, const char *msg, const char *hint);
void diag_attach_edit(DiagList *dl, const char *title, uint32_t line, uint32_t col,
                      uint32_t end_line, uint32_t end_col, const char *replacement);
void proof_goal_init(ProofGoal *goal, const char *obligation);
void proof_goal_add_est(ProofGoal *goal, const char *fact);
void proof_goal_add_miss(ProofGoal *goal, const char *fact);
void diag_add_proof(DiagList *dl, const char *code, uint32_t line, uint32_t col,
                    const char *msg, const char *hint, const ProofGoal *goal);
void diag_print_json(const DiagList *dl, const char *path);
void diag_print_items(const DiagList *dl);
void json_print_string(const char *text);
void json_print_chars(const char *text, size_t len);
void diag_print_text(const DiagList *dl, const char *path);
void inspect_print_json(const Program *surface, const Program *checked, const Token *tokens,
                        uint32_t count, const DiagList *dl, const char *path);

StorageWidth storage_width_by_name(const char *name);
StorageWidth wire_field_storage_width(const TypeRef *ty);
bool is_storage_width_type(const TypeRef *ty);
bool is_float_storage_width(StorageWidth w);
bool is_int_scalar_type(const TypeRef *ty);
bool is_unsigned_int_type(const TypeRef *ty);
bool is_float_scalar_type(const TypeRef *ty);
bool is_numeric_scalar_type(const TypeRef *ty);
uint32_t int_scalar_bits(const TypeRef *ty);
uint32_t storage_width_bytes(StorageWidth w);
const char *storage_width_c_type(StorageWidth w);
void storage_width_bounds(StorageWidth w, int64_t *out_lo, int64_t *out_hi);
void storage_width_bounds128(StorageWidth w, rain_i128 *out_lo, rain_i128 *out_hi);
bool type_int_bounds128(const TypeRef *ty, rain_i128 *out_lo, rain_i128 *out_hi);
void i128_to_str(rain_i128 v, char *buf, size_t cap);
bool is_array_type(const TypeRef *ty);
bool array_type_has_len(const TypeRef *ty, uint32_t *out_len);
uint32_t array_type_len(const TypeRef *ty);
TypeRef *type_make_array(RainArena *arena, TypeRef *elem, uint32_t len, bool has_len,
                         const char *len_const);
TypeRef *coerce_type_arg_expr(RainArena *arena, const Program *prog, Expr *e, uint32_t depth);
bool eval_const_i128(const Program *prog, const Expr *e, rain_i128 *out);
bool eval_const_int_typed(const Program *prog, const Expr *e, const TypeRef *ty, rain_i128 *out);
bool eval_const_float(const Program *prog, const Expr *e, double *out);
bool wire_type_byte_size(const Program *prog, const TypeRef *ty, uint32_t depth,
                         uint32_t *out_size);
uint32_t wire_struct_byte_size(const Program *prog, const StructDef *sd, uint32_t depth);
bool wire_struct_layout_ok(const Program *prog, const StructDef *sd, uint32_t depth,
                           uint32_t *out_size);
bool wire_field_offset(const Program *prog, const StructDef *sd, const char *fname,
                       uint32_t *out_off, const FieldDef **out_fd);
typedef struct {
    uint32_t structs;
    uint32_t enums;
    uint32_t fns;
    uint32_t impls;
} MonoRealCounts;

void monomorphize_program(RainArena *arena, Program *prog, MonoRealCounts *out_real,
                          DiagList *dl);
void seed_placeholder_trait_impl(RainArena *arena, Program *prog, const char *trait_name,
                                 TypeRef *target_ty, uint32_t line, DiagList *dl);
void compute_sync_callgraph(RainArena *arena, Program *prog);
void seed_and_validate_traits(RainArena *arena, Program *prog, DiagList *dl);
void validate_all_derives_syntax(const Program *prog, DiagList *dl);
void validate_concrete_derive_fields(RainArena *arena, const Program *prog, DiagList *dl);
void synthesize_derived_impls(RainArena *arena, Program *prog, DiagList *dl);
void synthesize_derived_for_struct(RainArena *arena, Program *prog, const StructDef *sd,
                                   bool strict_fields, DiagList *dl);
void synthesize_derived_for_enum(RainArena *arena, Program *prog, const EnumDef *ed,
                                 bool strict_fields, DiagList *dl);
const TraitDef *find_trait_def(const Program *prog, const char *name);
bool type_implements_trait(const Program *prog, const char *trait_name, const TypeRef *ty);
bool check_type_param_bounds(const Program *prog,
                             const char tparams[][RAIN_IDENT_LEN_MAX],
                             const char tbounds[][RAIN_TRAIT_BOUND_MAX][RAIN_IDENT_LEN_MAX],
                             const uint32_t tbcounts[], uint32_t tcount,
                             TypeRef *const *actuals, uint32_t line, DiagList *dl);
bool resolve_trait_call(RainArena *arena, const Program *prog, const TraitDef *td,
                        Expr *call_expr, TypeRef *const *atys, TypeRef *exp_ty,
                        DiagList *dl, TypeRef **out_ret);
typedef struct {
    char (*map_mangles)[128];
    const TypeRef **map_keys;
    const TypeRef **map_vals;
    uint32_t map_count;
    uint32_t map_cap;
    char (*set_mangles)[128];
    const TypeRef **set_keys;
    uint32_t set_count;
    uint32_t set_cap;
    char (*arr_mangles)[128];
    const TypeRef **arr_types;
    uint32_t arr_count;
    uint32_t arr_cap;
} MapSetTable;

void build_impl_fn_name(const char *trait_name, const TypeRef *target_ty,
                        const char *method_name, char out[RAIN_IDENT_LEN_MAX]);
const FnDef *find_lowered_impl_fn(const Program *prog, const char *trait_name,
                                  const TypeRef *ty, const char *method_name);
void resolve_trait_c_symbol(const Program *prog, const char *trait_name,
                            const TypeRef *target_ty, const char *method_name,
                            char out_sym[160]);

const StructDef *find_struct_def(const Program *prog, const char *name);
const EnumDef *find_enum_def(const Program *prog, const char *name);
const ConstDef *find_const_def(const Program *prog, const char *name);
const FnDef *find_fn_def(const Program *prog, const char *mod_name, const char *name);
const FnDef *find_fn_by_name(const Program *prog, const char *name);
bool program_has_import(const Program *prog, const char *mod_name);
uint32_t effect_bit_by_name(const char *name);
typedef struct { uint32_t bit; const char *name; } RainEffect;
extern const RainEffect RAIN_EFFECTS[];
bool is_c_ffi_fn(const Program *prog, const FnDef *fn);
void check_callback_return(const TypeRef *ty, DiagList *dl, uint32_t line, uint32_t col);
bool type_eq(const TypeRef *a, const TypeRef *b);
bool type_assignable(const TypeRef *got, const TypeRef *want);
bool type_is_linear(const Program *prog, const TypeRef *ty, uint32_t depth);
bool type_is_free(const Program *prog, const TypeRef *ty, uint32_t depth);
bool type_is_fn(const TypeRef *ty);
bool type_is_extern_c_fn(const TypeRef *ty);
bool fn_sig_is_unsync(const FnTypeSig *sig);
bool type_has_fn(const Program *prog, const TypeRef *ty, uint32_t depth);
bool type_needs_drop(const Program *prog, const TypeRef *ty, uint32_t depth);
bool type_has_owned_container(const Program *prog, const TypeRef *ty, uint32_t depth);
bool type_has_ptr_view(const Program *prog, const TypeRef *ty, uint32_t depth);
bool type_has_arena_handle(const Program *prog, const TypeRef *ty, uint32_t depth);
bool type_has_cown(const Program *prog, const TypeRef *ty, uint32_t depth);
bool type_forbidden_in_container(const Program *prog, const TypeRef *ty);
const char *type_extract_region(const Program *prog, const TypeRef *ty, uint32_t depth);
const char *type_find_local_region(const Program *prog, const TypeRef *ty, uint32_t depth);
bool type_has_any_region(const Program *prog, const TypeRef *ty);
typedef bool (*RegionPredicate)(void *ctx, const char *region);
bool type_matches_region(const Program *prog, const TypeRef *ty, RegionPredicate pred,
                         void *ctx, uint32_t depth);
uint32_t type_arg_count(const TypeRef *ty);
TypeRef *type_arg_at(const TypeRef *ty, uint32_t idx);
void type_set_arg(TypeRef *ty, uint32_t idx, TypeRef *val);
TypeRef *type_subst_region(RainArena *arena, const TypeRef *ty, const RegionMap *rmap,
                           uint32_t depth);
TypeRef *type_make(RainArena *arena, const char *name, TypeRef *arg0, TypeRef *arg1);
bool region_map_bind(RegionMap *rmap, const char *formal, const char *actual,
                     char conflict_prev[RAIN_IDENT_LEN_MAX]);
const char *region_map_lookup(const RegionMap *rmap, const char *formal);

Token *lex_source(RainArena *arena, const char *source, size_t length_bytes,
                  uint32_t *out_count, DiagList *dl, bool forbid_comments);
Program *parse_tokens(RainArena *arena, const Token *tokens, uint32_t token_count, DiagList *dl);
Program *parse_tokens_iface(RainArena *arena, const Token *tokens, uint32_t token_count,
                            DiagList *dl);
void merge_imported_iface(RainArena *arena, Program *prog, const Program *iface, DiagList *dl);
void eval_module_consts(RainArena *arena, Program *prog, DiagList *dl);
void check_program(RainArena *arena, Program *prog, const char *cert_path, DiagList *dl);
ParamMode builtin_param_mode(const char *c, uint32_t idx);
void check_intervals_and_bounds(RainArena *arena, Program *prog, const char *cert_path,
                                uint32_t real_fn_count, DiagList *dl);
bool emit_iface(const Program *prog, const char *out_path, const char *debug_path, DiagList *dl);
bool emit_c17(RainArena *arena, const Program *prog, const char *out_path, EmitMode mode,
              const char *src_path, bool emit_lines, DiagList *dl);
bool emit_c_header(RainArena *arena, const Program *prog, const char *hdr_path, DiagList *dl);
void c_mangle_name(const TypeRef *ty, char buf[128]);
void c_map_mangle_suffix(const TypeRef *kt, const TypeRef *vt, char buf[128]);
void c_type_name(const TypeRef *ty, char buf[128]);
void c_sym_ident(const char *name, const char *std_pfx, const char *gen_pfx,
                 char *buf, size_t cap);
void c_enum_tag_ident(const char *enum_name, const char *var_name, char buf[160]);
void c_safe_ident(const char *name, char buf[96]);
bool is_c_reserved_export_name(const char *s);
void c_fn_symbol(const Program *prog, const char *origin_mod, const char *name, char buf[160]);
void emit_runtime_preamble(RainArena *arena, FILE *out, const Program *prog,
                           MapSetTable *mst, DiagList *dl);
void emit_all_array_trait_ops(FILE *out, const Program *prog, const MapSetTable *mst);
void emit_wire_decode_field_val(FILE *out, const Program *prog, const TypeRef *ft,
                                bool is_be, const char *src_expr, const char *lhs_expr);
void emit_all_map_set_ops(FILE *out, const Program *prog, const MapSetTable *mst);
void emit_all_json_derive_ops(RainArena *arena, FILE *out, const Program *prog);

#endif
