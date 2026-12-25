#ifndef RAINC_CHECK_INT_H
#define RAINC_CHECK_INT_H

#include "rainc.h"

typedef struct {
    uint64_t *read;
    uint64_t *write;
    uint32_t words;
    bool unknown;
} ClosureLoans;

typedef struct {
    char name[RAIN_IDENT_LEN_MAX];
    TypeRef *type_ref;
    uint32_t scope_depth;
    uint32_t env_index;
    char owner_region_param[RAIN_IDENT_LEN_MAX];
    bool is_mut;
    bool is_linear;
    bool is_free;
    bool is_ptr_view;
    bool is_for_borrow;
    bool is_arena_handle;
    bool is_managed;
    bool is_err_managed;
    bool managed_by_arena_free;
    bool arena_removed;
    bool arena_infallible;
    bool is_when_cown;
    bool is_param;
    bool fn_may_capture;
    bool fn_hidden_sync;
    bool fn_hidden_scope;
    bool moved;
    ClosureLoans loans;
    ParamMode param_mode;
    uint32_t fn_hidden_effects;
    uint32_t moved_line;
} VarBind;

typedef struct {
    VarBind *items;
    uint32_t count;
    uint32_t cap;
    char cown_neq_a[32][RAIN_IDENT_LEN_MAX];
    char cown_neq_b[32][RAIN_IDENT_LEN_MAX];
    uint32_t cown_neq_count;
} Env;

_Static_assert(sizeof(VarBind) <= 512u, "VarBind stays compact");

typedef struct {
    Stmt *const *stmts;
    uint32_t count;
    uint32_t next_idx;
    uint32_t scope_depth;
    const Expr *loop_cond;
} BlockSlice;

typedef struct {
    uint32_t env_base;
    uint32_t when_depth;
    uint32_t spawn_depth;
    uint32_t isolate_depth;
    uint32_t closure_depth;
    bool *outer_moved;
} LoopFrame;

typedef struct {
    ClosureData *data;
    uint32_t base_env;
    uint32_t outer_when_depth;
    uint32_t outer_spawn_depth;
    uint32_t outer_isolate_depth;
    uint32_t local_handled_effs;
    uint32_t actual_effects;
    bool actual_cown_sync;
    bool actual_uses_scope;
} ClosureFrame;

typedef enum {
    YIELD_NONE = 0,
    YIELD_WHEN,
    YIELD_ISOLATE,
    YIELD_BRANCH
} YieldTarget;

typedef struct ParallelScope {
    struct ParallelScope *outer;
    uint32_t base_env;
    uint32_t loop_depth;
    uint32_t closure_depth;
    uint8_t *access;
} ParallelScope;

typedef struct {
    RainArena *arena;
    RainArena env_arena;
    Program *prog;
    DiagList *dl;
    uint32_t when_depth;
    uint32_t when_min_scope;
    bool when_mutated;
    bool when_saw_retry;
    bool in_when_expr;
    TypeRef *when_yield_type;
    uint32_t when_base_env;
    uint32_t when_isolate_depth;
    uint32_t isolate_depth;
    uint32_t isolate_min_scope;
    TypeRef *isolate_yield_type;
    uint32_t isolate_base_env;
    TypeRef *branch_yield_type;
    const TypeRef *branch_want_type;
    uint32_t branch_base_env;
    uint32_t branch_base_scope;
    Env *branch_out_env;
    ClosureLoans branch_yield_loans;
    ClosureLoans last_branch_loans;
    const Expr *last_branch_expr;
    bool branch_saw_yield;
    YieldTarget yield_target;
    uint32_t spawn_depth;
    uint32_t spawn_min_scope;
    ParallelScope *parallel_scope;
    uint32_t pending_linear_temps;
    uint32_t managed_depth;
    LoopFrame loop_stack[RAIN_AST_DEPTH_MAX];
    uint32_t loop_depth;
    ClosureFrame closure_stack[RAIN_AST_DEPTH_MAX];
    uint32_t closure_depth;
    const FnTypeSig *expected_fn_sig;
    const TypeRef *expected_val_type;
    TypeRef **infer_ret_slot;
    BlockSlice block_stack[RAIN_AST_DEPTH_MAX];
    uint32_t block_depth;
    const Stmt *cur_stmt;
    const FnDef *cur_fn;
    bool in_test;
    bool in_template_dummy;
} Checker;

extern TypeRef TY_INT;
extern TypeRef TY_FLOAT64;
extern TypeRef TY_F32;
extern TypeRef TY_U32;
extern TypeRef TY_U64;
extern TypeRef TY_BOOL;
extern TypeRef TY_UNIT;
extern TypeRef TY_BYTES;
extern TypeRef TY_BYTEBUF;
extern TypeRef TY_TCP_LISTENER;
extern TypeRef TY_TCP_STREAM;
extern TypeRef TY_FILE;
extern TypeRef TY_UDP_SOCKET;
extern TypeRef TY_UDP_PACKET;
extern TypeRef TY_DIR;
extern TypeRef TY_UNIX_LISTENER;
extern TypeRef TY_UNIX_STREAM;
extern TypeRef TY_FILE_STAT;
extern TypeRef TY_RES_INT;
extern TypeRef TY_RES_UNIT;

VarBind *env_find(Env *env, const char *name);
void env_push(Checker *ck, Env *env, VarBind bind, uint32_t line);
Env *env_clone(Checker *ck, const Env *src);
VarBind make_local_bind(Checker *ck, const Env *env, const char *name,
                        TypeRef *ty, bool is_mut, bool is_managed, uint32_t scope_depth);
ClosureLoans resolve_borrow_owners(Checker *ck, const Env *env, const TypeRef *ty);
ClosureLoans clone_loans(RainArena *arena, const ClosureLoans *src);
void mark_loan(RainArena *arena, ClosureLoans *loans, uint32_t idx, bool mut);
void merge_loans(RainArena *arena, ClosureLoans *out, const ClosureLoans *in);
bool has_known_loans(const ClosureLoans *loans);
void check_owner_lock(Checker *ck, const Env *env, const char *owner_name,
                      bool is_take, bool is_reassign, uint32_t line, uint32_t col);
void check_unconsumed_from(Checker *ck, const Env *env, uint32_t start_index,
                           uint32_t line, const char *ctx);
void check_unconsumed_err_from(Checker *ck, const Env *env, uint32_t start_index,
                               uint32_t line, const char *ctx);
bool env_has_unmanaged_linear(const Checker *ck, const Env *env);
void check_unmanaged_linear_for_panic(Checker *ck, const Env *env, uint32_t line);
void check_scope_parent_access(Checker *ck, const VarBind *bind, ParamMode mode,
                               uint32_t line, uint32_t col);
void check_var_access_barriers(Checker *ck, const VarBind *bind, ParamMode expect_mode,
                               uint32_t line, uint32_t col);
void check_expr_alias_owner(Checker *ck, const Env *env, const char *writer_owner,
                            const Expr *reader_expr, uint32_t line);
void emit_mode_mismatch_diag(Checker *ck, const CallArg *ca, ParamMode want,
                             const char *msg, const char *hint);
void check_builtin_arg_modes(Checker *ck, const Expr *e);
void check_call_args_cross_conflict(Checker *ck, const Env *env, const Expr *e,
                                    const FnDef *callee_fn);
void check_decl_type_wf_in_fn(Checker *ck, const TypeRef *ty, uint32_t line);
void check_map_set_key_sync(Checker *ck, const TypeRef *kt, uint32_t line, uint32_t col);
void clear_var_cown_neqs(Env *env, const char *name);
void intersect_cown_neqs(Env *dst, const Env *other);
void merge_arena_monotonic(Checker *ck, VarBind *dst, bool removed, bool infallible,
                           uint32_t line, uint32_t col);
const char *checker_active_module(const Checker *ck);
bool checker_can_access_mod(const Checker *ck, const char *mod);
bool is_foreign_linear(const Checker *ck, const StructDef *sd);
bool match_builtin_with_closer(Checker *ck, const char *close_mod, const char *close_fn,
                               const TypeRef *t, uint32_t effs, uint32_t *out_missing_eff);
bool is_blocking_io_closer(const char *close_fn);
void check_user_closer(Checker *ck, const char *cmod, const char *cfn_name,
                       const TypeRef *res_ty, uint32_t effs, uint32_t line, uint32_t col);
const char *expr_root_var(const Expr *expr);
bool is_owner_path_expr(const Expr *e, uint32_t depth);
bool is_mut_place_expr(const Expr *e, uint32_t depth);
void owner_region_for_var(const VarBind *bind, char out[RAIN_IDENT_LEN_MAX]);
void slab_region_for_path(const Expr *e, const VarBind *bind, bool is_pool,
                          char out[RAIN_IDENT_LEN_MAX]);
TypeRef *check_expr(Checker *ck, Expr *e, Env *env, TypeRef *ret_ty,
                    uint32_t effs, ParamMode expect_mode);
TypeRef *check_expr_expect(Checker *ck, Expr *e, Env *env, TypeRef *ret_ty,
                           uint32_t effs, ParamMode expect_mode, const TypeRef *want_ty);
TypeRef *coerce_type_arg_expr(RainArena *arena, const Program *prog, Expr *e, uint32_t depth);
bool eval_const_i128(const Program *prog, const Expr *e, rain_i128 *out);
void resolve_early_consts_and_arrays(RainArena *arena, Program *prog, DiagList *dl);
bool check_block(Checker *ck, Stmt **stmts, uint32_t count, Env *env,
                 TypeRef *ret_ty, uint32_t effs, uint32_t scope_depth);
bool check_builtin_call(Checker *ck, Expr *e, Env *env, TypeRef *ret_ty,
                        uint32_t effs, TypeRef **out_type);
bool check_container_builtin_call(Checker *ck, Expr *e, Env *env, TypeRef *ret_ty,
                                  uint32_t effs, TypeRef **out_type);
void check_consts(Checker *ck);
TypeRef *check_expr_enum_lit(Checker *ck, Expr *e, Env *env, TypeRef *ret_ty, uint32_t effs);
bool check_stmt_match(Checker *ck, Stmt *st, Env *env, TypeRef *ret_ty,
                      uint32_t effs, uint32_t scope_depth);
void check_stmt_defer(Checker *ck, Stmt *st, Env *env, TypeRef *ret_ty,
                      uint32_t effs, uint32_t scope_depth);
void check_stmt_assign(Checker *ck, Stmt *st, Env *env, TypeRef *ret_ty, uint32_t effs);
bool check_stmt_with_cown(Checker *ck, Stmt *st, Env *env, TypeRef *ret_ty,
                          uint32_t effs, uint32_t scope_depth);
TypeRef *check_when_chain(Checker *ck, WhenArm *arms, uint32_t arm_count, bool *out_has_retry,
                          bool is_expr, Env *env, TypeRef *ret_ty,
                          uint32_t effs, uint32_t scope_depth, uint32_t line, uint32_t col);
bool check_stmt_if(Checker *ck, Stmt *st, Env *env, TypeRef *ret_ty,
                   uint32_t effs, uint32_t scope_depth);
TypeRef *check_expr_branch(Checker *ck, Expr *e, Env *env, TypeRef *ret_ty,
                           uint32_t effs, const TypeRef *want_ty);
TypeRef *check_expr_isolate(Checker *ck, Expr *e, Env *env, TypeRef *ret_ty,
                            uint32_t effs, uint32_t scope_depth);
bool check_stmt_retry(Checker *ck, Stmt *st, Env *env);
bool check_stmt_yield(Checker *ck, Stmt *st, Env *env, TypeRef *ret_ty, uint32_t effs);
void closure_record_capture(Checker *ck, const Env *env, const VarBind *bind, bool is_mut,
                            uint32_t line, uint32_t col);
void closure_check_take_outer(Checker *ck, const Env *env, const VarBind *bind,
                              uint32_t line, uint32_t col);
TypeRef *check_expr_closure(Checker *ck, Expr *e, Env *env, uint32_t effs);
TypeRef *check_fn_ref_expr(Checker *ck, Expr *e, const FnDef *fn, uint32_t effs);
TypeRef *check_closure_call(Checker *ck, Expr *e, const VarBind *vb, Env *env,
                            TypeRef *ret_ty, uint32_t effs);
bool var_used_later(const Checker *ck, const VarBind *v);
void check_call_closure_loans(Checker *ck, Env *env, const Expr *e, const FnDef *fn,
                              const VarBind *callee);
void attach_binding_loans(Checker *ck, VarBind *bind, const Env *env, const Expr *init);
ClosureLoans closure_expr_loans(Checker *ck, const Env *env, const Expr *e);
bool closure_has_loan(const ClosureLoans *loans, uint32_t index, bool mut_only);
TypeRef *check_user_call(Checker *ck, Expr *e, const FnDef *fn, Env *env, TypeRef *ret_ty,
                         uint32_t effs, const VarBind *callee);
void check_closure_mut_borrow_read(Checker *ck, const Env *env, const char *name,
                                   uint32_t line, uint32_t col);
void ck_note_closure_eff(Checker *ck, uint32_t eff_mask, bool is_sync, bool is_scope);
void check_storable_fn_expr(Checker *ck, const Env *env, const Expr *expr,
                            const TypeRef *target_ty, const char *where,
                            uint32_t line, uint32_t col);
void fmt_type_ref(const TypeRef *ty, char *buf, size_t cap);

#endif
