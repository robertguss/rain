#ifndef RAINC_CHECK_INT_H
#define RAINC_CHECK_INT_H

#include "rainc.h"

typedef struct {
    char name[RAIN_IDENT_LEN_MAX];
    TypeRef *type_ref;
    uint32_t scope_depth;
    char owner_region_param[RAIN_IDENT_LEN_MAX];
    char borrows_owner[RAIN_IDENT_LEN_MAX];
    bool is_mut;
    bool is_linear;
    bool is_free;
    bool is_ptr_view;
    bool is_arena_handle;
    bool is_managed;
    ParamMode param_mode;
    bool is_param;
    bool moved;
    uint32_t moved_line;
} VarBind;

typedef struct {
    VarBind items[RAIN_ENV_COUNT_MAX];
    uint32_t count;
} Env;

typedef struct {
    RainArena *arena;
    Program *prog;
    DiagList *dl;
    uint32_t when_depth;
    uint32_t when_min_scope;
    uint32_t spawn_depth;
    uint32_t spawn_min_scope;
} Checker;

extern TypeRef TY_INT;
extern TypeRef TY_BOOL;
extern TypeRef TY_UNIT;
extern TypeRef TY_BYTES;
extern TypeRef TY_BYTEBUF;
extern TypeRef TY_TCP_LISTENER;
extern TypeRef TY_TCP_STREAM;
extern TypeRef TY_RES_INT;
extern TypeRef TY_RES_UNIT;

VarBind *env_find(Env *env, const char *name);
void owner_region_for_var(const VarBind *bind, char out[RAIN_IDENT_LEN_MAX]);
TypeRef *check_expr(Checker *ck, Expr *e, Env *env, TypeRef *ret_ty,
                    uint32_t effs, ParamMode expect_mode);
bool check_builtin_call(Checker *ck, Expr *e, Env *env, TypeRef *ret_ty,
                        uint32_t effs, TypeRef **out_type);
bool check_sys_builtin_call(Checker *ck, Expr *e, Env *env, TypeRef *ret_ty,
                            uint32_t effs, TypeRef **out_type);

#endif
