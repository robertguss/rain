#include "rainc.h"
#include "builtin_reg.h"
#include <limits.h>
#include <stdio.h>
#include <string.h>

#define IV_MAX (((rain_i128)1 << 120))
#define IV_MIN (-IV_MAX)

typedef struct {
    rain_i128 lo;
    rain_i128 hi;
} Interval;

typedef enum {
    RF_VAR_LT_VAR = 0,
    RF_VAR_LE_VAR,
    RF_VAR_LT_LEN,
    RF_VAR_LE_LEN,
    RF_LEN_GE_CONST
} RelFactKind;

typedef struct {
    RelFactKind kind;
    char lhs[RAIN_IDENT_LEN_MAX];
    char rhs[RAIN_IDENT_LEN_MAX];
    int64_t offset;
} RelFact;

typedef struct {
    uint64_t *words;
    uint32_t word_count;
} CaptureSet;

typedef enum {
    PROV_PARAM = 0,
    PROV_CONST,
    PROV_ASSIGN,
    PROV_BRANCH_GUARD,
    PROV_LOOP_COND,
    PROV_BUILTIN
} ProvOrigin;

typedef struct {
    char name[RAIN_IDENT_LEN_MAX];
    const TypeRef *var_type;
    Interval range;
    Interval len_range;
    int64_t max_len;
    char len_of[RAIN_IDENT_LEN_MAX];
    bool is_container;
    bool is_when_cown;
    const TypeRef *cown_type;
    CaptureSet callback_writes;
    uint32_t ver;
    uint32_t origin_line;
    uint8_t origin_kind;
} IVar;

typedef struct {
    RainArena *arena;
    IVar *vars;
    uint32_t var_count;
    uint32_t var_cap;
    int32_t *luf_parent;
    int64_t *luf_delta;
    RelFact *facts;
    uint32_t fact_count;
    uint32_t fact_cap;
} IState;

typedef struct {
    IState *bindings;
    char (*names)[RAIN_IDENT_LEN_MAX];
    bool *len_changed;
    uint32_t count;
    uint32_t cap;
    bool overflowed;
} ModSet;

typedef struct LoopEdge {
    IState *state;
    uint32_t base;
    StmtKind kind;
    bool reached;
    struct LoopEdge *prev;
} LoopEdge;

typedef struct {
    Stmt *st;
    Stmt **body;
    uint32_t count;
    Expr *cond;
    Interval indices;
    const char *lower;
    const char *upper;
    char len_owner[RAIN_IDENT_LEN_MAX];
} ILoop;

typedef struct BranchYield {
    IState *state;
    uint32_t base;
    Interval val_iv;
    bool reached;
    struct BranchYield *prev;
} BranchYield;

typedef struct {
    RainArena *arena;
    const Program *prog;
    DiagList *dl;
    uint32_t effs;
    uint32_t dry_depth;
    LoopEdge *edge;
    BranchYield *branch_yield;
    FILE *cert_out;
    const char *fn_name;
    const char *fn_origin_mod;
    uint32_t *cert_count;
    uint32_t *proved_count;
    uint32_t *dropped_count;
    uint32_t cur_guard_line;
    uint8_t cur_origin_kind;
} IChecker;

typedef struct {
    uint32_t lhs;
    uint32_t rhs;
    __int128 delta;
} CertLufEdge;

typedef struct {
    bool ok;
    uint8_t kind;
    int32_t var_idx;
    int32_t anchor_idx;
    __int128 rel_off;
    int64_t trans_gap;
} RelLenWit;

typedef struct {
    int64_t len_lo;
    int64_t expr_off;
    RelLenWit wit;
    const CallArg *swap_peer;
} IndexCertData;

typedef enum {
    SUB_ORD_NONE = 0,
    SUB_ORD_INTERVAL,
    SUB_ORD_SAME_VAR,
    SUB_ORD_LUF,
    SUB_ORD_REL,
    SUB_ORD_END_LEN_DIRECT,
    SUB_ORD_END_LEN_LUF,
    SUB_ORD_END_LEN_TRANS
} SubOrdMode;

typedef enum {
    SUB_HI_NONE = 0,
    SUB_HI_INTERVAL,
    SUB_HI_END_LEN,
    SUB_HI_REL_DIRECT,
    SUB_HI_LUF_REL,
    SUB_HI_TRANS_REL
} SubHiMode;

typedef struct {
    Interval st_iv;
    Interval en_iv;
    int64_t len_lo;
    int64_t need_len;
    SubOrdMode ord_mode;
    SubHiMode hi_mode;
    int32_t s_var;
    int32_t e_var;
    int32_t ord_anchor;
    int32_t hi_anchor;
    int64_t s_off;
    int64_t e_off;
    __int128 ord_rel_off;
    __int128 hi_rel_off;
    bool ok_lo;
    bool ok_ord;
    bool ok_hi;
} SubsliceCertData;

static rain_i128 i128_clamp_sentinel(rain_i128 v) {
    if (v < IV_MIN) { return IV_MIN; }
    if (v > IV_MAX) { return IV_MAX; }
    return v;
}

static rain_i128 i128_sat_add(rain_i128 a, rain_i128 b) {
    rain_i128 r = 0;
    if (__builtin_add_overflow(a, b, &r)) { return a < 0 ? IV_MIN : IV_MAX; }
    return i128_clamp_sentinel(r);
}

static rain_i128 i128_sat_sub(rain_i128 a, rain_i128 b) {
    rain_i128 r = 0;
    if (__builtin_sub_overflow(a, b, &r)) { return a < b ? IV_MIN : IV_MAX; }
    return i128_clamp_sentinel(r);
}

static rain_i128 i128_sat_mul(rain_i128 a, rain_i128 b) {
    rain_i128 r = 0;
    if (__builtin_mul_overflow(a, b, &r)) {
        bool neg = (a < 0) != (b < 0);
        return neg ? IV_MIN : IV_MAX;
    }
    return i128_clamp_sentinel(r);
}

static Interval iv_top(void) {
    Interval r = {(rain_i128)INT64_MIN, (rain_i128)INT64_MAX};
    return r;
}

static Interval iv_const(rain_i128 v) {
    Interval r = {v, v};
    return r;
}

static Interval iv_make(rain_i128 lo, rain_i128 hi) {
    Interval r = {lo, hi};
    return r;
}

static Interval iv_type_top(const TypeRef *ty) {
    rain_i128 lo = 0;
    rain_i128 hi = 0;
    if (type_int_bounds128(ty, &lo, &hi)) {
        return iv_make(lo, hi);
    }
    if (ty != NULL && strcmp(ty->name, "Result") == 0 && ty->arg0 != NULL &&
        type_int_bounds128(ty->arg0, &lo, &hi)) {
        return iv_make(lo, hi);
    }
    return iv_top();
}

static bool i128_fits_i64(rain_i128 lo, rain_i128 hi) {
    return lo >= (rain_i128)INT64_MIN && hi <= (rain_i128)INT64_MAX;
}

static Interval iv_clamp_type(const TypeRef *ty, rain_i128 lo, rain_i128 hi) {
    Interval top = iv_type_top(ty);
    if (lo < top.lo) { lo = top.lo; }
    if (hi > top.hi) { hi = top.hi; }
    if (lo > hi) { return top; }
    return iv_make(lo, hi);
}

static Interval iv_join(Interval a, Interval b) {
    return iv_make(a.lo < b.lo ? a.lo : b.lo, a.hi > b.hi ? a.hi : b.hi);
}

static Interval iv_meet(Interval a, Interval b) {
    rain_i128 lo = a.lo > b.lo ? a.lo : b.lo;
    rain_i128 hi = a.hi < b.hi ? a.hi : b.hi;
    return iv_make(lo, hi);
}

static int64_t container_max_len(const TypeRef *ty) {
    if (ty == NULL) { return 0; }
    if (is_array_type(ty)) { return (int64_t)array_type_len(ty); }
    if (strcmp(ty->name, "Bytes") == 0 || strcmp(ty->name, "ByteBuf") == 0 ||
        strcmp(ty->name, "Slice") == 0) {
        return RAIN_BYTES_MAX_LEN;
    }
    if (strcmp(ty->name, "List") == 0) { return RAIN_LIST_MAX_LEN; }
    return 0;
}

static Interval container_reset_len(const IVar *v) {
    if (v != NULL && is_array_type(v->var_type)) {
        return iv_make(v->max_len, v->max_len);
    }
    return iv_make(0, v != NULL ? v->max_len : 0);
}

static uint32_t decoded_str_len_iv(const char *s, uint32_t raw_len) {
    uint32_t n = 0u;
    for (uint32_t i = 0u; i < raw_len; i++) {
        if (s[i] == '\\' && i + 1u < raw_len) {
            i += 1u;
        }
        n += 1u;
    }
    return n;
}

static CaptureSet capset_clone(RainArena *arena, const CaptureSet *src) {
    CaptureSet out = {NULL, 0u};
    if (src->word_count > 0u) {
        out.words = (uint64_t *)arena_alloc(arena, sizeof(uint64_t) * (size_t)src->word_count);
        memcpy(out.words, src->words, sizeof(uint64_t) * (size_t)src->word_count);
        out.word_count = src->word_count;
    }
    return out;
}

static bool capset_has(const CaptureSet *cs, uint32_t idx) {
    uint32_t w = idx / 64u;
    if (w >= cs->word_count) { return false; }
    return (cs->words[w] & (UINT64_C(1) << (idx % 64u))) != 0u;
}

static void capset_ensure(RainArena *arena, CaptureSet *cs, uint32_t need) {
    if (cs->word_count >= need) { return; }
    uint32_t nw = cs->word_count == 0u ? 2u : cs->word_count;
    uint32_t max_w = (RAIN_TABLE_HARD_MAX + 63u) / 64u;
    while (nw < need && nw < max_w) { nw = nw > max_w / 2u ? max_w : nw * 2u; }
    assert(nw >= need);
    uint64_t *mem = (uint64_t *)arena_alloc(arena, sizeof(uint64_t) * (size_t)nw);
    memset(mem, 0, sizeof(uint64_t) * (size_t)nw);
    if (cs->word_count > 0u) {
        memcpy(mem, cs->words, sizeof(uint64_t) * (size_t)cs->word_count);
    }
    cs->words = mem;
    cs->word_count = nw;
}

static IState *istate_new(RainArena *arena) {
    assert(arena != NULL);
    IState *s = (IState *)arena_alloc(arena, sizeof(IState));
    memset(s, 0, sizeof(*s));
    s->arena = arena;
    return s;
}

static bool istate_ensure_var_cap(IState *s, uint32_t need) {
    assert(s != NULL);
    assert(s->arena != NULL);
    if (s->var_cap >= need) { return true; }
    uint32_t c_v = s->var_cap;
    uint32_t c_p = s->var_cap;
    uint32_t c_d = s->var_cap;
    while (c_v < need) {
        IVar *nv = (IVar *)arena_grow_array(
            s->arena, s->vars, s->var_count, &c_v, sizeof(IVar), RAIN_TABLE_HARD_MAX);
        if (nv == NULL) { return false; }
        int32_t *np = (int32_t *)arena_grow_array(
            s->arena, s->luf_parent, s->var_count, &c_p, sizeof(int32_t), RAIN_TABLE_HARD_MAX);
        if (np == NULL) { return false; }
        int64_t *nd = (int64_t *)arena_grow_array(
            s->arena, s->luf_delta, s->var_count, &c_d, sizeof(int64_t), RAIN_TABLE_HARD_MAX);
        if (nd == NULL) { return false; }
        assert(c_v == c_p);
        assert(c_v == c_d);
        s->vars = nv;
        s->luf_parent = np;
        s->luf_delta = nd;
        s->var_cap = c_v;
    }
    return true;
}

static bool istate_ensure_fact_cap(IState *s, uint32_t need) {
    assert(s != NULL);
    assert(s->arena != NULL);
    while (s->fact_cap < need) {
        RelFact *nf = (RelFact *)arena_grow_array(
            s->arena, s->facts, s->fact_count, &s->fact_cap,
            sizeof(RelFact), RAIN_TABLE_HARD_MAX);
        if (nf == NULL) { return false; }
        s->facts = nf;
    }
    return true;
}

static bool ptr_before_mark(const RainArena *a, const void *p, size_t mark) {
    return p == NULL || (size_t)((const uint8_t *)p - a->base) < mark;
}

static bool istate_all_before(const IState *s, size_t mark) {
    const RainArena *a = s->arena;
    if (!ptr_before_mark(a, s, mark) || !ptr_before_mark(a, s->vars, mark) ||
        !ptr_before_mark(a, s->luf_parent, mark) || !ptr_before_mark(a, s->luf_delta, mark) ||
        !ptr_before_mark(a, s->facts, mark)) {
        return false;
    }
    for (uint32_t i = 0u; i < s->var_count; i++) {
        if (!ptr_before_mark(a, s->vars[i].callback_writes.words, mark)) { return false; }
    }
    return true;
}

static bool can_rewind_iv(const IChecker *ic, const IState *s, size_t mark) {
    if (!istate_all_before(s, mark)) { return false; }
    for (const LoopEdge *e = ic->edge; e != NULL; e = e->prev) {
        if (!istate_all_before(e->state, mark)) { return false; }
    }
    for (const BranchYield *by = ic->branch_yield; by != NULL; by = by->prev) {
        if (!istate_all_before(by->state, mark)) { return false; }
    }
    return true;
}

static void istate_copy_from(IState *dst, const IState *src) {
    assert(dst != NULL);
    assert(src != NULL);
    if (src->var_count > 0u) {
        bool ok = istate_ensure_var_cap(dst, src->var_count);
        assert(ok);
        memcpy(dst->vars, src->vars, sizeof(IVar) * (size_t)src->var_count);
        memcpy(dst->luf_parent, src->luf_parent, sizeof(int32_t) * (size_t)src->var_count);
        memcpy(dst->luf_delta, src->luf_delta, sizeof(int64_t) * (size_t)src->var_count);
        for (uint32_t i = 0u; i < src->var_count; i++) {
            if (src->vars[i].callback_writes.word_count > 0u) {
                dst->vars[i].callback_writes = capset_clone(dst->arena,
                                                            &src->vars[i].callback_writes);
            }
        }
    }
    dst->var_count = src->var_count;
    if (src->fact_count > 0u) {
        bool ok = istate_ensure_fact_cap(dst, src->fact_count);
        assert(ok);
        memcpy(dst->facts, src->facts, sizeof(RelFact) * (size_t)src->fact_count);
    }
    dst->fact_count = src->fact_count;
}

static IState *istate_clone(IChecker *ic, const IState *src) {
    assert(ic != NULL);
    assert(src != NULL);
    IState *copy = istate_new(ic->arena);
    istate_copy_from(copy, src);
    return copy;
}

static IVar *istate_find(IState *s, const char *name) {
    assert(s != NULL);
    assert(name != NULL);
    for (uint32_t i = s->var_count; i > 0u; i--) {
        if (strcmp(s->vars[i - 1u].name, name) == 0) {
            return &s->vars[i - 1u];
        }
    }
    return NULL;
}

static const IVar *istate_find_c(const IState *s, const char *name) {
    assert(s != NULL);
    assert(name != NULL);
    for (uint32_t i = s->var_count; i > 0u; i--) {
        if (strcmp(s->vars[i - 1u].name, name) == 0) {
            return &s->vars[i - 1u];
        }
    }
    return NULL;
}

static int32_t istate_find_idx(const IState *s, const char *name) {
    assert(s != NULL);
    assert(name != NULL);
    for (uint32_t i = s->var_count; i > 0u; i--) {
        if (strcmp(s->vars[i - 1u].name, name) == 0) {
            return (int32_t)(i - 1u);
        }
    }
    return -1;
}

static bool luf_find_ro(const IState *s, uint32_t x, uint32_t *out_root, __int128 *out_delta) {
    assert(s != NULL);
    assert(x < s->var_count);
    uint32_t cur = x;
    __int128 sum = 0;
    for (uint32_t step = 0u; step < s->var_count; step++) {
        int32_t p = s->luf_parent[cur];
        if (p < 0 || (uint32_t)p >= s->var_count || (uint32_t)p == cur) {
            *out_root = cur;
            *out_delta = sum;
            return true;
        }
        sum += (__int128)s->luf_delta[cur];
        cur = (uint32_t)p;
    }
    return false;
}

static bool luf_diff_idx(const IState *s, uint32_t a, uint32_t b, int64_t *out_c) {
    uint32_t ra = 0u;
    uint32_t rb = 0u;
    __int128 da = 0;
    __int128 db = 0;
    if (!luf_find_ro(s, a, &ra, &da) || !luf_find_ro(s, b, &rb, &db) || ra != rb) {
        return false;
    }
    __int128 d = da - db;
    if (!i128_fits_i64(d, d)) { return false; }
    *out_c = (int64_t)d;
    return true;
}

static bool luf_diff(const IState *s, const char *a, const char *b, int64_t *out_c) {
    int32_t ia = istate_find_idx(s, a);
    int32_t ib = istate_find_idx(s, b);
    if (ia < 0 || ib < 0) { return false; }
    return luf_diff_idx(s, (uint32_t)ia, (uint32_t)ib, out_c);
}

static void luf_compress(IState *s, uint32_t x) {
    uint32_t root = 0u;
    __int128 sum = 0;
    if (!luf_find_ro(s, x, &root, &sum)) { return; }
    if (root != x && i128_fits_i64(sum, sum)) {
        s->luf_parent[x] = (int32_t)root;
        s->luf_delta[x] = (int64_t)sum;
    }
}

static void luf_union(IState *s, uint32_t x, uint32_t y, int64_t c) {
    assert(s != NULL);
    if (x >= s->var_count || y >= s->var_count || x == y) { return; }
    luf_compress(s, x);
    luf_compress(s, y);
    uint32_t rx = 0u;
    uint32_t ry = 0u;
    __int128 dx = 0;
    __int128 dy = 0;
    if (!luf_find_ro(s, x, &rx, &dx) || !luf_find_ro(s, y, &ry, &dy) || rx == ry) { return; }
    if (rx > ry) {
        __int128 d = dy + (__int128)c - dx;
        if (i128_fits_i64(d, d)) {
            s->luf_parent[rx] = (int32_t)ry;
            s->luf_delta[rx] = (int64_t)d;
        }
    } else {
        __int128 d = dx - (__int128)c - dy;
        if (i128_fits_i64(d, d)) {
            s->luf_parent[ry] = (int32_t)rx;
            s->luf_delta[ry] = (int64_t)d;
        }
    }
}

static void luf_detach(IState *s, uint32_t x) {
    assert(s != NULL);
    if (x >= s->var_count) { return; }
    uint32_t rx = 0u;
    __int128 dx = 0;
    if (!luf_find_ro(s, x, &rx, &dx) || s->var_count <= 1u) {
        s->luf_parent[x] = (int32_t)x;
        s->luf_delta[x] = 0;
        return;
    }
    size_t mark = s->arena->offset_bytes;
    uint32_t *peers = (uint32_t *)arena_alloc(s->arena, sizeof(uint32_t) * (size_t)s->var_count);
    __int128 *pdeltas = (__int128 *)arena_alloc(s->arena, sizeof(__int128) * (size_t)s->var_count);
    uint32_t pcnt = 0u;
    for (uint32_t i = 0u; i < s->var_count; i++) {
        if (i == x) { continue; }
        uint32_t ri = 0u;
        __int128 di = 0;
        if (luf_find_ro(s, i, &ri, &di) && ri == rx) {
            peers[pcnt] = i;
            pdeltas[pcnt] = di;
            pcnt += 1u;
        }
    }
    if (pcnt > 0u) {
        uint32_t nr = peers[0];
        __int128 nd = pdeltas[0];
        s->luf_parent[nr] = (int32_t)nr;
        s->luf_delta[nr] = 0;
        for (uint32_t k = 1u; k < pcnt; k++) {
            uint32_t j = peers[k];
            __int128 rel = pdeltas[k] - nd;
            if (i128_fits_i64(rel, rel)) {
                s->luf_parent[j] = (int32_t)nr;
                s->luf_delta[j] = (int64_t)rel;
            } else {
                s->luf_parent[j] = (int32_t)j;
                s->luf_delta[j] = 0;
            }
        }
    }
    s->arena->offset_bytes = mark;
    s->luf_parent[x] = (int32_t)x;
    s->luf_delta[x] = 0;
}

static void luf_reset_all(IState *s, uint32_t count) {
    for (uint32_t k = 0u; k < count; k++) {
        s->luf_parent[k] = (int32_t)k;
        s->luf_delta[k] = 0;
    }
}

static void luf_join_states(IState *dst, const IState *a, const IState *b, uint32_t base_vars) {
    if (base_vars <= 1u) {
        luf_reset_all(dst, base_vars);
        return;
    }
    size_t mark = dst->arena->offset_bytes;
    uint32_t *p_i = (uint32_t *)arena_alloc(dst->arena, sizeof(uint32_t) * (size_t)base_vars);
    uint32_t *p_j = (uint32_t *)arena_alloc(dst->arena, sizeof(uint32_t) * (size_t)base_vars);
    int64_t *p_d = (int64_t *)arena_alloc(dst->arena, sizeof(int64_t) * (size_t)base_vars);
    uint32_t cnt = 0u;
    for (uint32_t i = 0u; i < base_vars; i++) {
        for (uint32_t j = i + 1u; j < base_vars; j++) {
            int64_t da = 0;
            int64_t db = 0;
            if (luf_diff_idx(a, j, i, &da) && luf_diff_idx(b, j, i, &db) && da == db) {
                p_i[cnt] = i;
                p_j[cnt] = j;
                p_d[cnt] = da;
                cnt += 1u;
                break;
            }
        }
    }
    luf_reset_all(dst, base_vars);
    for (uint32_t k = 0u; k < cnt; k++) {
        luf_union(dst, p_j[k], p_i[k], p_d[k]);
    }
    dst->arena->offset_bytes = mark;
}

static void istate_invalidate_var(IState *s, const char *name, bool keep_lt_len);

static void istate_push(IState *s, const char *name, const TypeRef *ty, Interval range) {
    assert(s != NULL);
    assert(name != NULL);
    istate_invalidate_var(s, name, false);
    if (!istate_ensure_var_cap(s, s->var_count + 1u)) { return; }
    uint32_t idx = s->var_count++;
    IVar *v = &s->vars[idx];
    memset(v, 0, sizeof(*v));
    strncpy(v->name, name, RAIN_IDENT_LEN_MAX - 1u);
    v->var_type = ty;
    if (is_int_scalar_type(ty)) {
        Interval m = iv_meet(range, iv_type_top(ty));
        v->range = (m.lo <= m.hi) ? m : iv_type_top(ty);
    } else {
        v->range = range;
    }
    int64_t cap = container_max_len(ty);
    v->is_container = (cap > 0);
    v->max_len = cap;
    v->len_range = container_reset_len(v);
    s->luf_parent[idx] = (int32_t)idx;
    s->luf_delta[idx] = 0;
}

static void istate_pop_to(IState *s, uint32_t base_v) {
    assert(s != NULL);
    assert(base_v <= s->var_count);
    while (s->var_count > base_v) {
        luf_detach(s, s->var_count - 1u);
        s->var_count -= 1u;
        istate_invalidate_var(s, s->vars[s->var_count].name, false);
    }
}

static bool fact_eq(const RelFact *a, const RelFact *b) {
    return a->kind == b->kind && a->offset == b->offset &&
           strcmp(a->lhs, b->lhs) == 0 && strcmp(a->rhs, b->rhs) == 0;
}

static void istate_add_fact(IState *s, RelFactKind kind, const char *lhs,
                            const char *rhs, int64_t offset) {
    assert(s != NULL);
    RelFact rf;
    memset(&rf, 0, sizeof(rf));
    rf.kind = kind;
    strncpy(rf.lhs, lhs, RAIN_IDENT_LEN_MAX - 1u);
    strncpy(rf.rhs, rhs, RAIN_IDENT_LEN_MAX - 1u);
    rf.offset = offset;
    for (uint32_t i = 0u; i < s->fact_count; i++) {
        if (fact_eq(&s->facts[i], &rf)) { return; }
    }
    if (istate_ensure_fact_cap(s, s->fact_count + 1u)) {
        s->facts[s->fact_count++] = rf;
    }
}

static bool iv_path_overlaps(const char *a, const char *b) {
    if (a == NULL || b == NULL || a[0] == '\0' || b[0] == '\0') { return false; }
    size_t la = strlen(a);
    size_t lb = strlen(b);
    if (la == lb) { return memcmp(a, b, la) == 0; }
    if (la < lb) { return memcmp(a, b, la) == 0 && b[la] == '.'; }
    return memcmp(a, b, lb) == 0 && a[lb] == '.';
}

static bool iv_expr_path_depth(const Expr *e, char out[RAIN_IDENT_LEN_MAX], uint32_t depth) {
    if (e == NULL || depth >= 16u) { return false; }
    if (e->kind == EX_VAR) {
        size_t n = strlen(e->u.var_name);
        if (n == 0u || n >= RAIN_IDENT_LEN_MAX) { return false; }
        memcpy(out, e->u.var_name, n + 1u);
        return true;
    }
    if (e->kind == EX_FIELD) {
        char base[RAIN_IDENT_LEN_MAX];
        if (!iv_expr_path_depth(e->u.field.base, base, depth + 1u)) { return false; }
        size_t bl = strlen(base);
        size_t fl = strlen(e->u.field.field_name);
        if (fl == 0u || bl + 1u + fl >= RAIN_IDENT_LEN_MAX) { return false; }
        memcpy(out, base, bl);
        out[bl] = '.';
        memcpy(out + bl + 1u, e->u.field.field_name, fl + 1u);
        return true;
    }
    return false;
}

static bool iv_expr_path(const Expr *e, char out[RAIN_IDENT_LEN_MAX]) {
    return iv_expr_path_depth(e, out, 0u);
}

static int64_t fact_len_lo(const IState *s, const char *cpath) {
    int64_t best = 0;
    for (uint32_t i = 0u; i < s->fact_count; i++) {
        const RelFact *f = &s->facts[i];
        if (f->kind == RF_LEN_GE_CONST && strcmp(f->lhs, cpath) == 0 && f->offset > best) {
            best = f->offset;
        }
    }
    return best;
}

static void istate_invalidate_var(IState *s, const char *name, bool keep_lt_len) {
    assert(s != NULL);
    assert(name != NULL);
    int32_t vidx = istate_find_idx(s, name);
    if (vidx >= 0 && !keep_lt_len) {
        luf_detach(s, (uint32_t)vidx);
        s->vars[vidx].ver += 1u;
    }
    uint32_t out = 0u;
    for (uint32_t i = 0u; i < s->fact_count; i++) {
        const RelFact *f = &s->facts[i];
        bool drop = false;
        if (f->kind == RF_LEN_GE_CONST) {
            if (iv_path_overlaps(f->lhs, name) && !keep_lt_len) { drop = true; }
        } else {
            drop = iv_path_overlaps(f->lhs, name);
            if (iv_path_overlaps(f->rhs, name)) {
                if (!keep_lt_len || f->kind != RF_VAR_LT_LEN) { drop = true; }
            }
        }
        if (!drop) { s->facts[out++] = *f; }
    }
    s->fact_count = out;
    for (uint32_t i = 0u; i < s->var_count; i++) {
        if (iv_path_overlaps(s->vars[i].len_of, name)) {
            if (keep_lt_len) {
                istate_add_fact(s, RF_VAR_LE_LEN, s->vars[i].name, s->vars[i].len_of, 0);
            }
            s->vars[i].len_of[0] = '\0';
        }
    }
}

static bool extract_len_target(const IState *s, const Expr *e, char out[RAIN_IDENT_LEN_MAX]) {
    if (e == NULL) { return false; }
    if (e->kind == EX_VAR) {
        const IVar *v = istate_find_c(s, e->u.var_name);
        if (v != NULL && v->len_of[0] != '\0') {
            strncpy(out, v->len_of, RAIN_IDENT_LEN_MAX - 1u);
            out[RAIN_IDENT_LEN_MAX - 1u] = '\0';
            return true;
        }
        return false;
    }
    if (e->kind == EX_CALL && e->u.call.callee_mod[0] == '\0' && e->u.call.arg_count == 1u) {
        const char *c = e->u.call.callee;
        if (strcmp(c, "bytes_len") == 0 || strcmp(c, "buf_len") == 0 ||
            strcmp(c, "slice_len") == 0 || strcmp(c, "list_len") == 0 ||
            strcmp(c, "array_len") == 0) {
            const Expr *a0 = e->u.call.args[0].expr;
            if (iv_expr_path(a0, out)) { return true; }
        }
    }
    return false;
}

static bool eval_static_const_int(const Program *prog, const IState *s,
                                  const Expr *e, int64_t *out) {
    if (e == NULL) { return false; }
    if (e->kind == EX_INT) {
        if (e->u.int_value > (uint64_t)INT64_MAX) { return false; }
        *out = (int64_t)e->u.int_value;
        return true;
    }
    if (e->kind == EX_VAR && s != NULL) {
        const IVar *v = istate_find_c(s, e->u.var_name);
        if (v != NULL && v->range.lo == v->range.hi &&
            i128_fits_i64(v->range.lo, v->range.lo)) {
            *out = (int64_t)v->range.lo;
            return true;
        }
    }
    if (e->kind == EX_TYPE_ARG || e->kind == EX_VAR) {
        const char *nm = (e->kind == EX_TYPE_ARG) ? e->u.type_arg_name : e->u.var_name;
        const ConstDef *cd = find_const_def(prog, nm);
        if (cd != NULL && cd->has_const_val && is_int_scalar_type(cd->type_ref) &&
            i128_fits_i64(cd->int_val, cd->int_val)) {
            *out = (int64_t)cd->int_val;
            return true;
        }
    }
    if (e->kind == EX_CALL && e->u.call.callee_mod[0] == '\0' &&
        strcmp(e->u.call.callee, "wire_size") == 0 && e->u.call.arg_count == 1u) {
        const StructDef *sd = find_struct_def(prog, e->u.call.args[0].expr->u.type_arg_name);
        if (sd != NULL && sd->wire_endian != WIRE_NONE) {
            *out = (int64_t)wire_struct_byte_size(prog, sd, 0u);
            return true;
        }
    }
    if (e->kind == EX_CALL && e->u.call.callee_mod[0] == '\0' &&
        strcmp(e->u.call.callee, "array_len") == 0 && e->u.call.arg_count == 1u &&
        is_array_type(e->u.call.args[0].expr->resolved_type)) {
        *out = (int64_t)array_type_len(e->u.call.args[0].expr->resolved_type);
        return true;
    }
    return false;
}

static bool extract_var_plus_const(const Program *prog, const IState *s, const Expr *e,
                                   char var[RAIN_IDENT_LEN_MAX], int64_t *off) {
    if (e == NULL) { return false; }
    if (e->resolved_type != NULL && strcmp(e->resolved_type->name, "Int") != 0) {
        return false;
    }
    if (e->kind == EX_VAR && find_const_def(prog, e->u.var_name) == NULL) {
        strncpy(var, e->u.var_name, RAIN_IDENT_LEN_MAX - 1u);
        var[RAIN_IDENT_LEN_MAX - 1u] = '\0';
        *off = 0;
        return true;
    }
    if (e->kind == EX_BINARY && (e->u.binary.op == TK_PLUS || e->u.binary.op == TK_MINUS)) {
        const Expr *l = e->u.binary.lhs;
        const Expr *r = e->u.binary.rhs;
        int64_t cv = 0;
        if (l->kind == EX_VAR && eval_static_const_int(prog, s, r, &cv)) {
            if (e->u.binary.op == TK_MINUS && cv == INT64_MIN) { return false; }
            strncpy(var, l->u.var_name, RAIN_IDENT_LEN_MAX - 1u);
            var[RAIN_IDENT_LEN_MAX - 1u] = '\0';
            *off = (e->u.binary.op == TK_MINUS) ? -cv : cv;
            return true;
        }
        if (e->u.binary.op == TK_PLUS && r->kind == EX_VAR &&
            eval_static_const_int(prog, s, l, &cv)) {
            strncpy(var, r->u.var_name, RAIN_IDENT_LEN_MAX - 1u);
            var[RAIN_IDENT_LEN_MAX - 1u] = '\0';
            *off = cv;
            return true;
        }
    }
    return false;
}

static bool find_var_lt_len_direct(const IState *s, const char *v, const char *c,
                                   __int128 need_off, __int128 *out_rel) {
    for (uint32_t i = 0u; i < s->fact_count; i++) {
        const RelFact *f = &s->facts[i];
        if (strcmp(f->lhs, v) != 0 || strcmp(f->rhs, c) != 0) { continue; }
        if (f->kind == RF_VAR_LT_LEN && (__int128)f->offset >= need_off) {
            *out_rel = (__int128)f->offset + 1;
            return true;
        }
        if (f->kind == RF_VAR_LE_LEN && (__int128)f->offset > need_off) {
            *out_rel = (__int128)f->offset;
            return true;
        }
    }
    const IVar *iv = istate_find_c(s, v);
    if (iv != NULL && strcmp(iv->len_of, c) == 0 && need_off < 0) {
        *out_rel = 0;
        return true;
    }
    return false;
}

static bool find_var_lt_len_trans(const IState *s, const char *v, const char *c,
                                  int32_t vi, RelLenWit *wit) {
    for (uint32_t i = 0u; i < s->fact_count; i++) {
        const RelFact *f = &s->facts[i];
        if (f->kind != RF_VAR_LT_VAR || strcmp(f->lhs, v) != 0) { continue; }
        const IVar *u = istate_find_c(s, f->rhs);
        int32_t ai = istate_find_idx(s, f->rhs);
        if (u != NULL && strcmp(u->len_of, c) == 0) {
            *wit = (RelLenWit){true, 3u, vi, ai, 0, 1};
            return true;
        }
        for (uint32_t j = 0u; j < s->fact_count; j++) {
            const RelFact *g = &s->facts[j];
            if ((g->kind == RF_VAR_LE_LEN || g->kind == RF_VAR_LT_LEN) &&
                g->offset >= 0 && strcmp(g->lhs, f->rhs) == 0 && strcmp(g->rhs, c) == 0) {
                __int128 ro = (__int128)g->offset + (g->kind == RF_VAR_LT_LEN ? 1 : 0);
                *wit = (RelLenWit){true, 3u, vi, ai, ro, 1};
                return true;
            }
        }
    }
    return false;
}

static bool find_var_lt_len_wit(const IState *s, const char *v, const char *c,
                                int64_t need_off, RelLenWit *wit) {
    int32_t vi = istate_find_idx(s, v);
    __int128 ro = 0;
    if (find_var_lt_len_direct(s, v, c, (__int128)need_off, &ro)) {
        *wit = (RelLenWit){true, 1u, vi, vi, ro, 0};
        return true;
    }
    if (vi >= 0) {
        for (uint32_t j = 0u; j < s->var_count; j++) {
            int64_t d = 0;
            if (j != (uint32_t)vi && istate_find_idx(s, s->vars[j].name) == (int32_t)j &&
                luf_diff_idx(s, (uint32_t)vi, j, &d)) {
                __int128 eff = (__int128)d + (__int128)need_off;
                if (find_var_lt_len_direct(s, s->vars[j].name, c, eff, &ro)) {
                    *wit = (RelLenWit){true, 2u, vi, (int32_t)j, ro, 0};
                    return true;
                }
            }
        }
    }
    if (need_off > 0) { return false; }
    return find_var_lt_len_trans(s, v, c, vi, wit);
}

static bool find_var_le_len_direct(const IState *s, const char *v, const char *c,
                                   __int128 need_off, __int128 *out_rel) {
    const IVar *iv = istate_find_c(s, v);
    if (need_off <= 0 && iv != NULL && strcmp(iv->len_of, c) == 0) {
        *out_rel = 0;
        return true;
    }
    for (uint32_t i = 0u; i < s->fact_count; i++) {
        const RelFact *f = &s->facts[i];
        if (strcmp(f->lhs, v) != 0 || strcmp(f->rhs, c) != 0) { continue; }
        if (f->kind == RF_VAR_LE_LEN && (__int128)f->offset >= need_off) {
            *out_rel = (__int128)f->offset;
            return true;
        }
        if (f->kind == RF_VAR_LT_LEN && (__int128)f->offset + 1 >= need_off) {
            *out_rel = (__int128)f->offset + 1;
            return true;
        }
    }
    return false;
}

static bool find_var_le_len_wit(const IState *s, const char *v, const char *c,
                                int64_t need_off, RelLenWit *wit) {
    int32_t vi = istate_find_idx(s, v);
    __int128 ro = 0;
    if (find_var_le_len_direct(s, v, c, (__int128)need_off, &ro)) {
        *wit = (RelLenWit){true, 1u, vi, vi, ro, 0};
        return true;
    }
    if (vi >= 0) {
        for (uint32_t j = 0u; j < s->var_count; j++) {
            int64_t d = 0;
            if (j != (uint32_t)vi && istate_find_idx(s, s->vars[j].name) == (int32_t)j &&
                luf_diff_idx(s, (uint32_t)vi, j, &d)) {
                __int128 eff = (__int128)d + (__int128)need_off;
                if (find_var_le_len_direct(s, s->vars[j].name, c, eff, &ro)) {
                    *wit = (RelLenWit){true, 2u, vi, (int32_t)j, ro, 0};
                    return true;
                }
            }
        }
    }
    if (need_off > 0) { return false; }
    for (uint32_t i = 0u; i < s->fact_count; i++) {
        const RelFact *f = &s->facts[i];
        if ((f->kind == RF_VAR_LE_VAR || f->kind == RF_VAR_LT_VAR) &&
            strcmp(f->lhs, v) == 0 && find_var_le_len_direct(s, f->rhs, c, 0, &ro)) {
            int64_t gap = (f->kind == RF_VAR_LT_VAR) ? 1 : 0;
            *wit = (RelLenWit){true, 3u, vi, istate_find_idx(s, f->rhs), ro, gap};
            return true;
        }
    }
    return false;
}

static bool has_var_rel(const IState *s, RelFactKind kind, const char *a, const char *b) {
    for (uint32_t i = 0u; i < s->fact_count; i++) {
        const RelFact *f = &s->facts[i];
        if (f->kind == kind && strcmp(f->lhs, a) == 0 && strcmp(f->rhs, b) == 0) {
            return true;
        }
    }
    return false;
}

static Interval builtin_return_iv(const Program *prog, const IState *s, const Expr *e) {
    if (e->u.call.callee_mod[0] != '\0') { return iv_type_top(e->resolved_type); }
    const char *c = e->u.call.callee;
    if (strcmp(c, "wire_size") == 0 && e->u.call.arg_count == 1u) {
        const StructDef *sd = find_struct_def(prog, e->u.call.args[0].expr->u.type_arg_name);
        if (sd != NULL && sd->wire_endian != WIRE_NONE) {
            return iv_const((int64_t)wire_struct_byte_size(prog, sd, 0u));
        }
    }
    if (strcmp(c, "array_len") == 0 && e->u.call.arg_count == 1u &&
        is_array_type(e->u.call.args[0].expr->resolved_type)) {
        return iv_const((rain_i128)array_type_len(e->u.call.args[0].expr->resolved_type));
    }
    if ((strcmp(c, "bytes_len") == 0 || strcmp(c, "buf_len") == 0 ||
         strcmp(c, "slice_len") == 0 || strcmp(c, "list_len") == 0) &&
        e->u.call.arg_count == 1u) {
        char cpath[RAIN_IDENT_LEN_MAX];
        if (iv_expr_path(e->u.call.args[0].expr, cpath)) {
            const IVar *v = istate_find_c(s, cpath);
            if (v != NULL && v->is_container) { return v->len_range; }
            int64_t flo = fact_len_lo(s, cpath);
            if (flo > 0) {
                int64_t cap = container_max_len(e->u.call.args[0].expr->resolved_type);
                return iv_make(flo, cap > flo ? cap : RAIN_LIST_MAX_LEN);
            }
        }
    }
    const BuiltinSpec *spec = builtin_spec_find(c);
    if (spec != NULL && (spec->flags & BF_HAS_IV) != 0u) {
        return iv_make(spec->iv_lo, spec->iv_hi);
    }
    return iv_type_top(e->resolved_type);
}

static bool is_append_only_builtin(const char *c) {
    const BuiltinSpec *spec = builtin_spec_find(c);
    return spec != NULL && (spec->flags & BF_APPEND_ONLY) != 0u;
}

static Interval eval_expr_iv(IChecker *ic, Expr *e, IState *s, bool check_ops);

static const char *len_fn_for_type(const TypeRef *ty) {
    if (ty == NULL) { return "slice_len"; }
    if (is_array_type(ty)) { return "array_len"; }
    if (strcmp(ty->name, "ByteBuf") == 0) { return "buf_len"; }
    if (strcmp(ty->name, "Bytes") == 0) { return "bytes_len"; }
    if (strcmp(ty->name, "List") == 0) { return "list_len"; }
    return "slice_len";
}

static const char *len_arg_prefix(const TypeRef *ty) {
    if (ty == NULL) { return ""; }
    if (is_array_type(ty) || strcmp(ty->name, "ByteBuf") == 0 ||
        strcmp(ty->name, "Bytes") == 0 || strcmp(ty->name, "List") == 0) {
        return "read ";
    }
    return "";
}

static void cert_fprint_json_str(FILE *out, const char *s) {
    fputc('"', out);
    if (s != NULL) {
        for (const unsigned char *p = (const unsigned char *)s; *p != '\0'; p++) {
            if (*p == '"' || *p == '\\') {
                fputc('\\', out);
                fputc((int)*p, out);
            } else if (*p < 0x20u) {
                fprintf(out, "\\u%04x", (unsigned)*p);
            } else {
                fputc((int)*p, out);
            }
        }
    }
    fputc('"', out);
}

static void cert_fprint_i128(FILE *out, __int128 v) {
    char buf[48];
    unsigned __int128 uv = 0u;
    if (v < 0) {
        fputc('-', out);
        uv = (unsigned __int128)(-(v + 1)) + 1u;
    } else {
        uv = (unsigned __int128)v;
    }
    uint32_t n = 0u;
    do {
        buf[n++] = (char)('0' + (int)(uv % 10u));
        uv /= 10u;
    } while (uv != 0u && n < 47u);
    while (n > 0u) { fputc(buf[--n], out); }
}

static void cert_fprint_var(FILE *out, const IState *s, int32_t idx) {
    if (s == NULL || idx < 0 || (uint32_t)idx >= s->var_count) {
        fputs("\"\"", out);
        return;
    }
    char tag[RAIN_IDENT_LEN_MAX + 16];
    snprintf(tag, sizeof(tag), "%s#%u", s->vars[idx].name, (unsigned)idx);
    cert_fprint_json_str(out, tag);
}

static bool luf_collect_chain(RainArena *a, const IState *s, uint32_t src, uint32_t dst,
                              CertLufEdge **out_edges, uint32_t *out_count) {
    assert(a != NULL);
    assert(s != NULL);
    if (src >= s->var_count || dst >= s->var_count) { return false; }
    if (src == dst) {
        *out_edges = NULL;
        *out_count = 0u;
        return true;
    }
    uint32_t cap = s->var_count;
    CertLufEdge *ea = (CertLufEdge *)arena_alloc(a, sizeof(CertLufEdge) * (size_t)cap);
    CertLufEdge *eb = (CertLufEdge *)arena_alloc(a, sizeof(CertLufEdge) * (size_t)cap);
    uint32_t na = 0u;
    uint32_t nb = 0u;
    uint32_t cur = src;
    for (uint32_t step = 0u; step < cap; step++) {
        int32_t p = s->luf_parent[cur];
        if (p < 0 || (uint32_t)p >= cap || (uint32_t)p == cur) { break; }
        ea[na++] = (CertLufEdge){cur, (uint32_t)p, (__int128)s->luf_delta[cur]};
        cur = (uint32_t)p;
    }
    uint32_t ra = cur;
    cur = dst;
    for (uint32_t step = 0u; step < cap; step++) {
        int32_t p = s->luf_parent[cur];
        if (p < 0 || (uint32_t)p >= cap || (uint32_t)p == cur) { break; }
        eb[nb++] = (CertLufEdge){cur, (uint32_t)p, (__int128)s->luf_delta[cur]};
        cur = (uint32_t)p;
    }
    if (ra != cur) { return false; }
    uint32_t total = na + nb;
    CertLufEdge *res = (CertLufEdge *)arena_alloc(a, sizeof(CertLufEdge) * (size_t)total);
    for (uint32_t k = 0u; k < na; k++) { res[k] = ea[k]; }
    for (uint32_t k = 0u; k < nb; k++) {
        CertLufEdge rev = eb[nb - 1u - k];
        res[na + k] = (CertLufEdge){rev.rhs, rev.lhs, -rev.delta};
    }
    *out_edges = res;
    *out_count = total;
    return true;
}

static void cert_fprint_luf_edges(FILE *out, const IState *s,
                                  const CertLufEdge *edges, uint32_t count) {
    fputc('[', out);
    for (uint32_t i = 0u; i < count; i++) {
        if (i > 0u) { fputc(',', out); }
        fputs("{\"lhs\":", out);
        cert_fprint_var(out, s, (int32_t)edges[i].lhs);
        fputs(",\"rhs\":", out);
        cert_fprint_var(out, s, (int32_t)edges[i].rhs);
        fputs(",\"delta\":", out);
        cert_fprint_i128(out, edges[i].delta);
        fputc('}', out);
    }
    fputc(']', out);
}

static void cert_record_drop(IChecker *ic, uint32_t line, uint32_t col, const char *kind) {
    assert(ic != NULL);
    assert(ic->dropped_count != NULL);
    (*ic->dropped_count)++;
    char msg[160];
    snprintf(msg, sizeof(msg), "cannot emit certificate for proved %s site", kind);
    diag_add(ic->dl, "R902", line, col, msg,
             "every proved Wuffs/LUF site must emit a verifiable Lean certificate");
}

static const char *prov_origin_name(uint8_t k) {
    switch (k) {
        case PROV_CONST: return "const";
        case PROV_ASSIGN: return "assign";
        case PROV_BRANCH_GUARD: return "branch_guard";
        case PROV_LOOP_COND: return "loop_cond";
        case PROV_BUILTIN: return "builtin_range";
        default: return "param";
    }
}

static void cert_fprint_prov(FILE *out, const IState *s, int32_t var_idx) {
    fputs(",\"prov\":{", out);
    if (s != NULL && var_idx >= 0 && (uint32_t)var_idx < s->var_count) {
        const IVar *v = &s->vars[var_idx];
        fputs("\"origin\":", out);
        cert_fprint_json_str(out, prov_origin_name(v->origin_kind));
        fprintf(out, ",\"guard_line\":%u,\"var\":", (unsigned)v->origin_line);
        cert_fprint_json_str(out, v->name);
        fprintf(out, ",\"var_ver\":%u}", (unsigned)v->ver);
    } else {
        fputs("\"origin\":\"const\",\"guard_line\":0,\"var\":\"\",\"var_ver\":0}", out);
    }
}

static const char *lookup_mod_sha256(const Program *prog, const char *mod) {
    if (prog == NULL || mod == NULL) { return ""; }
    for (uint32_t i = 0u; i < prog->loaded_mod_sha_count; i++) {
        if (strcmp(prog->loaded_mod_shas[i].module_name, mod) == 0) {
            return prog->loaded_mod_shas[i].sha256;
        }
    }
    return "";
}

static void cert_begin(IChecker *ic, const char *kind, uint32_t line, uint32_t col) {
    if ((*ic->cert_count)++ > 0u) { fputs(",\n", ic->cert_out); }
    const char *mod = ic->prog->module_name;
    bool from_other = ic->fn_origin_mod != NULL && ic->fn_origin_mod[0] != '\0' &&
                      strcmp(ic->fn_origin_mod, mod) != 0;
    const char *sha = from_other ? lookup_mod_sha256(ic->prog, ic->fn_origin_mod)
                                 : ic->prog->source_sha256;
    fputs("  {\"kind\":", ic->cert_out);
    cert_fprint_json_str(ic->cert_out, kind);
    fputs(",\"module\":", ic->cert_out);
    cert_fprint_json_str(ic->cert_out, from_other ? ic->fn_origin_mod : mod);
    fputs(",\"source_sha256\":", ic->cert_out);
    cert_fprint_json_str(ic->cert_out, sha);
    fputs(",\"fn\":", ic->cert_out);
    cert_fprint_json_str(ic->cert_out, ic->fn_name != NULL ? ic->fn_name : "");
    fprintf(ic->cert_out, ",\"line\":%u,\"col\":%u", (unsigned)line, (unsigned)col);
}

static void cert_fprint_ab_iv(FILE *out, Interval a, Interval b) {
    fputs(",\"a_lo\":", out);
    cert_fprint_i128(out, a.lo);
    fputs(",\"a_hi\":", out);
    cert_fprint_i128(out, a.hi);
    fputs(",\"b_lo\":", out);
    cert_fprint_i128(out, b.lo);
    fputs(",\"b_hi\":", out);
    cert_fprint_i128(out, b.hi);
}

static void cert_emit_arith(IChecker *ic, const IState *s, uint32_t line, uint32_t col,
                            const char *op, Interval a, Interval b, int32_t li, int32_t ri) {
    if (ic->cert_out == NULL || ic->dry_depth > 0u) { return; }
    (*ic->proved_count)++;
    size_t emark = ic->arena->offset_bytes;
    CertLufEdge *edges = NULL;
    uint32_t ecount = 0u;
    if (strcmp(op, "sub_luf") == 0 && s != NULL && li >= 0 && ri >= 0) {
        if (!luf_collect_chain(ic->arena, s, (uint32_t)li, (uint32_t)ri, &edges, &ecount)) {
            cert_record_drop(ic, line, col, "arith_safe");
            ic->arena->offset_bytes = emark;
            return;
        }
    }
    cert_begin(ic, "arith_safe", line, col);
    fputs(",\"op\":", ic->cert_out);
    cert_fprint_json_str(ic->cert_out, op);
    cert_fprint_ab_iv(ic->cert_out, a, b);
    fputs(",\"lhs_var\":", ic->cert_out);
    cert_fprint_var(ic->cert_out, s, li);
    fputs(",\"rhs_var\":", ic->cert_out);
    cert_fprint_var(ic->cert_out, s, ri);
    fputs(",\"luf_edges\":", ic->cert_out);
    cert_fprint_luf_edges(ic->cert_out, s, edges, ecount);
    cert_fprint_prov(ic->cert_out, s, li >= 0 ? li : ri);
    fputc('}', ic->cert_out);
    ic->arena->offset_bytes = emark;
}

static void cert_emit_bounded_arith(IChecker *ic, const IState *s, uint32_t line, uint32_t col,
                                    const char *op, Interval a, Interval b,
                                    rain_i128 wlo, rain_i128 whi, int32_t pvar) {
    if (ic->cert_out == NULL || ic->dry_depth > 0u) { return; }
    (*ic->proved_count)++;
    cert_begin(ic, "bounded_arith_safe", line, col);
    fputs(",\"op\":", ic->cert_out);
    cert_fprint_json_str(ic->cert_out, op);
    cert_fprint_ab_iv(ic->cert_out, a, b);
    fputs(",\"w_lo\":", ic->cert_out);
    cert_fprint_i128(ic->cert_out, wlo);
    fputs(",\"w_hi\":", ic->cert_out);
    cert_fprint_i128(ic->cert_out, whi);
    cert_fprint_prov(ic->cert_out, s, pvar);
    fputc('}', ic->cert_out);
}

static void cert_emit_width(IChecker *ic, uint32_t line, uint32_t col,
                            Interval v, rain_i128 wlo, rain_i128 whi) {
    if (ic->cert_out == NULL || ic->dry_depth > 0u) { return; }
    (*ic->proved_count)++;
    cert_begin(ic, "width_fits", line, col);
    fputs(",\"v_lo\":", ic->cert_out);
    cert_fprint_i128(ic->cert_out, v.lo);
    fputs(",\"v_hi\":", ic->cert_out);
    cert_fprint_i128(ic->cert_out, v.hi);
    fputs(",\"w_lo\":", ic->cert_out);
    cert_fprint_i128(ic->cert_out, wlo);
    fputs(",\"w_hi\":", ic->cert_out);
    cert_fprint_i128(ic->cert_out, whi);
    cert_fprint_prov(ic->cert_out, NULL, -1);
    fputc('}', ic->cert_out);
}

static void cert_emit_index(IChecker *ic, const IState *s, uint32_t line, uint32_t col,
                            const Expr *idx, Interval idx_iv, const IndexCertData *d) {
    if (ic->cert_out == NULL || ic->dry_depth > 0u) { return; }
    (*ic->proved_count)++;
    const RelLenWit *wit = &d->wit;
    int32_t prov_var = idx->kind == EX_VAR ? istate_find_idx(s, idx->u.var_name) : -1;
    const char *mode = "interval";
    int32_t iv = -1;
    int32_t av = -1;
    __int128 rel_off = 0;
    int64_t tgap = 0;
    size_t emark = ic->arena->offset_bytes;
    CertLufEdge *edges = NULL;
    uint32_t ecount = 0u;
    if (wit->ok) {
        iv = wit->var_idx;
        av = wit->anchor_idx;
        rel_off = wit->rel_off;
        tgap = wit->trans_gap;
        if (wit->kind == 1u) { mode = "rel_direct"; }
        else if (wit->kind == 2u) {
            mode = "luf_rel";
            if (iv < 0 || av < 0 ||
                !luf_collect_chain(ic->arena, s, (uint32_t)iv, (uint32_t)av, &edges, &ecount)) {
                cert_record_drop(ic, line, col, "index_bounds");
                ic->arena->offset_bytes = emark;
                return;
            }
        } else if (wit->kind == 3u) { mode = "trans_rel"; }
    }
    cert_begin(ic, "index_bounds", line, col);
    if (d->swap_peer != NULL) {
        fprintf(ic->cert_out, ",\"swap_peer\":{\"line\":%u,\"col\":%u}",
                d->swap_peer->line, d->swap_peer->col);
    }
    fputs(",\"i_lo\":", ic->cert_out);
    cert_fprint_i128(ic->cert_out, idx_iv.lo);
    fputs(",\"i_hi\":", ic->cert_out);
    cert_fprint_i128(ic->cert_out, idx_iv.hi);
    fprintf(ic->cert_out, ",\"len_lo\":%lld,\"witness_mode\":", (long long)d->len_lo);
    cert_fprint_json_str(ic->cert_out, mode);
    fputs(",\"idx_var\":", ic->cert_out);
    cert_fprint_var(ic->cert_out, s, iv);
    fputs(",\"anchor_var\":", ic->cert_out);
    cert_fprint_var(ic->cert_out, s, av);
    fprintf(ic->cert_out, ",\"expr_offset\":%lld,\"rel_offset\":", (long long)d->expr_off);
    cert_fprint_i128(ic->cert_out, rel_off);
    fprintf(ic->cert_out, ",\"trans_gap\":%lld,\"luf_edges\":", (long long)tgap);
    cert_fprint_luf_edges(ic->cert_out, s, edges, ecount);
    cert_fprint_prov(ic->cert_out, s, iv >= 0 ? iv : prov_var);
    fputc('}', ic->cert_out);
    ic->arena->offset_bytes = emark;
}

static const char *sub_ord_mode_name(SubOrdMode m) {
    switch (m) {
        case SUB_ORD_INTERVAL: return "interval";
        case SUB_ORD_SAME_VAR: return "same_var";
        case SUB_ORD_LUF: return "luf";
        case SUB_ORD_REL: return "rel";
        case SUB_ORD_END_LEN_DIRECT: return "end_is_len_direct";
        case SUB_ORD_END_LEN_LUF: return "end_is_len_luf";
        case SUB_ORD_END_LEN_TRANS: return "end_is_len_trans";
        default: return "interval";
    }
}

static const char *sub_hi_mode_name(SubHiMode m) {
    switch (m) {
        case SUB_HI_INTERVAL: return "interval";
        case SUB_HI_END_LEN: return "end_is_len";
        case SUB_HI_REL_DIRECT: return "rel_direct";
        case SUB_HI_LUF_REL: return "luf_rel";
        case SUB_HI_TRANS_REL: return "trans_rel";
        default: return "interval";
    }
}

static void cert_emit_subslice(IChecker *ic, const IState *s, uint32_t line, uint32_t col,
                               const SubsliceCertData *d) {
    if (ic->cert_out == NULL || ic->dry_depth > 0u) { return; }
    (*ic->proved_count)++;
    size_t emark = ic->arena->offset_bytes;
    CertLufEdge *oe = NULL;
    CertLufEdge *he = NULL;
    uint32_t oc = 0u;
    uint32_t hc = 0u;
    bool ord_luf = (d->ord_mode == SUB_ORD_LUF || d->ord_mode == SUB_ORD_END_LEN_LUF);
    bool drop = false;
    if (d->ord_mode == SUB_ORD_LUF) {
        drop = d->e_var < 0 || d->s_var < 0 ||
               !luf_collect_chain(ic->arena, s, (uint32_t)d->e_var,
                                  (uint32_t)d->s_var, &oe, &oc);
    } else if (d->ord_mode == SUB_ORD_END_LEN_LUF) {
        drop = d->s_var < 0 || d->ord_anchor < 0 ||
               !luf_collect_chain(ic->arena, s, (uint32_t)d->s_var,
                                  (uint32_t)d->ord_anchor, &oe, &oc);
    }
    if (!drop && d->hi_mode == SUB_HI_LUF_REL) {
        drop = d->e_var < 0 || d->hi_anchor < 0 ||
               !luf_collect_chain(ic->arena, s, (uint32_t)d->e_var,
                                  (uint32_t)d->hi_anchor, &he, &hc);
    }
    if (drop) {
        cert_record_drop(ic, line, col, "subslice_bounds");
        ic->arena->offset_bytes = emark;
        return;
    }
    cert_begin(ic, "subslice_bounds", line, col);
    fputs(",\"s_lo\":", ic->cert_out);
    cert_fprint_i128(ic->cert_out, d->st_iv.lo);
    fputs(",\"s_hi\":", ic->cert_out);
    cert_fprint_i128(ic->cert_out, d->st_iv.hi);
    fputs(",\"e_lo\":", ic->cert_out);
    cert_fprint_i128(ic->cert_out, d->en_iv.lo);
    fputs(",\"e_hi\":", ic->cert_out);
    cert_fprint_i128(ic->cert_out, d->en_iv.hi);
    fprintf(ic->cert_out, ",\"len_lo\":%lld,\"need_len\":%lld,\"ord_mode\":",
            (long long)d->len_lo, (long long)d->need_len);
    cert_fprint_json_str(ic->cert_out, sub_ord_mode_name(d->ord_mode));
    fputs(",\"hi_mode\":", ic->cert_out);
    cert_fprint_json_str(ic->cert_out, sub_hi_mode_name(d->hi_mode));
    fputs(",\"s_var\":", ic->cert_out);
    cert_fprint_var(ic->cert_out, s, d->s_var);
    fputs(",\"e_var\":", ic->cert_out);
    cert_fprint_var(ic->cert_out, s, d->e_var);
    fputs(",\"ord_anchor_var\":", ic->cert_out);
    cert_fprint_var(ic->cert_out, s, d->ord_anchor);
    fputs(",\"hi_anchor_var\":", ic->cert_out);
    cert_fprint_var(ic->cert_out, s, d->hi_anchor);
    fprintf(ic->cert_out, ",\"s_off\":%lld,\"e_off\":%lld,\"ord_rel_offset\":",
            (long long)d->s_off, (long long)d->e_off);
    cert_fprint_i128(ic->cert_out, d->ord_rel_off);
    fputs(",\"hi_rel_offset\":", ic->cert_out);
    cert_fprint_i128(ic->cert_out, d->hi_rel_off);
    fputs(",\"luf_edges\":", ic->cert_out);
    cert_fprint_luf_edges(ic->cert_out, s, ord_luf ? oe : he, ord_luf ? oc : hc);
    fputs(",\"hi_luf_edges\":", ic->cert_out);
    cert_fprint_luf_edges(ic->cert_out, s, ord_luf ? he : NULL, ord_luf ? hc : 0u);
    cert_fprint_prov(ic->cert_out, s, d->e_var >= 0 ? d->e_var : d->s_var);
    fputc('}', ic->cert_out);
    ic->arena->offset_bytes = emark;
}

static void fmt_i128_bound(rain_i128 v, char *buf, size_t cap) {
    if (v == (rain_i128)INT64_MIN) {
        snprintf(buf, cap, "INT64_MIN");
    } else if (v == (rain_i128)INT64_MAX) {
        snprintf(buf, cap, "INT64_MAX");
    } else {
        i128_to_str(v, buf, cap);
    }
}

static void fmt_iv_fact(char *dst, size_t n, const char *name, Interval iv) {
    char lbuf[64];
    char hbuf[64];
    fmt_i128_bound(iv.lo, lbuf, sizeof(lbuf));
    fmt_i128_bound(iv.hi, hbuf, sizeof(hbuf));
    snprintf(dst, n, "%s in [%s, %s]", name, lbuf, hbuf);
}

static void build_index_proof_goal(const IState *s, const Expr *base, const Expr *idx,
                                   Interval idx_iv, int64_t len_lo, bool ok_lo, bool ok_hi,
                                   ProofGoal *g) {
    char bpath[RAIN_IDENT_LEN_MAX];
    bool has_bp = iv_expr_path(base, bpath);
    const char *bn = has_bp ? bpath : "expr";
    const char *in = (idx->kind == EX_VAR) ? idx->u.var_name : "idx";
    const char *lf = len_fn_for_type(base->resolved_type);
    const char *lp = len_arg_prefix(base->resolved_type);
    char buf[160];
    snprintf(buf, sizeof(buf), "0 <= %s && %s < %s(%s%s)", in, in, lf, lp, bn);
    proof_goal_init(g, buf);
    fmt_iv_fact(buf, sizeof(buf), in, idx_iv);
    proof_goal_add_est(g, buf);
    if (ok_lo) {
        snprintf(buf, sizeof(buf), "0 <= %s", in);
        proof_goal_add_est(g, buf);
    } else {
        snprintf(buf, sizeof(buf), "0 <= %s", in);
        proof_goal_add_miss(g, buf);
    }
    if (ok_hi) {
        snprintf(buf, sizeof(buf), "%s < %s(%s%s)", in, lf, lp, bn);
        proof_goal_add_est(g, buf);
    } else {
        RelLenWit lw = {0};
        if (has_bp && idx->kind == EX_VAR &&
            find_var_le_len_wit(s, idx->u.var_name, bpath, 0, &lw)) {
            snprintf(buf, sizeof(buf), "%s <= %s(%s%s)", in, lf, lp, bn);
            proof_goal_add_est(g, buf);
        } else if (len_lo > 0) {
            snprintf(buf, sizeof(buf), "%s(%s%s) >= %lld", lf, lp, bn, (long long)len_lo);
            proof_goal_add_est(g, buf);
        }
        snprintf(buf, sizeof(buf), "%s < %s(%s%s)", in, lf, lp, bn);
        proof_goal_add_miss(g, buf);
    }
}

static void build_subslice_proof_goal(const Expr *e, const SubsliceCertData *d, ProofGoal *g) {
    const Expr *base = e->u.subslice.base;
    const Expr *se = e->u.subslice.start;
    const Expr *ee = e->u.subslice.end;
    char bpath[RAIN_IDENT_LEN_MAX];
    const char *bn = iv_expr_path(base, bpath) ? bpath : "expr";
    const char *sn = (se->kind == EX_VAR) ? se->u.var_name : "start";
    const char *en = (ee->kind == EX_VAR) ? ee->u.var_name : "end";
    const char *lf = len_fn_for_type(base->resolved_type);
    const char *lp = len_arg_prefix(base->resolved_type);
    char buf[160];
    snprintf(buf, sizeof(buf), "0 <= %s && %s <= %s && %s <= %s(%s%s)",
             sn, sn, en, en, lf, lp, bn);
    proof_goal_init(g, buf);
    fmt_iv_fact(buf, sizeof(buf), sn, d->st_iv);
    proof_goal_add_est(g, buf);
    fmt_iv_fact(buf, sizeof(buf), en, d->en_iv);
    proof_goal_add_est(g, buf);
    if (!d->ok_lo) {
        snprintf(buf, sizeof(buf), "0 <= %s", sn);
        proof_goal_add_miss(g, buf);
    }
    if (d->ok_ord) {
        snprintf(buf, sizeof(buf), "%s <= %s", sn, en);
        proof_goal_add_est(g, buf);
    } else {
        snprintf(buf, sizeof(buf), "%s <= %s", sn, en);
        proof_goal_add_miss(g, buf);
    }
    if (d->ok_hi) {
        snprintf(buf, sizeof(buf), "%s <= %s(%s%s)", en, lf, lp, bn);
        proof_goal_add_est(g, buf);
    } else {
        snprintf(buf, sizeof(buf), "%s <= %s(%s%s)", en, lf, lp, bn);
        proof_goal_add_miss(g, buf);
    }
}

static void build_width_proof_goal(const char *label, Interval iv,
                                   rain_i128 slo, rain_i128 shi, ProofGoal *g) {
    char lbuf[64], hbuf[64], buf[160];
    i128_to_str(slo, lbuf, sizeof(lbuf));
    i128_to_str(shi, hbuf, sizeof(hbuf));
    snprintf(buf, sizeof(buf), "%s in [%s, %s]", label, lbuf, hbuf);
    proof_goal_init(g, buf);
    fmt_iv_fact(buf, sizeof(buf), label, iv);
    proof_goal_add_est(g, buf);
    if (iv.lo < slo) {
        snprintf(buf, sizeof(buf), "%s >= %s", label, lbuf);
        proof_goal_add_miss(g, buf);
    }
    if (iv.hi > shi) {
        snprintf(buf, sizeof(buf), "%s <= %s", label, hbuf);
        proof_goal_add_miss(g, buf);
    }
}

static void build_arith_proof_goal(const char *lhs, const char *sym, const char *rhs,
                                   Interval a, Interval b, rain_i128 lo, rain_i128 hi,
                                   rain_i128 tlo, rain_i128 thi, ProofGoal *g) {
    char tl[64], th[64], buf[160];
    fmt_i128_bound(tlo, tl, sizeof(tl));
    fmt_i128_bound(thi, th, sizeof(th));
    snprintf(buf, sizeof(buf), "%s %s %s in [%s, %s]", lhs, sym, rhs, tl, th);
    proof_goal_init(g, buf);
    fmt_iv_fact(buf, sizeof(buf), lhs, a);
    proof_goal_add_est(g, buf);
    fmt_iv_fact(buf, sizeof(buf), rhs, b);
    proof_goal_add_est(g, buf);
    if (lo < tlo) {
        snprintf(buf, sizeof(buf), "%s %s %s >= %s", lhs, sym, rhs, tl);
        proof_goal_add_miss(g, buf);
    }
    if (hi > thi) {
        snprintf(buf, sizeof(buf), "%s %s %s <= %s", lhs, sym, rhs, th);
        proof_goal_add_miss(g, buf);
    }
}

static bool prove_index_upper(const Program *prog, const IState *s, const char *cpath,
                              const Expr *idx, Interval idx_iv, IndexCertData *d) {
    const IVar *cv = istate_find_c(s, cpath);
    if (cv != NULL && cv->len_range.lo > (rain_i128)d->len_lo &&
        i128_fits_i64(cv->len_range.lo, cv->len_range.lo)) {
        d->len_lo = (int64_t)cv->len_range.lo;
    }
    int64_t flo = fact_len_lo(s, cpath);
    if (flo > d->len_lo) { d->len_lo = flo; }
    if (idx_iv.hi < (rain_i128)d->len_lo) { return true; }
    char ivar[RAIN_IDENT_LEN_MAX];
    if (!extract_var_plus_const(prog, s, idx, ivar, &d->expr_off)) { return false; }
    if (d->expr_off < 0) { return find_var_le_len_wit(s, ivar, cpath, 0, &d->wit); }
    return find_var_lt_len_wit(s, ivar, cpath, d->expr_off, &d->wit);
}

static void check_index_bounds(IChecker *ic, Expr *e, const IState *s, Interval idx_iv) {
    if (ic->dry_depth > 0u) { return; }
    const Expr *base = e->u.index_expr.base;
    if (base->resolved_type != NULL &&
        (strcmp(base->resolved_type->name, "Arena") == 0 ||
         strcmp(base->resolved_type->name, "FrozenArena") == 0)) {
        return;
    }
    bool ok_lo = (idx_iv.lo >= 0);
    bool ok_hi = false;
    IndexCertData d = {0};
    const Expr *idx = e->u.index_expr.index;
    if (is_array_type(base->resolved_type)) {
        d.len_lo = (int64_t)array_type_len(base->resolved_type);
        ok_hi = idx_iv.hi < (rain_i128)d.len_lo;
    }
    char cpath[RAIN_IDENT_LEN_MAX];
    bool has_cp = iv_expr_path(base, cpath);
    if (base->kind == EX_STR) {
        d.len_lo = (int64_t)decoded_str_len_iv(base->u.str_lit.bytes, base->u.str_lit.length);
        ok_hi = idx_iv.hi < (rain_i128)d.len_lo;
    } else if (has_cp) {
        ok_hi = prove_index_upper(ic->prog, s, cpath, idx, idx_iv, &d);
    }
    if (!ok_lo || !ok_hi) {
        const char *bn = has_cp ? cpath : "expr";
        const char *in = (idx->kind == EX_VAR) ? idx->u.var_name : "idx";
        const char *lf = len_fn_for_type(base->resolved_type);
        const char *lp = len_arg_prefix(base->resolved_type);
        char hint[220];
        snprintf(hint, sizeof(hint),
                 "guard with 'if %s >= 0 and %s < %s(%s%s)' before indexing %s[%s]",
                 in, in, lf, lp, bn, bn, in);
        ProofGoal goal;
        build_index_proof_goal(s, base, idx, idx_iv, d.len_lo, ok_lo, ok_hi, &goal);
        diag_add_proof(ic->dl, "R504", e->line, e->col,
                       "cannot prove index is within bounds [0, len)", hint, &goal);
    } else {
        cert_emit_index(ic, s, e->line, e->col, idx, idx_iv, &d);
    }
}

static Interval subslice_len_iv(const Program *prog, const IState *s, const Expr *e) {
    char sv[RAIN_IDENT_LEN_MAX];
    char ev[RAIN_IDENT_LEN_MAX];
    int64_t soff = 0;
    int64_t eoff = 0;
    if (extract_var_plus_const(prog, s, e->u.subslice.start, sv, &soff) &&
        extract_var_plus_const(prog, s, e->u.subslice.end, ev, &eoff)) {
        int64_t vdiff = 0;
        if (strcmp(sv, ev) == 0 || luf_diff(s, ev, sv, &vdiff)) {
            __int128 diff = (__int128)vdiff + (__int128)eoff - (__int128)soff;
            if (diff >= 0 && diff <= RAIN_BYTES_MAX_LEN) { return iv_const((int64_t)diff); }
        }
    }
    int64_t sc = 0;
    int64_t ec = 0;
    if (eval_static_const_int(prog, s, e->u.subslice.start, &sc) &&
        eval_static_const_int(prog, s, e->u.subslice.end, &ec) && ec >= sc) {
        __int128 diff = (__int128)ec - (__int128)sc;
        if (diff <= RAIN_BYTES_MAX_LEN) { return iv_const((int64_t)diff); }
    }
    return iv_make(0, RAIN_BYTES_MAX_LEN);
}

static void resolve_subslice_ord(IChecker *ic, const Expr *e, const IState *s,
                                 SubsliceCertData *d) {
    const Expr *se = e->u.subslice.start;
    const Expr *ee = e->u.subslice.end;
    if (i128_sat_sub(d->en_iv.lo, d->st_iv.hi) >= (rain_i128)d->need_len) {
        d->ok_ord = true;
        d->ord_mode = SUB_ORD_INTERVAL;
        return;
    }
    char sv[RAIN_IDENT_LEN_MAX];
    char ev[RAIN_IDENT_LEN_MAX];
    int64_t soff = 0;
    int64_t eoff = 0;
    if (!extract_var_plus_const(ic->prog, s, se, sv, &soff) ||
        !extract_var_plus_const(ic->prog, s, ee, ev, &eoff)) {
        return;
    }
    int64_t vdiff = 0;
    if (strcmp(sv, ev) == 0 && (__int128)eoff - (__int128)soff >= (__int128)d->need_len) {
        d->ok_ord = true;
        d->ord_mode = SUB_ORD_SAME_VAR;
        d->s_var = istate_find_idx(s, sv);
        d->e_var = d->s_var;
        d->s_off = soff;
        d->e_off = eoff;
    } else if (luf_diff(s, ev, sv, &vdiff) &&
               (__int128)vdiff + (__int128)eoff - (__int128)soff >= (__int128)d->need_len) {
        d->ok_ord = true;
        d->ord_mode = SUB_ORD_LUF;
        d->s_var = istate_find_idx(s, sv);
        d->e_var = istate_find_idx(s, ev);
        d->s_off = soff;
        d->e_off = eoff;
    } else if (d->need_len == 0 && soff == 0 && eoff == 0 &&
               (has_var_rel(s, RF_VAR_LE_VAR, sv, ev) ||
                has_var_rel(s, RF_VAR_LT_VAR, sv, ev))) {
        d->ok_ord = true;
        d->ord_mode = SUB_ORD_REL;
        d->s_var = istate_find_idx(s, sv);
        d->e_var = istate_find_idx(s, ev);
    }
}

static void resolve_subslice_hi(IChecker *ic, const Expr *e, const IState *s,
                                SubsliceCertData *d) {
    const Expr *base = e->u.subslice.base;
    const Expr *se = e->u.subslice.start;
    const Expr *ee = e->u.subslice.end;
    if (base->kind == EX_STR) {
        uint32_t dlen = decoded_str_len_iv(base->u.str_lit.bytes, base->u.str_lit.length);
        d->len_lo = (int64_t)dlen;
        if (d->en_iv.hi <= (rain_i128)d->len_lo) { d->ok_hi = true; d->hi_mode = SUB_HI_INTERVAL; }
        return;
    }
    char cname[RAIN_IDENT_LEN_MAX];
    if (is_array_type(base->resolved_type)) {
        d->len_lo = (int64_t)array_type_len(base->resolved_type);
        if (d->en_iv.hi <= (rain_i128)d->len_lo) { d->ok_hi = true; d->hi_mode = SUB_HI_INTERVAL; }
        if (!iv_expr_path(base, cname)) { return; }
    } else if (!iv_expr_path(base, cname)) {
        return;
    }
    const IVar *cv = istate_find_c(s, cname);
    if (cv != NULL && cv->len_range.lo > (rain_i128)d->len_lo &&
        i128_fits_i64(cv->len_range.lo, cv->len_range.lo)) {
        d->len_lo = (int64_t)cv->len_range.lo;
    }
    int64_t flo = fact_len_lo(s, cname);
    if (flo > d->len_lo) { d->len_lo = flo; }
    if (d->en_iv.hi <= (rain_i128)d->len_lo) {
        d->ok_hi = true;
        d->hi_mode = SUB_HI_INTERVAL;
    }
    char rc[RAIN_IDENT_LEN_MAX];
    char sv[RAIN_IDENT_LEN_MAX];
    char ev[RAIN_IDENT_LEN_MAX];
    int64_t soff = 0;
    int64_t eoff = 0;
    if (extract_len_target(s, ee, rc) && strcmp(rc, cname) == 0) {
        if (!d->ok_hi) { d->ok_hi = true; d->hi_mode = SUB_HI_END_LEN; }
        RelLenWit swit = {0};
        if (!d->ok_ord && d->need_len == 0 &&
            extract_var_plus_const(ic->prog, s, se, sv, &soff) &&
            find_var_le_len_wit(s, sv, cname, soff, &swit)) {
            d->ok_ord = true;
            d->s_var = swit.var_idx;
            d->ord_anchor = swit.anchor_idx;
            d->s_off = soff;
            d->ord_rel_off = swit.rel_off;
            d->ord_mode = swit.kind == 1u ? SUB_ORD_END_LEN_DIRECT
                        : swit.kind == 2u ? SUB_ORD_END_LEN_LUF : SUB_ORD_END_LEN_TRANS;
        }
    }
    RelLenWit hwit = {0};
    if (!d->ok_hi && extract_var_plus_const(ic->prog, s, ee, ev, &eoff) &&
        find_var_le_len_wit(s, ev, cname, eoff, &hwit)) {
        d->ok_hi = true;
        d->e_var = hwit.var_idx;
        d->hi_anchor = hwit.anchor_idx;
        d->e_off = eoff;
        d->hi_rel_off = hwit.rel_off;
        d->hi_mode = hwit.kind == 1u ? SUB_HI_REL_DIRECT
                   : hwit.kind == 2u ? SUB_HI_LUF_REL : SUB_HI_TRANS_REL;
    }
}

static void resolve_subslice_witness(IChecker *ic, const Expr *e, const IState *s,
                                     Interval st_iv, Interval en_iv, int64_t need_len,
                                     SubsliceCertData *d) {
    memset(d, 0, sizeof(*d));
    d->st_iv = st_iv;
    d->en_iv = en_iv;
    d->need_len = need_len;
    d->s_var = -1;
    d->e_var = -1;
    d->ord_anchor = -1;
    d->hi_anchor = -1;
    d->ok_lo = (st_iv.lo >= 0 && st_iv.lo <= st_iv.hi && en_iv.lo <= en_iv.hi && need_len >= 0);
    resolve_subslice_ord(ic, e, s, d);
    resolve_subslice_hi(ic, e, s, d);
}

static void check_subslice_bounds(IChecker *ic, const Expr *e, const IState *s,
                                  Interval st_iv, Interval en_iv) {
    if (ic->dry_depth > 0u) { return; }
    SubsliceCertData d;
    resolve_subslice_witness(ic, e, s, st_iv, en_iv, 0, &d);
    if (!d.ok_lo || !d.ok_ord || !d.ok_hi) {
        const Expr *base = e->u.subslice.base;
        const Expr *se = e->u.subslice.start;
        const Expr *ee = e->u.subslice.end;
        char bpath[RAIN_IDENT_LEN_MAX];
        const char *bn = iv_expr_path(base, bpath) ? bpath : "expr";
        const char *sn = (se->kind == EX_VAR) ? se->u.var_name : "start";
        const char *en = (ee->kind == EX_VAR) ? ee->u.var_name : "end";
        const char *lf = len_fn_for_type(base->resolved_type);
        const char *lp = len_arg_prefix(base->resolved_type);
        char hint[240];
        snprintf(hint, sizeof(hint),
                 "guard with 'if %s >= 0 and %s <= %s and %s <= %s(%s%s)' before %s[%s .. %s]",
                 sn, sn, en, en, lf, lp, bn, bn, sn, en);
        ProofGoal goal;
        build_subslice_proof_goal(e, &d, &goal);
        diag_add_proof(ic->dl, "R504", e->line, e->col,
                       "cannot prove subslice bounds 0 <= start <= end <= len", hint, &goal);
    } else {
        cert_emit_subslice(ic, s, e->line, e->col, &d);
    }
}

static void check_width_cast_fits(IChecker *ic, const TypeRef *dst, const Expr *src_expr,
                                  Interval iv, uint32_t line, uint32_t col) {
    if (!is_int_scalar_type(dst) || ic->dry_depth > 0u) { return; }
    rain_i128 slo = 0;
    rain_i128 shi = 0;
    if (!type_int_bounds128(dst, &slo, &shi)) { return; }
    if (iv.lo < slo || iv.hi > shi) {
        char lbuf[64], hbuf[64], msg[220], hint[240];
        i128_to_str(slo, lbuf, sizeof(lbuf));
        i128_to_str(shi, hbuf, sizeof(hbuf));
        const char *label = (src_expr != NULL && src_expr->kind == EX_VAR)
                                ? src_expr->u.var_name : "val";
        snprintf(msg, sizeof(msg),
                 "cannot prove integer conversion '%s(%s)' fits in [%s, %s]",
                 dst->name, label, lbuf, hbuf);
        snprintf(hint, sizeof(hint),
                 "reject out-of-range with 'if %s < %s or %s > %s', "
                 "use cast_checked(%s, %s), or explicit truncation 'truncate(%s, %s)'",
                 label, lbuf, label, hbuf, dst->name, label, dst->name, label);
        ProofGoal goal;
        build_width_proof_goal(label, iv, slo, shi, &goal);
        diag_add_proof(ic->dl, "R505", line, col, msg, hint, &goal);
    } else {
        cert_emit_width(ic, line, col, iv, slo, shi);
    }
}

static void check_wire_view_len(IChecker *ic, const Expr *e, IState *s) {
    if (ic->dry_depth > 0u || e->u.call.arg_count != 2u) { return; }
    const StructDef *sd = find_struct_def(ic->prog, e->u.call.args[0].expr->u.type_arg_name);
    if (sd == NULL || sd->wire_endian == WIRE_NONE) { return; }
    int64_t need = (int64_t)wire_struct_byte_size(ic->prog, sd, 0u);
    const Expr *sl = e->u.call.args[1].expr;
    int64_t have_lo = 0;
    if (sl->kind == EX_VAR) {
        const IVar *cv = istate_find_c(s, sl->u.var_name);
        if (cv != NULL && cv->is_container && i128_fits_i64(cv->len_range.lo, cv->len_range.lo)) {
            have_lo = (int64_t)cv->len_range.lo;
        }
    } else if (sl->kind == EX_SUBSLICE) {
        Interval sliv = subslice_len_iv(ic->prog, s, sl);
        if (i128_fits_i64(sliv.lo, sliv.lo)) { have_lo = (int64_t)sliv.lo; }
    } else if (sl->kind == EX_CALL && sl->u.call.callee_mod[0] == '\0' &&
               strcmp(sl->u.call.callee, "str_slice") == 0 && sl->u.call.arg_count == 1u &&
               sl->u.call.args[0].expr->kind == EX_STR) {
        have_lo = (int64_t)decoded_str_len_iv(sl->u.call.args[0].expr->u.str_lit.bytes,
                                              sl->u.call.args[0].expr->u.str_lit.length);
    }
    if (have_lo < need) {
        char msg[200];
        snprintf(msg, sizeof(msg),
                 "cannot prove slice length >= wire_size(%s) (%lld bytes)",
                 sd->name, (long long)need);
        const char *sn = (sl->kind == EX_VAR) ? sl->u.var_name : "s";
        ProofGoal goal;
        char ob[160];
        snprintf(ob, sizeof(ob), "slice_len(%s) >= %lld", sn, (long long)need);
        proof_goal_init(&goal, ob);
        char est[128];
        snprintf(est, sizeof(est), "slice_len(%s) >= %lld", sn, (long long)have_lo);
        proof_goal_add_est(&goal, est);
        proof_goal_add_miss(&goal, ob);
        diag_add_proof(ic->dl, "R504", e->line, e->col, msg,
                       "guard 'if slice_len(s) >= wire_size(T)', "
                       "slice 'xs[off .. off + wire_size(T)]', "
                       "or use wire_view_checked(T, s)", &goal);
    } else if (ic->cert_out != NULL) {
        SubsliceCertData d;
        if (sl->kind == EX_SUBSLICE) {
            Interval st_iv = eval_expr_iv(ic, sl->u.subslice.start, s, false);
            Interval en_iv = eval_expr_iv(ic, sl->u.subslice.end, s, false);
            resolve_subslice_witness(ic, sl, s, st_iv, en_iv, need, &d);
            if (d.ok_lo && d.ok_ord && d.ok_hi) {
                cert_emit_subslice(ic, s, e->line, e->col, &d);
            } else {
                (*ic->proved_count)++;
                cert_record_drop(ic, e->line, e->col, "wire_view");
            }
        } else {
            memset(&d, 0, sizeof(d));
            d.st_iv = iv_const(0);
            d.en_iv = iv_const(have_lo);
            d.len_lo = have_lo;
            d.need_len = need;
            d.ord_mode = SUB_ORD_INTERVAL;
            d.hi_mode = SUB_HI_INTERVAL;
            d.s_var = -1;
            d.e_var = -1;
            d.ord_anchor = -1;
            d.hi_anchor = -1;
            cert_emit_subslice(ic, s, e->line, e->col, &d);
        }
    }
}

static void i128_mul_bounds(rain_i128 alo, rain_i128 ahi, rain_i128 blo, rain_i128 bhi,
                            rain_i128 *out_lo, rain_i128 *out_hi) {
    rain_i128 p[4] = {
        i128_sat_mul(alo, blo), i128_sat_mul(alo, bhi),
        i128_sat_mul(ahi, blo), i128_sat_mul(ahi, bhi)
    };
    rain_i128 lo = p[0];
    rain_i128 hi = p[0];
    for (uint32_t k = 1u; k < 4u; k++) {
        if (p[k] < lo) { lo = p[k]; }
        if (p[k] > hi) { hi = p[k]; }
    }
    *out_lo = lo;
    *out_hi = hi;
}

static void apply_cond_fact_at(IChecker *ic, IState *s, const Expr *cond, bool truth,
                               uint32_t line, uint8_t origin);

static void join_short_circuit_state(IState *s, const IState *rs, uint32_t base_vars) {
    for (uint32_t k = 0u; k < base_vars; k++) {
        s->vars[k].range = iv_join(s->vars[k].range, rs->vars[k].range);
        s->vars[k].len_range = iv_join(s->vars[k].len_range, rs->vars[k].len_range);
        if (strcmp(s->vars[k].len_of, rs->vars[k].len_of) != 0) {
            s->vars[k].len_of[0] = '\0';
        }
    }
    uint32_t out = 0u;
    for (uint32_t i = 0u; i < s->fact_count; i++) {
        const RelFact *f = &s->facts[i];
        bool in_rhs = false;
        for (uint32_t j = 0u; j < rs->fact_count; j++) {
            if (fact_eq(f, &rs->facts[j])) { in_rhs = true; break; }
        }
        if (in_rhs) { s->facts[out++] = *f; }
    }
    s->fact_count = out;
    luf_join_states(s, s, rs, base_vars);
}

static Interval bitwise_nonneg_upper(const TypeRef *ty, Interval a, Interval b) {
    if (a.lo < 0 || b.lo < 0) { return iv_type_top(ty); }
    rain_i128 top = a.hi > b.hi ? a.hi : b.hi;
    if (top > (rain_i128)UINT64_MAX) { return iv_type_top(ty); }
    uint64_t mx = (uint64_t)top;
    uint64_t mask = 0u;
    while (mask < mx && mask != UINT64_MAX) {
        mask = (mask << 1u) | 1u;
    }
    return iv_clamp_type(ty, 0, (rain_i128)mask);
}

static void check_binary_arith_diag(IChecker *ic, Expr *e, TokKind op, bool safe,
                                    Interval a, Interval b, rain_i128 lo, rain_i128 hi,
                                    rain_i128 tlo, rain_i128 thi) {
    e->u.binary.arith_proved_safe = safe;
    if (!safe && (ic->effs & EFF_PANIC) == 0u) {
        const TypeRef *ty = e->resolved_type;
        bool is_i64 = (ty == NULL || strcmp(ty->name, "Int") == 0);
        const char *sym = (op == TK_PLUS) ? "+" : (op == TK_MINUS) ? "-" : "*";
        const char *ln = (e->u.binary.lhs->kind == EX_VAR) ? e->u.binary.lhs->u.var_name : "lhs";
        const char *rn = (e->u.binary.rhs->kind == EX_VAR) ? e->u.binary.rhs->u.var_name : "rhs";
        char msg[180];
        char hint[240];
        snprintf(msg, sizeof(msg), "arithmetic '%s' cannot be proved overflow-free", sym);
        bool has_field = (e->u.binary.lhs->kind == EX_FIELD || e->u.binary.rhs->kind == EX_FIELD);
        if (!is_i64) {
            snprintf(hint, sizeof(hint),
                     "add a guard proving bounds for %s, widen operands (e.g. Int(x)/u64(x)), "
                     "use +%%/-%%/*%% only for intentional wrapping, or add 'with Panic'",
                     ty->name);
        } else if (has_field) {
            snprintf(hint, sizeof(hint),
                     "bind struct field to a local 'let' before guarding, use add_checked/"
                     "sub_checked/mul_checked, +%%/-%%/*%% for wrapping, or 'with Panic'");
        } else {
            snprintf(hint, sizeof(hint),
                     "bound operands or handle overflow with *_checked (add_checked, sub_checked, "
                     "mul_checked); use +%%, -%%, *%% only for intentional wrapping, "
                     "or 'with Panic'");
        }
        ProofGoal goal;
        build_arith_proof_goal(ln, sym, rn, a, b, lo, hi, tlo, thi, &goal);
        diag_add_proof(ic->dl, "R503", e->line, e->col, msg, hint, &goal);
    } else if (!safe && e->u.binary.has_unmanaged_linear) {
        diag_add(ic->dl, "R201", e->line, e->col,
                 "unmanaged linear resource could leak on overflow trap",
                 "manage linear resources with 'with ... close' or 'defer' first");
    }
}

static Interval eval_binary_checked_arith(IChecker *ic, Expr *e, const IState *s,
                                          TokKind op, Interval a, Interval b, bool check_ops) {
    const TypeRef *ty = e->resolved_type;
    Interval tbounds = iv_type_top(ty);
    bool is_i64 = (ty == NULL || strcmp(ty->name, "Int") == 0);
    rain_i128 lo = 0;
    rain_i128 hi = 0;
    const char *cop = (op == TK_PLUS) ? "add" : (op == TK_MINUS) ? "sub" : "mul";
    int32_t li = -1;
    int32_t ri = -1;
    if (op == TK_PLUS) {
        lo = i128_sat_add(a.lo, b.lo);
        hi = i128_sat_add(a.hi, b.hi);
    } else if (op == TK_MINUS) {
        lo = i128_sat_sub(a.lo, b.hi);
        hi = i128_sat_sub(a.hi, b.lo);
        bool base_ok = (lo >= tbounds.lo && hi <= tbounds.hi);
        if (e->u.binary.lhs->kind == EX_VAR && e->u.binary.rhs->kind == EX_VAR) {
            const char *la = e->u.binary.lhs->u.var_name;
            const char *rb = e->u.binary.rhs->u.var_name;
            int64_t ldiff = 0;
            if (is_i64 && luf_diff(s, la, rb, &ldiff)) {
                lo = (rain_i128)ldiff;
                hi = (rain_i128)ldiff;
                if (!base_ok) {
                    cop = "sub_luf";
                    li = istate_find_idx(s, la);
                    ri = istate_find_idx(s, rb);
                }
            } else if (has_var_rel(s, RF_VAR_LT_VAR, rb, la) && lo < 1) {
                lo = 1;
                if (!base_ok) { cop = "sub_rel"; ri = istate_find_idx(s, rb); }
            } else if (has_var_rel(s, RF_VAR_LE_VAR, rb, la) && lo < 0) {
                lo = 0;
                if (!base_ok) { cop = "sub_rel"; ri = istate_find_idx(s, rb); }
            }
        }
    } else {
        i128_mul_bounds(a.lo, a.hi, b.lo, b.hi, &lo, &hi);
    }
    bool safe = (lo >= tbounds.lo && hi <= tbounds.hi);
    if (check_ops && ic->dry_depth == 0u) {
        check_binary_arith_diag(ic, e, op, safe, a, b, lo, hi, tbounds.lo, tbounds.hi);
        if (safe && is_i64) {
            cert_emit_arith(ic, s, e->line, e->col, cop, a, b, li, ri);
        } else if (safe) {
            cert_emit_bounded_arith(ic, s, e->line, e->col, cop, a, b, tbounds.lo, tbounds.hi, ri);
        }
    }
    return safe ? iv_make(lo, hi) : iv_clamp_type(ty, lo, hi);
}

static Interval eval_binary_shift_iv(const TypeRef *ty, TokKind op, Interval a, Interval b) {
    uint32_t bits = int_scalar_bits(ty);
    if (op == TK_SHR) {
        if (a.lo >= 0 && b.lo == b.hi && b.lo >= 0 && b.lo < (rain_i128)bits &&
            a.hi <= (rain_i128)UINT64_MAX) {
            uint32_t sh = (uint32_t)b.lo;
            return iv_clamp_type(ty, (rain_i128)((uint64_t)a.lo >> sh),
                                 (rain_i128)((uint64_t)a.hi >> sh));
        }
        if (a.lo >= 0) { return iv_clamp_type(ty, 0, a.hi); }
        return iv_type_top(ty);
    }
    if (a.lo >= 0 && b.lo == b.hi && b.lo >= 0 && b.lo < (rain_i128)bits) {
        uint32_t sh = (uint32_t)b.lo;
        rain_i128 f = (rain_i128)(UINT64_C(1) << sh);
        rain_i128 lo = i128_sat_mul(a.lo, f);
        rain_i128 hi = i128_sat_mul(a.hi, f);
        Interval tb = iv_type_top(ty);
        if (lo >= tb.lo && hi <= tb.hi) { return iv_make(lo, hi); }
    }
    return iv_type_top(ty);
}

static Interval eval_binary_iv(IChecker *ic, Expr *e, IState *s, bool check_ops) {
    TokKind op = e->u.binary.op;
    if (op == TK_AND || op == TK_OR) {
        (void)eval_expr_iv(ic, e->u.binary.lhs, s, check_ops);
        uint32_t base_v = s->var_count;
        size_t mark = ic->arena->offset_bytes;
        IState *rs = istate_clone(ic, s);
        apply_cond_fact_at(ic, rs, e->u.binary.lhs, op == TK_AND, e->line, PROV_BRANCH_GUARD);
        (void)eval_expr_iv(ic, e->u.binary.rhs, rs, check_ops);
        join_short_circuit_state(s, rs, base_v);
        ic->arena->offset_bytes = mark;
        return iv_top();
    }
    Interval a = eval_expr_iv(ic, e->u.binary.lhs, s, check_ops);
    Interval b = eval_expr_iv(ic, e->u.binary.rhs, s, check_ops);
    const TypeRef *ty = e->resolved_type;
    if (!is_int_scalar_type(ty)) { return iv_top(); }
    if (op == TK_AMP) {
        if (a.lo >= 0 && b.lo >= 0) { return iv_clamp_type(ty, 0, a.hi < b.hi ? a.hi : b.hi); }
        if (b.lo >= 0 && !is_unsigned_int_type(ty)) { return iv_clamp_type(ty, 0, b.hi); }
        if (a.lo >= 0 && !is_unsigned_int_type(ty)) { return iv_clamp_type(ty, 0, a.hi); }
        return iv_type_top(ty);
    }
    if (op == TK_PIPE || op == TK_CARET) { return bitwise_nonneg_upper(ty, a, b); }
    if (op == TK_SHL || op == TK_SHR) { return eval_binary_shift_iv(ty, op, a, b); }
    if (op == TK_PLUS_WRAP || op == TK_MINUS_WRAP || op == TK_STAR_WRAP) {
        rain_i128 lo = 0;
        rain_i128 hi = 0;
        if (op == TK_PLUS_WRAP) { lo = i128_sat_add(a.lo, b.lo); hi = i128_sat_add(a.hi, b.hi); }
        else if (op == TK_MINUS_WRAP) {
            lo = i128_sat_sub(a.lo, b.hi);
            hi = i128_sat_sub(a.hi, b.lo);
        } else {
            i128_mul_bounds(a.lo, a.hi, b.lo, b.hi, &lo, &hi);
        }
        Interval tb = iv_type_top(ty);
        return (lo >= tb.lo && hi <= tb.hi) ? iv_make(lo, hi) : tb;
    }
    if (op != TK_PLUS && op != TK_MINUS && op != TK_STAR) { return iv_type_top(ty); }
    return eval_binary_checked_arith(ic, e, s, op, a, b, check_ops);
}

static void istate_invalidate_when_aliases(IState *s, const char *name, bool keep_lt_len) {
    const IVar *src = istate_find_c(s, name);
    if (src == NULL || !src->is_when_cown || src->cown_type == NULL) { return; }
    const TypeRef *cty = src->cown_type;
    for (uint32_t i = 0u; i < s->var_count; i++) {
        IVar *v = &s->vars[i];
        if (!v->is_when_cown || strcmp(v->name, name) == 0 || !type_eq(v->cown_type, cty)) {
            continue;
        }
        istate_invalidate_var(s, v->name, keep_lt_len);
        if (keep_lt_len) {
            if (v->is_container) { v->len_range.hi = v->max_len; }
        } else {
            v->range = iv_type_top(v->var_type);
            v->len_of[0] = '\0';
            if (v->is_container) { v->len_range = container_reset_len(v); }
        }
    }
}

static const char *iv_root_var(const Expr *e);

static bool is_fn_value(const TypeRef *ty) {
    return ty != NULL && ty->fn_sig != NULL;
}

static CaptureSet all_captures(RainArena *arena, uint32_t count) {
    CaptureSet writes = {NULL, 0u};
    if (count == 0u) { return writes; }
    uint32_t nw = (count + 63u) / 64u;
    capset_ensure(arena, &writes, nw);
    for (uint32_t i = 0u; i < count; i++) {
        writes.words[i / 64u] |= UINT64_C(1) << (i % 64u);
    }
    return writes;
}

static void include_named_callback(CaptureSet *writes, const IState *s, const char *name) {
    const IVar *v = istate_find_c(s, name);
    if (v == NULL) {
        *writes = all_captures(s->arena, s->var_count);
        return;
    }
    if (v->callback_writes.word_count == 0u) { return; }
    capset_ensure(s->arena, writes, v->callback_writes.word_count);
    for (uint32_t i = 0u; i < v->callback_writes.word_count; i++) {
        writes->words[i] |= v->callback_writes.words[i];
    }
}

static CaptureSet callback_writes(const IState *s, const Expr *e) {
    CaptureSet writes = {NULL, 0u};
    if (e == NULL || !is_fn_value(e->resolved_type) || e->kind == EX_FN_REF) { return writes; }
    if (e->kind == EX_VAR) {
        include_named_callback(&writes, s, e->u.var_name);
    } else if (e->kind == EX_CLOSURE && e->u.closure != NULL) {
        const ClosureData *cd = e->u.closure;
        for (uint32_t k = 0u; k < cd->capture_count; k++) {
            const ClosureCapture *cc = &cd->captures[k];
            int32_t idx = istate_find_idx(s, cc->name);
            if (cc->is_mut && idx >= 0) {
                uint32_t u = (uint32_t)idx;
                capset_ensure(s->arena, &writes, u / 64u + 1u);
                writes.words[u / 64u] |= UINT64_C(1) << (u % 64u);
            }
            if (is_fn_value(cc->type_ref)) { include_named_callback(&writes, s, cc->name); }
        }
    } else {
        writes = all_captures(s->arena, s->var_count);
    }
    return writes;
}

static void modset_add(ModSet *ms, const char *name, bool len_changed);

static void apply_callback_writes(IState *s, CaptureSet writes, ModSet *ms) {
    assert(s != NULL);
    for (uint32_t i = 0u; i < s->var_count; i++) {
        if (!capset_has(&writes, i)) { continue; }
        IVar *v = &s->vars[i];
        bool shadowed = istate_find_idx(s, v->name) != (int32_t)i;
        if (ms != NULL) {
            if (shadowed) { ms->overflowed = true; }
            modset_add(ms, v->name, true);
        } else {
            if (shadowed) { luf_detach(s, i); }
            istate_invalidate_var(s, v->name, false);
            v->range = iv_type_top(v->var_type);
            v->len_of[0] = '\0';
            if (v->is_container) { v->len_range = container_reset_len(v); }
            istate_invalidate_when_aliases(s, v->name, false);
        }
    }
}

static const FnDef *iv_callee(const Program *prog, const Expr *e, bool *is_builtin) {
    const FnDef *fn = e->u.call.is_closure_call ? NULL :
        find_fn_def(prog, e->u.call.callee_mod, e->u.call.callee);
    *is_builtin = fn == NULL && !e->u.call.is_closure_call && e->u.call.callee_mod[0] == '\0';
    return fn;
}

static bool iv_arg_is_inout(const Expr *e, uint32_t i, const FnDef *fn, bool builtin) {
    const CallArg *arg = &e->u.call.args[i];
    if (e->u.call.is_closure_call) {
        const TypeRef *ty = e->u.call.closure_type;
        if (!is_fn_value(ty) || i >= ty->fn_sig->param_count) { return true; }
        return ty->fn_sig->param_modes[i] == MODE_INOUT;
    }
    return (fn != NULL && i < fn->param_count && fn->params[i].mode == MODE_INOUT) ||
           (builtin && builtin_param_mode(e->u.call.callee, i) == MODE_INOUT) ||
           (arg->has_explicit_mode && arg->mode == MODE_INOUT);
}

static void apply_callback_effects(IState *s, const Expr *e, ModSet *ms) {
    if (e->u.call.is_closure_call) {
        CaptureSet writes = {0};
        include_named_callback(&writes, s, e->u.call.callee);
        apply_callback_writes(s, writes, ms);
    }
    for (uint32_t i = 0u; i < e->u.call.arg_count; i++) {
        const Expr *arg = e->u.call.args[i].expr;
        if (arg != NULL && is_fn_value(arg->resolved_type)) {
            apply_callback_writes(s, callback_writes(s, arg), ms);
        }
    }
}

static void apply_call_side_effects(IChecker *ic, const Expr *e, IState *s) {
    const char *c = e->u.call.callee;
    bool is_builtin;
    const FnDef *fn = iv_callee(ic->prog, e, &is_builtin);
    apply_callback_effects(s, e, NULL);
    for (uint32_t i = 0u; i < e->u.call.arg_count; i++) {
        const CallArg *ca = &e->u.call.args[i];
        char apath[RAIN_IDENT_LEN_MAX];
        if (!iv_arg_is_inout(e, i, fn, is_builtin)) { continue; }
        if (!iv_expr_path(ca->expr, apath)) { continue; }
        if (is_builtin && (strcmp(c, "list_set") == 0 || strcmp(c, "list_swap") == 0)) { continue; }
        IVar *iv = istate_find(s, apath);
        if (is_builtin && is_append_only_builtin(c)) {
            istate_invalidate_var(s, apath, true);
            if (iv != NULL && iv->is_container) {
                iv->len_range.hi = iv->max_len;
            }
            istate_invalidate_when_aliases(s, apath, true);
        } else {
            istate_invalidate_var(s, apath, false);
            if (iv != NULL) {
                iv->range = iv_type_top(iv->var_type);
                iv->len_of[0] = '\0';
                if (iv->is_container) {
                    bool is_clr = is_builtin && (strcmp(c, "list_clear") == 0 ||
                                                 strcmp(c, "buf_clear") == 0);
                    iv->len_range = is_clr ? iv_const(0) : container_reset_len(iv);
                }
            }
            istate_invalidate_when_aliases(s, apath, false);
        }
    }
}

static Interval eval_unary_iv(IChecker *ic, Expr *e, IState *s, bool check_ops) {
    const TypeRef *ty = e->resolved_type;
    if (e->u.unary.op == TK_MINUS && e->u.unary.operand->kind == EX_INT) {
        rain_i128 mag = (rain_i128)e->u.unary.operand->u.int_value;
        Interval ov = iv_const(mag);
        Interval tb = iv_type_top(ty);
        rain_i128 val = -mag;
        bool safe = (val >= tb.lo && val <= tb.hi);
        if (check_ops && ic->dry_depth == 0u) {
            e->u.unary.neg_proved_safe = safe;
            if (safe && (ty == NULL || strcmp(ty->name, "Int") == 0)) {
                cert_emit_arith(ic, s, e->line, e->col, "neg", ov, iv_const(0), -1, -1);
            } else if (safe) {
                cert_emit_bounded_arith(ic, s, e->line, e->col, "neg", ov, iv_const(0),
                                        tb.lo, tb.hi, -1);
            }
        }
        return safe ? iv_const(val) : tb;
    }
    Interval ov = eval_expr_iv(ic, e->u.unary.operand, s, check_ops);
    if (e->u.unary.op != TK_MINUS || !is_int_scalar_type(ty)) {
        return iv_type_top(ty);
    }
    Interval tb = iv_type_top(ty);
    bool is_i64 = (strcmp(ty->name, "Int") == 0);
    rain_i128 lo = i128_sat_sub(0, ov.hi);
    rain_i128 hi = i128_sat_sub(0, ov.lo);
    bool safe = (lo >= tb.lo && hi <= tb.hi);
    if (check_ops && ic->dry_depth == 0u) {
        e->u.unary.neg_proved_safe = safe;
        if (safe && is_i64) {
            cert_emit_arith(ic, s, e->line, e->col, "neg", ov, iv_const(0), -1, -1);
        } else if (safe) {
            cert_emit_bounded_arith(ic, s, e->line, e->col, "neg", ov, iv_const(0),
                                    tb.lo, tb.hi, -1);
        } else if ((ic->effs & EFF_PANIC) == 0u) {
            const char *on = (e->u.unary.operand->kind == EX_VAR)
                ? e->u.unary.operand->u.var_name : "operand";
            char lbuf[64], ob[160];
            fmt_i128_bound(tb.lo, lbuf, sizeof(lbuf));
            snprintf(ob, sizeof(ob), "%s > %s", on, lbuf);
            ProofGoal goal;
            proof_goal_init(&goal, ob);
            char est[128];
            fmt_iv_fact(est, sizeof(est), on, ov);
            proof_goal_add_est(&goal, est);
            proof_goal_add_miss(&goal, ob);
            diag_add_proof(ic->dl, "R503", e->line, e->col,
                           "unary '-' cannot be proved overflow-free",
                           "guard operand > MIN or add 'with Panic'", &goal);
        } else if (e->u.unary.has_unmanaged_linear) {
            diag_add(ic->dl, "R201", e->line, e->col,
                     "unmanaged linear resource could leak on unary '-' overflow trap",
                     "manage linear resources with 'with ... close' or 'defer' first");
        }
    }
    return safe ? iv_make(lo, hi) : tb;
}

static Interval eval_const_ref_iv(const Program *prog, const char *name, const TypeRef *ty) {
    const ConstDef *cd = find_const_def(prog, name);
    if (cd != NULL && cd->has_const_val && is_int_scalar_type(cd->type_ref)) {
        return iv_const(cd->int_val);
    }
    return iv_type_top(ty);
}

static bool check_iv_block(IChecker *ic, Stmt **stmts, uint32_t count, IState *s);

static Interval eval_when_iv(IChecker *ic, const Expr *e, IState *s) {
    size_t mark = ic->arena->offset_bytes;
    LoopEdge *saved_edge = ic->edge;
    ic->edge = NULL;
    for (uint32_t a = 0u; a < e->u.when_ex.arm_count; a++) {
        const WhenArm *arm = &e->u.when_ex.arms[a];
        IState *ws = istate_clone(ic, s);
        for (uint32_t i = 0u; i < arm->cown_count; i++) {
            istate_push(ws, arm->cowns[i], arm->elem_types[i], iv_type_top(arm->elem_types[i]));
            IVar *wv = istate_find(ws, arm->cowns[i]);
            if (wv != NULL) { wv->is_when_cown = true; wv->cown_type = arm->elem_types[i]; }
        }
        (void)check_iv_block(ic, arm->body, arm->body_count, ws);
    }
    ic->edge = saved_edge;
    if (can_rewind_iv(ic, s, mark)) { ic->arena->offset_bytes = mark; }
    return iv_type_top(e->resolved_type);
}

static Interval eval_closure_iv(IChecker *ic, const Expr *e, IState *s) {
    assert(ic != NULL);
    assert(e != NULL);
    if (e->u.closure == NULL) { return iv_top(); }
    const ClosureData *cd = e->u.closure;
    size_t mark = ic->arena->offset_bytes;
    IState *cs = istate_clone(ic, s);
    apply_callback_writes(cs, callback_writes(s, e), NULL);
    for (uint32_t i = 0u; i < cd->param_count; i++) {
        istate_push(cs, cd->params[i].name, cd->params[i].type_ref,
                    iv_type_top(cd->params[i].type_ref));
        if (is_fn_value(cd->params[i].type_ref)) {
            IVar *v = istate_find(cs, cd->params[i].name);
            if (v != NULL) { v->callback_writes = all_captures(cs->arena, s->var_count); }
        }
    }
    uint32_t prev_effs = ic->effs;
    LoopEdge *saved_edge = ic->edge;
    ic->effs = cd->used_effects;
    ic->edge = NULL;
    (void)check_iv_block(ic, cd->body, cd->body_count, cs);
    ic->effs = prev_effs;
    ic->edge = saved_edge;
    if (can_rewind_iv(ic, s, mark)) { ic->arena->offset_bytes = mark; }
    return iv_top();
}

static Interval eval_isolate_iv(IChecker *ic, const Expr *e, IState *s) {
    size_t mark = ic->arena->offset_bytes;
    IState *is = istate_clone(ic, s);
    uint32_t prev_effs = ic->effs;
    LoopEdge *saved_edge = ic->edge;
    BranchYield *saved_by = ic->branch_yield;
    ic->effs |= EFF_PANIC;
    ic->edge = NULL;
    ic->branch_yield = NULL;
    (void)check_iv_block(ic, e->u.isolate_ex.body, e->u.isolate_ex.body_count, is);
    ic->effs = prev_effs;
    ic->edge = saved_edge;
    ic->branch_yield = saved_by;
    if (can_rewind_iv(ic, s, mark)) { ic->arena->offset_bytes = mark; }
    return iv_type_top(e->resolved_type);
}

static bool check_iv_stmt(IChecker *ic, Stmt *st, IState *s);

static Interval eval_branch_iv(IChecker *ic, const Expr *e, IState *s) {
    uint32_t base_v = s->var_count;
    size_t mark = ic->arena->offset_bytes;
    BranchYield *saved_by = ic->branch_yield;
    BranchYield by = {istate_new(ic->arena), base_v, iv_make(1, 0), false, saved_by};
    ic->branch_yield = &by;
    IState *ws = istate_clone(ic, s);
    if (e->u.branch_stmt != NULL) {
        (void)check_iv_stmt(ic, e->u.branch_stmt, ws);
    }
    ic->branch_yield = saved_by;
    if (by.reached) {
        istate_copy_from(s, by.state);
        s->var_count = base_v;
    }
    if (can_rewind_iv(ic, s, mark)) { ic->arena->offset_bytes = mark; }
    return by.reached ? by.val_iv : iv_type_top(e->resolved_type);
}

static bool prove_list_swap(IChecker *ic, const IState *s, const Expr *e,
                            Interval i, Interval j) {
    assert(e->u.call.arg_count == 3u);
    assert(e->u.call.is_builtin);
    const CallArg *args = e->u.call.args;
    const Expr *base = args[0].expr;
    char cpath[RAIN_IDENT_LEN_MAX];
    if (i.lo < 0 || j.lo < 0 || !iv_expr_path(base, cpath)) { return false; }
    IndexCertData a = {.swap_peer = &args[2]};
    IndexCertData b = {.swap_peer = &args[1]};
    if (!prove_index_upper(ic->prog, s, cpath, args[1].expr, i, &a) ||
        !prove_index_upper(ic->prog, s, cpath, args[2].expr, j, &b)) {
        return false;
    }
    cert_emit_index(ic, s, args[1].line, args[1].col, args[1].expr, i, &a);
    cert_emit_index(ic, s, args[2].line, args[2].col, args[2].expr, j, &b);
    return true;
}

static Interval eval_call_iv(IChecker *ic, Expr *e, IState *s, bool check_ops) {
    Interval a0_iv = iv_top();
    Interval a1_iv = iv_top();
    Interval a2_iv = iv_top();
    for (uint32_t i = 0u; i < e->u.call.arg_count; i++) {
        Interval aiv = eval_expr_iv(ic, e->u.call.args[i].expr, s, check_ops);
        if (i == 0u) { a0_iv = aiv; }
        else if (i == 1u) { a1_iv = aiv; }
        else if (i == 2u) { a2_iv = aiv; }
    }
    const char *c = e->u.call.callee;
    if (check_ops && ic->dry_depth == 0u && e->u.call.is_builtin &&
        strcmp(c, "list_swap") == 0 && e->u.call.arg_count == 3u) {
        e->u.call.swap_bounds_proved = prove_list_swap(ic, s, e, a1_iv, a2_iv);
    }
    if (e->u.call.callee_mod[0] == '\0') {
        if (check_ops && strcmp(c, "wire_view") == 0) {
            check_wire_view_len(ic, e, s);
        }
        if (storage_width_by_name(c) != SW_NONE && e->u.call.arg_count == 1u) {
            const Expr *src_e = e->u.call.args[0].expr;
            if (is_int_scalar_type(e->resolved_type) && is_int_scalar_type(src_e->resolved_type)) {
                if (check_ops) {
                    check_width_cast_fits(ic, e->resolved_type, src_e, a0_iv, e->line, e->col);
                }
                return iv_clamp_type(e->resolved_type, a0_iv.lo, a0_iv.hi);
            }
            return iv_type_top(e->resolved_type);
        }
        if (strcmp(c, "cast_checked") == 0 && e->u.call.arg_count == 2u &&
            e->resolved_type != NULL && is_int_scalar_type(e->resolved_type->arg0)) {
            const TypeRef *dst = e->resolved_type->arg0;
            if (is_int_scalar_type(e->u.call.args[1].expr->resolved_type)) {
                Interval m = iv_meet(a1_iv, iv_type_top(dst));
                return (m.lo <= m.hi) ? m : iv_type_top(dst);
            }
            return iv_type_top(dst);
        }
        if (strcmp(c, "truncate") == 0 && e->u.call.arg_count == 2u &&
            is_int_scalar_type(e->resolved_type)) {
            Interval tb = iv_type_top(e->resolved_type);
            return (a1_iv.lo >= tb.lo && a1_iv.hi <= tb.hi) ? a1_iv : tb;
        }
    }
    if (check_ops) { apply_call_side_effects(ic, e, s); }
    if (e->u.call.callee_mod[0] == '\0' && strcmp(c, "unwrap_or") == 0 &&
        e->u.call.arg_count == 2u) {
        if (is_int_scalar_type(e->resolved_type)) {
            return iv_join(a0_iv, a1_iv);
        }
        return iv_type_top(e->resolved_type);
    }
    if (e->u.call.callee_mod[0] == '\0' && strcmp(c, "map_err") == 0 &&
        e->u.call.arg_count == 2u) {
        if (e->resolved_type != NULL && strcmp(e->resolved_type->name, "Result") == 0 &&
            is_int_scalar_type(e->resolved_type->arg0)) {
            return a0_iv;
        }
        return iv_type_top(e->resolved_type);
    }
    return builtin_return_iv(ic->prog, s, e);
}

static void eval_struct_lit_iv(IChecker *ic, Expr *e, IState *s, bool check_ops) {
    for (uint32_t i = 0u; i < e->u.slit.init_count; i++) {
        (void)eval_expr_iv(ic, e->u.slit.inits[i].value, s, check_ops);
    }
}

static Interval eval_index_iv(IChecker *ic, Expr *e, IState *s, bool check_ops) {
    (void)eval_expr_iv(ic, e->u.index_expr.base, s, check_ops);
    Interval idx_iv = eval_expr_iv(ic, e->u.index_expr.index, s, check_ops);
    if (check_ops) { check_index_bounds(ic, e, s, idx_iv); }
    const TypeRef *bty = e->u.index_expr.base->resolved_type;
    if (bty != NULL && (strcmp(bty->name, "Slice") == 0 || strcmp(bty->name, "Bytes") == 0 ||
                        strcmp(bty->name, "ByteBuf") == 0)) {
        return iv_make(0, 255);
    }
    return iv_type_top(e->resolved_type);
}

static Interval eval_wrap_iv(IChecker *ic, Expr *e, IState *s, bool check_ops) {
    Interval inner = eval_expr_iv(ic, e->u.wrap.inner, s, check_ops);
    if (e->kind == EX_TRY) {
        const TypeRef *ity = e->u.wrap.inner->resolved_type;
        if (is_int_scalar_type(e->resolved_type) && ity != NULL &&
            strcmp(ity->name, "Result") == 0 && type_eq(ity->arg0, e->resolved_type)) {
            return inner;
        }
        return iv_type_top(e->resolved_type);
    }
    if (e->kind == EX_OK && is_int_scalar_type(e->u.wrap.inner->resolved_type)) {
        return iv_clamp_type(e->u.wrap.inner->resolved_type, inner.lo, inner.hi);
    }
    return iv_type_top(e->resolved_type);
}

static Interval eval_expr_iv(IChecker *ic, Expr *e, IState *s, bool check_ops) {
    if (e == NULL) { return iv_top(); }
    switch (e->kind) {
        case EX_INT: return iv_const((rain_i128)e->u.int_value);
        case EX_ARRAY_LIT:
            for (uint32_t i = 0u; i < e->u.array_lit.count; i++) {
                (void)eval_expr_iv(ic, e->u.array_lit.elems[i], s, check_ops);
            }
            return iv_top();
        case EX_ARRAY_REPEAT:
            (void)eval_expr_iv(ic, e->u.array_repeat.value, s, check_ops);
            (void)eval_expr_iv(ic, e->u.array_repeat.count_expr, s, check_ops);
            return iv_top();
        case EX_FLOAT:
        case EX_BOOL:
        case EX_UNIT:
        case EX_STR:
        case EX_FN_REF: return iv_top();
        case EX_TYPE_ARG: return eval_const_ref_iv(ic->prog, e->u.type_arg_name, e->resolved_type);
        case EX_VAR: {
            const IVar *v = istate_find_c(s, e->u.var_name);
            return (v != NULL) ? v->range
                               : eval_const_ref_iv(ic->prog, e->u.var_name, e->resolved_type);
        }
        case EX_FIELD:
            (void)eval_expr_iv(ic, e->u.field.base, s, check_ops);
            return iv_type_top(e->resolved_type);
        case EX_INDEX: return eval_index_iv(ic, e, s, check_ops);
        case EX_SUBSLICE: {
            (void)eval_expr_iv(ic, e->u.subslice.base, s, check_ops);
            Interval st_iv = eval_expr_iv(ic, e->u.subslice.start, s, check_ops);
            Interval en_iv = eval_expr_iv(ic, e->u.subslice.end, s, check_ops);
            if (check_ops) { check_subslice_bounds(ic, e, s, st_iv, en_iv); }
            return iv_top();
        }
        case EX_UNARY: return eval_unary_iv(ic, e, s, check_ops);
        case EX_BINARY: return eval_binary_iv(ic, e, s, check_ops);
        case EX_TRY:
        case EX_OK:
        case EX_ERR: return eval_wrap_iv(ic, e, s, check_ops);
        case EX_STRUCT_LIT: eval_struct_lit_iv(ic, e, s, check_ops); return iv_top();
        case EX_ENUM_LIT:
            for (uint32_t i = 0u; i < e->u.elit.arg_count; i++) {
                (void)eval_expr_iv(ic, e->u.elit.args[i], s, check_ops);
            }
            return iv_top();
        case EX_WHEN: return eval_when_iv(ic, e, s);
        case EX_ISOLATE: return eval_isolate_iv(ic, e, s);
        case EX_IF:
        case EX_MATCH: return eval_branch_iv(ic, e, s);
        case EX_CLOSURE: return eval_closure_iv(ic, e, s);
        case EX_CALL: return eval_call_iv(ic, e, s, check_ops);
    }
    return iv_top();
}

static void luf_propagate_range(IState *s, uint32_t vidx) {
    Interval vr = s->vars[vidx].range;
    Interval tv = iv_type_top(s->vars[vidx].var_type);
    for (uint32_t u = 0u; u < s->var_count; u++) {
        int64_t d = 0;
        if (u == vidx || !luf_diff_idx(s, u, vidx, &d)) { continue; }
        Interval tu = iv_type_top(s->vars[u].var_type);
        rain_i128 ulo = vr.lo > tv.lo ? i128_sat_add(vr.lo, (rain_i128)d) : tu.lo;
        rain_i128 uhi = vr.hi < tv.hi ? i128_sat_add(vr.hi, (rain_i128)d) : tu.hi;
        Interval um = iv_meet(s->vars[u].range, iv_clamp_type(s->vars[u].var_type, ulo, uhi));
        if (um.lo <= um.hi) { s->vars[u].range = um; }
    }
}

static void istate_mark_prov(IState *s, const char *name, uint32_t line, uint8_t kind) {
    if (line == 0u) { return; }
    IVar *v = istate_find(s, name);
    if (v != NULL) {
        v->origin_line = line;
        v->origin_kind = kind;
    }
}

static void refine_var_bound(IChecker *ic, IState *s, const Expr *e,
                             rain_i128 lo, rain_i128 hi) {
    char vn[RAIN_IDENT_LEN_MAX];
    int64_t off = 0;
    if (e != NULL && e->kind == EX_VAR && find_const_def(ic->prog, e->u.var_name) == NULL) {
        strncpy(vn, e->u.var_name, RAIN_IDENT_LEN_MAX - 1u);
        vn[RAIN_IDENT_LEN_MAX - 1u] = '\0';
        off = 0;
    } else if (!extract_var_plus_const(ic->prog, s, e, vn, &off)) {
        char cname[RAIN_IDENT_LEN_MAX];
        if (extract_len_target(s, e, cname)) {
            IVar *cv = istate_find(s, cname);
            if (cv != NULL) {
                Interval cm = iv_meet(cv->len_range, iv_clamp_type(NULL, lo, hi));
                if (cm.lo <= cm.hi) { cv->len_range = cm; }
            } else if (strchr(cname, '.') != NULL && lo > 0 && lo <= RAIN_LIST_MAX_LEN) {
                istate_add_fact(s, RF_LEN_GE_CONST, cname, "", (int64_t)lo);
            }
        }
        return;
    }
    int32_t vi = istate_find_idx(s, vn);
    if (vi >= 0) {
        IVar *v = &s->vars[vi];
        rain_i128 nlo = lo > IV_MIN ? i128_sat_sub(lo, (rain_i128)off) : IV_MIN;
        rain_i128 nhi = hi < IV_MAX ? i128_sat_sub(hi, (rain_i128)off) : IV_MAX;
        Interval m = iv_meet(v->range, iv_clamp_type(v->var_type, nlo, nhi));
        if (m.lo <= m.hi) {
            if (m.lo != v->range.lo || m.hi != v->range.hi) {
                v->range = m;
                if (ic->cur_guard_line > 0u) {
                    v->origin_line = ic->cur_guard_line;
                    v->origin_kind = ic->cur_origin_kind;
                }
                luf_propagate_range(s, (uint32_t)vi);
            }
        }
        if (v->len_of[0] != '\0') {
            IVar *cv = istate_find(s, v->len_of);
            if (cv != NULL) {
                Interval cm = iv_meet(cv->len_range, v->range);
                if (cm.lo <= cm.hi) { cv->len_range = cm; }
            } else if (strchr(v->len_of, '.') != NULL && v->range.lo > 0 &&
                       v->range.lo <= RAIN_LIST_MAX_LEN) {
                istate_add_fact(s, RF_LEN_GE_CONST, v->len_of, "", (int64_t)v->range.lo);
            }
        }
    }
}

static void record_cmp_facts(IChecker *ic, IState *s, TokKind op,
                             const Expr *lhs, const Expr *rhs) {
    char lv[RAIN_IDENT_LEN_MAX];
    char rc[RAIN_IDENT_LEN_MAX];
    int64_t loff = 0;
    int64_t rconst = 0;
    if (op == TK_LT && extract_var_plus_const(ic->prog, s, lhs, lv, &loff) && loff >= 0 &&
        extract_len_target(s, rhs, rc)) {
        istate_add_fact(s, RF_VAR_LT_LEN, lv, rc, loff);
        if (loff > 0) { istate_add_fact(s, RF_VAR_LT_LEN, lv, rc, 0); }
        istate_mark_prov(s, lv, ic->cur_guard_line, ic->cur_origin_kind);
    } else if (op == TK_LE && extract_var_plus_const(ic->prog, s, lhs, lv, &loff) &&
               extract_len_target(s, rhs, rc)) {
        istate_add_fact(s, RF_VAR_LE_LEN, lv, rc, loff);
        if (loff > 0) { istate_add_fact(s, RF_VAR_LT_LEN, lv, rc, loff - 1); }
        istate_mark_prov(s, lv, ic->cur_guard_line, ic->cur_origin_kind);
    } else if (op == TK_LE && lhs->kind == EX_VAR && rhs->kind == EX_BINARY &&
               rhs->u.binary.op == TK_MINUS &&
               eval_static_const_int(ic->prog, s, rhs->u.binary.rhs, &rconst) && rconst >= 0 &&
               extract_len_target(s, rhs->u.binary.lhs, rc)) {
        istate_add_fact(s, RF_VAR_LE_LEN, lhs->u.var_name, rc, rconst);
        if (rconst >= 1) {
            istate_add_fact(s, RF_VAR_LT_LEN, lhs->u.var_name, rc, rconst - 1);
        }
        istate_mark_prov(s, lhs->u.var_name, ic->cur_guard_line, ic->cur_origin_kind);
    }
    if (lhs->kind == EX_VAR && rhs->kind == EX_VAR) {
        if (op == TK_LT) {
            istate_add_fact(s, RF_VAR_LT_VAR, lhs->u.var_name, rhs->u.var_name, 0);
            istate_mark_prov(s, lhs->u.var_name, ic->cur_guard_line, ic->cur_origin_kind);
        } else if (op == TK_LE) {
            istate_add_fact(s, RF_VAR_LE_VAR, lhs->u.var_name, rhs->u.var_name, 0);
            istate_mark_prov(s, lhs->u.var_name, ic->cur_guard_line, ic->cur_origin_kind);
        }
    }
}

static void collect_expr_mods(const Program *prog, const Expr *e, ModSet *ms);
static void invalidate_modset_vars(IState *s, const ModSet *ms);

static void apply_cond_leaf(IChecker *ic, IState *s, TokKind op, const Expr *lhs, const Expr *rhs) {
    ModSet lms = {.bindings = s};
    collect_expr_mods(ic->prog, lhs, &lms);
    collect_expr_mods(ic->prog, rhs, &lms);
    if (lms.count > 0u || lms.overflowed) {
        invalidate_modset_vars(s, &lms);
        return;
    }
    Interval li = eval_expr_iv(ic, (Expr *)lhs, s, false);
    Interval ri = eval_expr_iv(ic, (Expr *)rhs, s, false);
    if (op == TK_LT) {
        refine_var_bound(ic, s, lhs, IV_MIN, i128_sat_sub(ri.hi, 1));
        refine_var_bound(ic, s, rhs, i128_sat_add(li.lo, 1), IV_MAX);
        record_cmp_facts(ic, s, op, lhs, rhs);
    } else if (op == TK_LE) {
        refine_var_bound(ic, s, lhs, IV_MIN, ri.hi);
        refine_var_bound(ic, s, rhs, li.lo, IV_MAX);
        record_cmp_facts(ic, s, op, lhs, rhs);
    } else if (op == TK_EQEQ) {
        Interval m = iv_meet(li, ri);
        if (m.lo <= m.hi) {
            refine_var_bound(ic, s, lhs, m.lo, m.hi);
            refine_var_bound(ic, s, rhs, m.lo, m.hi);
        }
        char lv[RAIN_IDENT_LEN_MAX];
        char rv[RAIN_IDENT_LEN_MAX];
        int64_t loff = 0;
        int64_t roff = 0;
        if (extract_var_plus_const(ic->prog, s, lhs, lv, &loff) &&
            extract_var_plus_const(ic->prog, s, rhs, rv, &roff) && strcmp(lv, rv) != 0) {
            __int128 diff = (__int128)roff - (__int128)loff;
            int32_t li_idx = istate_find_idx(s, lv);
            int32_t ri_idx = istate_find_idx(s, rv);
            if (li_idx >= 0 && ri_idx >= 0 && i128_fits_i64(diff, diff)) {
                luf_union(s, (uint32_t)li_idx, (uint32_t)ri_idx, (int64_t)diff);
            }
        }
    } else if (op == TK_BANGEQ && rhs->kind == EX_INT) {
        rain_i128 rv = (rain_i128)rhs->u.int_value;
        if (li.lo == rv) {
            refine_var_bound(ic, s, lhs, i128_sat_add(li.lo, 1), IV_MAX);
        } else if (li.hi == rv) {
            refine_var_bound(ic, s, lhs, IV_MIN, i128_sat_sub(li.hi, 1));
        }
    }
}

static void apply_cond_fact(IChecker *ic, IState *s, const Expr *cond, bool truth);

static void apply_cond_fact_at(IChecker *ic, IState *s, const Expr *cond, bool truth,
                               uint32_t line, uint8_t origin) {
    uint32_t prev_line = ic->cur_guard_line;
    uint8_t prev_orig = ic->cur_origin_kind;
    ic->cur_guard_line = line;
    ic->cur_origin_kind = origin;
    apply_cond_fact(ic, s, cond, truth);
    ic->cur_guard_line = prev_line;
    ic->cur_origin_kind = prev_orig;
}

static void apply_cond_fact(IChecker *ic, IState *s, const Expr *cond, bool truth) {
    if (cond == NULL) { return; }
    if (cond->kind == EX_UNARY && cond->u.unary.op == TK_NOT) {
        apply_cond_fact(ic, s, cond->u.unary.operand, !truth);
        return;
    }
    if (cond->kind != EX_BINARY) {
        ModSet cms = {.bindings = s};
        collect_expr_mods(ic->prog, cond, &cms);
        if (cms.count > 0u || cms.overflowed) { invalidate_modset_vars(s, &cms); }
        return;
    }
    TokKind op = cond->u.binary.op;
    const Expr *lhs = cond->u.binary.lhs;
    const Expr *rhs = cond->u.binary.rhs;
    if (op == TK_AND && truth) {
        apply_cond_fact(ic, s, lhs, true);
        ModSet rms = {.bindings = s};
        collect_expr_mods(ic->prog, rhs, &rms);
        if (rms.count > 0u || rms.overflowed) { invalidate_modset_vars(s, &rms); }
        apply_cond_fact(ic, s, rhs, true);
        return;
    }
    if (op == TK_OR && !truth) {
        apply_cond_fact(ic, s, lhs, false);
        ModSet rms = {.bindings = s};
        collect_expr_mods(ic->prog, rhs, &rms);
        if (rms.count > 0u || rms.overflowed) { invalidate_modset_vars(s, &rms); }
        apply_cond_fact(ic, s, rhs, false);
        return;
    }
    if (op == TK_AND || op == TK_OR) {
        ModSet bms = {.bindings = s};
        collect_expr_mods(ic->prog, cond, &bms);
        if (bms.count > 0u || bms.overflowed) { invalidate_modset_vars(s, &bms); }
        return;
    }
    if (!truth) {
        if (op == TK_EQEQ) { op = TK_BANGEQ; }
        else if (op == TK_BANGEQ) { op = TK_EQEQ; }
        else if (op == TK_LT) { op = TK_GE; }
        else if (op == TK_GE) { op = TK_LT; }
        else if (op == TK_LE) { op = TK_GT; }
        else if (op == TK_GT) { op = TK_LE; }
        else { return; }
    }
    if (op == TK_GT || op == TK_GE) {
        const Expr *tmp = lhs;
        lhs = rhs;
        rhs = tmp;
        op = (op == TK_GT) ? TK_LT : TK_LE;
    }
    apply_cond_leaf(ic, s, op, lhs, rhs);
}

static void modset_add(ModSet *ms, const char *name, bool len_changed) {
    assert(ms != NULL);
    assert(name != NULL);
    for (uint32_t i = 0u; i < ms->count; i++) {
        if (strcmp(ms->names[i], name) == 0) {
            if (len_changed) { ms->len_changed[i] = true; }
            return;
        }
    }
    if (ms->count >= ms->cap) {
        uint32_t cn = ms->cap;
        uint32_t cl = ms->cap;
        char (*nn)[RAIN_IDENT_LEN_MAX] = (char (*)[RAIN_IDENT_LEN_MAX])arena_grow_array(
            ms->bindings->arena, ms->names, ms->count, &cn,
            sizeof(ms->names[0]), RAIN_TABLE_HARD_MAX);
        if (nn == NULL) { ms->overflowed = true; return; }
        bool *nl = (bool *)arena_grow_array(
            ms->bindings->arena, ms->len_changed, ms->count, &cl,
            sizeof(bool), RAIN_TABLE_HARD_MAX);
        if (nl == NULL) { ms->overflowed = true; return; }
        assert(cn == cl);
        ms->names = nn;
        ms->len_changed = nl;
        ms->cap = cn;
    }
    strncpy(ms->names[ms->count], name, RAIN_IDENT_LEN_MAX - 1u);
    ms->names[ms->count][RAIN_IDENT_LEN_MAX - 1u] = '\0';
    ms->len_changed[ms->count] = len_changed;
    ms->count += 1u;
}

static bool modset_has(const ModSet *ms, const char *name) {
    if (ms->overflowed) { return true; }
    for (uint32_t i = 0u; i < ms->count; i++) {
        if (strcmp(ms->names[i], name) == 0) { return true; }
    }
    return false;
}

static void invalidate_modset_vars(IState *s, const ModSet *ms) {
    if (ms->overflowed) {
        s->fact_count = 0u;
        luf_reset_all(s, s->var_count);
        for (uint32_t k = 0u; k < s->var_count; k++) {
            s->vars[k].range = iv_type_top(s->vars[k].var_type);
            s->vars[k].len_of[0] = '\0';
            if (s->vars[k].is_container) {
                s->vars[k].len_range = container_reset_len(&s->vars[k]);
            }
        }
        return;
    }
    for (uint32_t i = 0u; i < ms->count; i++) {
        istate_invalidate_var(s, ms->names[i], false);
        istate_invalidate_when_aliases(s, ms->names[i], false);
        IVar *hv = istate_find(s, ms->names[i]);
        if (hv != NULL) {
            hv->range = iv_type_top(hv->var_type);
            hv->len_of[0] = '\0';
            if (hv->is_container) { hv->len_range = container_reset_len(hv); }
        }
    }
}

static const char *iv_root_var(const Expr *e) {
    if (e == NULL) { return NULL; }
    if (e->kind == EX_VAR) { return e->u.var_name; }
    if (e->kind == EX_FIELD) { return iv_root_var(e->u.field.base); }
    if (e->kind == EX_INDEX) { return iv_root_var(e->u.index_expr.base); }
    return NULL;
}

static void modset_add_lval(const Expr *e, ModSet *ms, bool len_changed) {
    char path[RAIN_IDENT_LEN_MAX];
    if (iv_expr_path(e, path)) {
        modset_add(ms, path, len_changed);
    } else {
        const char *rv = iv_root_var(e);
        if (rv != NULL) { modset_add(ms, rv, false); }
    }
}

static void collect_block_mods(const Program *prog, Stmt *const *stmts,
                               uint32_t count, ModSet *ms);

static void collect_expr_mods(const Program *prog, const Expr *e, ModSet *ms) {
    if (e == NULL) { return; }
    if (e->kind == EX_FIELD) { collect_expr_mods(prog, e->u.field.base, ms); }
    else if (e->kind == EX_INDEX) {
        collect_expr_mods(prog, e->u.index_expr.base, ms);
        collect_expr_mods(prog, e->u.index_expr.index, ms);
    } else if (e->kind == EX_SUBSLICE) {
        collect_expr_mods(prog, e->u.subslice.base, ms);
        collect_expr_mods(prog, e->u.subslice.start, ms);
        collect_expr_mods(prog, e->u.subslice.end, ms);
    } else if (e->kind == EX_UNARY) { collect_expr_mods(prog, e->u.unary.operand, ms); }
    else if (e->kind == EX_BINARY) {
        collect_expr_mods(prog, e->u.binary.lhs, ms);
        collect_expr_mods(prog, e->u.binary.rhs, ms);
    } else if (e->kind == EX_TRY || e->kind == EX_OK || e->kind == EX_ERR) {
        collect_expr_mods(prog, e->u.wrap.inner, ms);
    } else if (e->kind == EX_STRUCT_LIT) {
        for (uint32_t i = 0u; i < e->u.slit.init_count; i++) {
            collect_expr_mods(prog, e->u.slit.inits[i].value, ms);
        }
    } else if (e->kind == EX_ENUM_LIT) {
        for (uint32_t i = 0u; i < e->u.elit.arg_count; i++) {
            collect_expr_mods(prog, e->u.elit.args[i], ms);
        }
    } else if (e->kind == EX_ARRAY_LIT) {
        for (uint32_t i = 0u; i < e->u.array_lit.count; i++) {
            collect_expr_mods(prog, e->u.array_lit.elems[i], ms);
        }
    } else if (e->kind == EX_ARRAY_REPEAT) {
        collect_expr_mods(prog, e->u.array_repeat.value, ms);
        collect_expr_mods(prog, e->u.array_repeat.count_expr, ms);
    } else if (e->kind == EX_WHEN) {
        for (uint32_t a = 0u; a < e->u.when_ex.arm_count; a++) {
            collect_block_mods(prog, e->u.when_ex.arms[a].body,
                               e->u.when_ex.arms[a].body_count, ms);
        }
    } else if ((e->kind == EX_IF || e->kind == EX_MATCH) && e->u.branch_stmt != NULL) {
        Stmt *bs = e->u.branch_stmt;
        collect_block_mods(prog, &bs, 1u, ms);
    } else if (e->kind == EX_CALL) {
        bool is_b;
        const FnDef *fn = iv_callee(prog, e, &is_b);
        apply_callback_effects(ms->bindings, e, ms);
        bool keep_len = is_b && (strcmp(e->u.call.callee, "list_set") == 0 ||
                                 strcmp(e->u.call.callee, "list_swap") == 0);
        for (uint32_t i = 0u; i < e->u.call.arg_count; i++) {
            const CallArg *ca = &e->u.call.args[i];
            collect_expr_mods(prog, ca->expr, ms);
            if (iv_arg_is_inout(e, i, fn, is_b)) {
                modset_add_lval(ca->expr, ms, !keep_len);
            }
        }
    }
}

static void collect_let_mods(const Program *prog, const Stmt *st, ModSet *ms) {
    const Expr *init = st->u.let_st.init;
    collect_expr_mods(prog, init, ms);
    if (!is_fn_value(st->u.let_st.inferred_type)) { return; }
    IState *s = ms->bindings;
    if (!istate_ensure_var_cap(s, s->var_count + 1u)) { ms->overflowed = true; return; }
    CaptureSet writes = callback_writes(s, init);
    uint32_t idx = s->var_count++;
    IVar *v = &s->vars[idx];
    memset(v, 0, sizeof(*v));
    strncpy(v->name, st->u.let_st.name, RAIN_IDENT_LEN_MAX - 1u);
    v->callback_writes = writes;
    s->luf_parent[idx] = (int32_t)idx;
    s->luf_delta[idx] = 0;
}

static void collect_block_mods(const Program *prog, Stmt *const *stmts,
                               uint32_t count, ModSet *ms) {
    uint32_t base = ms->bindings->var_count;
    for (uint32_t i = 0u; i < count; i++) {
        const Stmt *st = stmts[i];
        if (st->kind == ST_ASSIGN) {
            modset_add_lval(st->u.assign_st.lhs, ms, true);
            collect_expr_mods(prog, st->u.assign_st.lhs, ms);
            collect_expr_mods(prog, st->u.assign_st.value, ms);
        } else if (st->kind == ST_LET) {
            collect_let_mods(prog, st, ms);
        } else if (st->kind == ST_UNPACK) {
            collect_expr_mods(prog, st->u.unpack_st.init, ms);
        } else if (st->kind == ST_DISCARD) {
            collect_expr_mods(prog, st->u.discard_st.value, ms);
        } else if (st->kind == ST_RETURN) {
            collect_expr_mods(prog, st->u.ret_st.value, ms);
        } else if (st->kind == ST_CALL) {
            collect_expr_mods(prog, st->u.call_st.call_expr, ms);
        } else if (st->kind == ST_IF) {
            collect_expr_mods(prog, st->u.if_st.cond, ms);
            collect_block_mods(prog, st->u.if_st.then_stmts, st->u.if_st.then_count, ms);
            collect_block_mods(prog, st->u.if_st.else_stmts, st->u.if_st.else_count, ms);
        } else if (st->kind == ST_WHILE) {
            collect_expr_mods(prog, st->u.while_st.cond, ms);
            collect_block_mods(prog, st->u.while_st.body, st->u.while_st.body_count, ms);
        } else if (st->kind == ST_FOR_RANGE) {
            collect_expr_mods(prog, st->u.for_range_st.start, ms);
            collect_expr_mods(prog, st->u.for_range_st.end, ms);
            collect_block_mods(prog, st->u.for_range_st.body, st->u.for_range_st.body_count, ms);
        } else if (st->kind == ST_FOR_EACH) {
            collect_expr_mods(prog, st->u.for_each_st.iter, ms);
            collect_block_mods(prog, st->u.for_each_st.body, st->u.for_each_st.body_count, ms);
        } else if (st->kind == ST_MATCH) {
            collect_expr_mods(prog, st->u.match_st.scrutinee, ms);
            for (uint32_t a = 0u; a < st->u.match_st.arm_count; a++) {
                collect_block_mods(prog, st->u.match_st.arms[a].body,
                                   st->u.match_st.arms[a].body_count, ms);
            }
        } else if (st->kind == ST_WITH) {
            collect_expr_mods(prog, st->u.with_st.init, ms);
            collect_block_mods(prog, st->u.with_st.body, st->u.with_st.body_count, ms);
        } else if (st->kind == ST_WITH_COWN) {
            collect_expr_mods(prog, st->u.with_cown_st.init, ms);
            collect_block_mods(prog, st->u.with_cown_st.body, st->u.with_cown_st.body_count, ms);
        } else if (st->kind == ST_YIELD) {
            collect_expr_mods(prog, st->u.yield_st.value, ms);
        } else if (st->kind == ST_WHEN) {
            for (uint32_t a = 0u; a < st->u.when_st.arm_count; a++) {
                collect_block_mods(prog, st->u.when_st.arms[a].body,
                                   st->u.when_st.arms[a].body_count, ms);
            }
        } else if (st->kind == ST_SCOPE) {
            collect_block_mods(prog, st->u.scope_st.body, st->u.scope_st.body_count, ms);
        } else if (st->kind == ST_SPAWN) {
            const SpawnBlock *sb = st->u.spawn_st;
            for (uint32_t c = 0u; c < sb->capture_count; c++) {
                if (sb->captures[c].is_mut) { modset_add(ms, sb->captures[c].name, true); }
            }
        } else if (st->kind == ST_HANDLE) {
            collect_block_mods(prog, st->u.handle_st.body, st->u.handle_st.body_count, ms);
        }
    }
    ms->bindings->var_count = base;
}

static bool expr_uses_mod(const Expr *e, const ModSet *ms) {
    if (e == NULL) { return false; }
    if (e->kind == EX_VAR) { return modset_has(ms, e->u.var_name); }
    if (e->kind == EX_FIELD) { return expr_uses_mod(e->u.field.base, ms); }
    if (e->kind == EX_INDEX) {
        return expr_uses_mod(e->u.index_expr.base, ms) ||
               expr_uses_mod(e->u.index_expr.index, ms);
    }
    if (e->kind == EX_SUBSLICE) {
        return expr_uses_mod(e->u.subslice.base, ms) ||
               expr_uses_mod(e->u.subslice.start, ms) ||
               expr_uses_mod(e->u.subslice.end, ms);
    }
    if (e->kind == EX_UNARY) { return expr_uses_mod(e->u.unary.operand, ms); }
    if (e->kind == EX_BINARY) {
        return expr_uses_mod(e->u.binary.lhs, ms) || expr_uses_mod(e->u.binary.rhs, ms);
    }
    if (e->kind == EX_CALL) {
        for (uint32_t i = 0u; i < e->u.call.arg_count; i++) {
            if (expr_uses_mod(e->u.call.args[i].expr, ms)) { return true; }
        }
    }
    if (e->kind == EX_ARRAY_LIT) {
        for (uint32_t i = 0u; i < e->u.array_lit.count; i++) {
            if (expr_uses_mod(e->u.array_lit.elems[i], ms)) { return true; }
        }
    }
    if (e->kind == EX_ARRAY_REPEAT) {
        return expr_uses_mod(e->u.array_repeat.value, ms) ||
               expr_uses_mod(e->u.array_repeat.count_expr, ms);
    }
    return false;
}

static void seed_while_bound(IChecker *ic, const Expr *cond, const IState *entry,
                             const ModSet *ms, IState *head) {
    if (cond == NULL || cond->kind != EX_BINARY) { return; }
    TokKind op = cond->u.binary.op;
    if (op == TK_AND) {
        seed_while_bound(ic, cond->u.binary.lhs, entry, ms, head);
        seed_while_bound(ic, cond->u.binary.rhs, entry, ms, head);
        return;
    }
    const Expr *lhs = cond->u.binary.lhs;
    const Expr *rhs = cond->u.binary.rhs;
    if (op == TK_GT || op == TK_GE) {
        const Expr *tmp = lhs;
        lhs = rhs;
        rhs = tmp;
        op = (op == TK_GT) ? TK_LT : TK_LE;
    }
    if (op != TK_LT && op != TK_LE) { return; }
    char vn[RAIN_IDENT_LEN_MAX];
    int64_t off = 0;
    if (((lhs->kind == EX_VAR && strncpy(vn, lhs->u.var_name, RAIN_IDENT_LEN_MAX - 1u) != NULL &&
          (vn[RAIN_IDENT_LEN_MAX - 1u] = '\0') == '\0') ||
         extract_var_plus_const(ic->prog, entry, lhs, vn, &off)) &&
        modset_has(ms, vn) && !expr_uses_mod(rhs, ms)) {
        IVar *hv = istate_find(head, vn);
        Interval ri = eval_expr_iv(ic, (Expr *)rhs, (IState *)entry, false);
        if (hv != NULL) {
            Interval th = iv_type_top(hv->var_type);
            if (ri.hi <= th.hi - 16) {
                rain_i128 cand = ri.hi + 16;
                if (cand > hv->range.hi) { hv->range.hi = cand; }
            } else {
                hv->range.hi = th.hi;
            }
        }
    }
    if (((rhs->kind == EX_VAR && strncpy(vn, rhs->u.var_name, RAIN_IDENT_LEN_MAX - 1u) != NULL &&
          (vn[RAIN_IDENT_LEN_MAX - 1u] = '\0') == '\0') ||
         extract_var_plus_const(ic->prog, entry, rhs, vn, &off)) &&
        modset_has(ms, vn) && !expr_uses_mod(lhs, ms)) {
        IVar *hv = istate_find(head, vn);
        Interval li = eval_expr_iv(ic, (Expr *)lhs, (IState *)entry, false);
        if (hv != NULL) {
            Interval th = iv_type_top(hv->var_type);
            if (li.lo >= th.lo + 16) {
                rain_i128 cand = li.lo - 16;
                if (cand < hv->range.lo) { hv->range.lo = cand; }
            } else {
                hv->range.lo = th.lo;
            }
        }
    }
}

static bool check_iv_block(IChecker *ic, Stmt **stmts, uint32_t count, IState *s);

static void istate_join(IState *dst, const IState *src) {
    assert(dst->var_count == src->var_count);
    for (uint32_t k = 0u; k < dst->var_count; k++) {
        IVar *v = &dst->vars[k];
        v->range = iv_join(v->range, src->vars[k].range);
        v->len_range = iv_join(v->len_range, src->vars[k].len_range);
        if (strcmp(v->len_of, src->vars[k].len_of) != 0) { v->len_of[0] = '\0'; }
    }
    uint32_t keep = 0u;
    for (uint32_t i = 0u; i < dst->fact_count; i++) {
        for (uint32_t j = 0u; j < src->fact_count; j++) {
            if (fact_eq(&dst->facts[i], &src->facts[j])) {
                dst->facts[keep++] = dst->facts[i];
                break;
            }
        }
    }
    dst->fact_count = keep;
    luf_join_states(dst, dst, src, dst->var_count);
}

static void capture_loop_edge(IChecker *ic, const IState *s, StmtKind kind) {
    LoopEdge *edge = ic->edge;
    if (edge == NULL || edge->kind != kind) { return; }
    if (!edge->reached) {
        istate_copy_from(edge->state, s);
        istate_pop_to(edge->state, edge->base);
        edge->reached = true;
        return;
    }
    size_t mark = ic->arena->offset_bytes;
    IState *out = istate_clone(ic, s);
    istate_pop_to(out, edge->base);
    istate_join(edge->state, out);
    if (can_rewind_iv(ic, s, mark)) { ic->arena->offset_bytes = mark; }
}

static bool check_if_cswap_safe(IChecker *ic, Stmt *st, IState *s) {
    if (st->u.if_st.else_count != 0u || st->u.if_st.then_count != 1u) { return false; }
    const Stmt *b0 = st->u.if_st.then_stmts[0];
    if (b0 == NULL || b0->kind != ST_DISCARD) { return false; }
    const Expr *ce = b0->u.discard_st.value;
    if (ce == NULL || ce->kind != EX_CALL || !ce->u.call.is_builtin ||
        strcmp(ce->u.call.callee, "list_swap") != 0 || ce->u.call.arg_count != 3u) {
        return false;
    }
    Expr *a0 = ce->u.call.args[0].expr;
    Expr *a1 = ce->u.call.args[1].expr;
    Expr *a2 = ce->u.call.args[2].expr;
    if (a0 == NULL || a0->kind != EX_VAR || a1 == NULL || a2 == NULL) { return false; }
    if ((a1->kind != EX_VAR && a1->kind != EX_INT) ||
        (a2->kind != EX_VAR && a2->kind != EX_INT)) {
        return false;
    }
    Interval i1 = eval_expr_iv(ic, a1, s, false);
    Interval i2 = eval_expr_iv(ic, a2, s, false);
    return prove_list_swap(ic, s, ce, i1, i2);
}

static bool check_iv_if(IChecker *ic, Stmt *st, IState *s) {
    (void)eval_expr_iv(ic, st->u.if_st.cond, s, true);
    if (ic->dry_depth == 0u) {
        st->u.if_st.cswap_safe = check_if_cswap_safe(ic, st, s);
        if (st->u.if_st.cswap_safe) { return false; }
    }
    uint32_t base_vars = s->var_count;
    size_t mark = ic->arena->offset_bytes;
    IState *ts = istate_clone(ic, s);
    IState *es = istate_clone(ic, s);
    apply_cond_fact_at(ic, ts, st->u.if_st.cond, true, st->line, PROV_BRANCH_GUARD);
    apply_cond_fact_at(ic, es, st->u.if_st.cond, false, st->line, PROV_BRANCH_GUARD);
    bool tret = check_iv_block(ic, st->u.if_st.then_stmts, st->u.if_st.then_count, ts);
    istate_pop_to(ts, base_vars);
    bool eret = st->u.if_st.else_count > 0u
        ? check_iv_block(ic, st->u.if_st.else_stmts, st->u.if_st.else_count, es)
        : false;
    istate_pop_to(es, base_vars);
    if (tret && !eret) {
        istate_copy_from(s, es);
        s->var_count = base_vars;
    } else if (eret && !tret) {
        istate_copy_from(s, ts);
        s->var_count = base_vars;
    } else if (!tret && !eret) {
        istate_copy_from(s, ts);
        istate_join(s, es);
    }
    if (can_rewind_iv(ic, s, mark)) { ic->arena->offset_bytes = mark; }
    return tret && eret;
}

static bool widen_from_body(IState *head, const IState *out, const ModSet *ms) {
    bool widened = false;
    if (ms->overflowed) {
        for (uint32_t k = 0u; k < head->var_count; k++) {
            Interval tk = iv_type_top(head->vars[k].var_type);
            if (head->vars[k].range.lo != tk.lo || head->vars[k].range.hi != tk.hi) {
                head->vars[k].range = tk;
                widened = true;
            }
        }
        return widened;
    }
    for (uint32_t i = 0u; i < ms->count; i++) {
        IVar *hv = istate_find(head, ms->names[i]);
        const IVar *ov = istate_find_c(out, ms->names[i]);
        if (hv == NULL || ov == NULL) { continue; }
        Interval th = iv_type_top(hv->var_type);
        if (ov->range.lo < hv->range.lo && hv->range.lo != th.lo) {
            hv->range.lo = th.lo;
            widened = true;
        }
        if (ov->range.hi > hv->range.hi && hv->range.hi != th.hi) {
            hv->range.hi = th.hi;
            widened = true;
        }
    }
    return widened;
}

static void loop_prep_head(IState *head, const ModSet *ms) {
    if (ms->overflowed) {
        invalidate_modset_vars(head, ms);
    }
    for (uint32_t i = 0u; i < ms->count; i++) {
        int32_t hi = istate_find_idx(head, ms->names[i]);
        if (hi >= 0) { luf_detach(head, (uint32_t)hi); }
        if (ms->len_changed[i]) {
            istate_invalidate_var(head, ms->names[i], false);
            istate_invalidate_when_aliases(head, ms->names[i], false);
            IVar *hv = istate_find(head, ms->names[i]);
            if (hv != NULL) {
                hv->len_of[0] = '\0';
                if (hv->is_container) { hv->len_range = container_reset_len(hv); }
            }
        }
    }
}

static void widen_modset_top(IState *head, const ModSet *ms) {
    for (uint32_t i = 0u; i < ms->count; i++) {
        IVar *hv = istate_find(head, ms->names[i]);
        if (hv != NULL) { hv->range = iv_type_top(hv->var_type); }
    }
}

static bool stable_range_ref(const IState *s, const ModSet *ms, const char *name) {
    if (ms->overflowed) { return false; }
    const IVar *bound = istate_find_c(s, name);
    for (uint32_t i = 0u; i < ms->count; i++) {
        if (!ms->len_changed[i]) { continue; }
        if (strcmp(ms->names[i], name) == 0) { return false; }
        const IVar *other = istate_find_c(s, ms->names[i]);
        if (bound != NULL && bound->is_when_cown && other != NULL && other->is_when_cown &&
            type_eq(bound->cown_type, other->cown_type)) {
            return false;
        }
    }
    return true;
}

static void capture_range_bounds(IChecker *ic, ILoop *loop, IState *s, const ModSet *ms) {
    Stmt *st = loop->st;
    Expr *start = st->u.for_range_st.start;
    Expr *end = st->u.for_range_st.end;
    Interval lo = eval_expr_iv(ic, start, s, true);
    Interval hi = eval_expr_iv(ic, end, s, true);
    rain_i128 max = hi.hi <= (rain_i128)INT64_MIN ? (rain_i128)INT64_MIN : hi.hi - 1;
    loop->indices = iv_make(lo.lo, max < lo.lo ? lo.lo : max);
    const char *index = st->u.for_range_st.var_name;
    if (start->kind == EX_VAR && strcmp(start->u.var_name, index) != 0 &&
        stable_range_ref(s, ms, start->u.var_name)) {
        ModSet end_mods = {.bindings = s};
        collect_expr_mods(ic->prog, end, &end_mods);
        if (stable_range_ref(s, &end_mods, start->u.var_name)) { loop->lower = start->u.var_name; }
    }
    if (end->kind == EX_VAR && strcmp(end->u.var_name, index) != 0 &&
        stable_range_ref(s, ms, end->u.var_name)) {
        loop->upper = end->u.var_name;
    }
    if (end->kind == EX_CALL && find_fn_def(ic->prog, end->u.call.callee_mod,
                                            end->u.call.callee) != NULL) { return; }
    if (extract_len_target(s, end, loop->len_owner) &&
        (strcmp(loop->len_owner, index) == 0 || !stable_range_ref(s, ms, loop->len_owner))) {
        loop->len_owner[0] = '\0';
    }
}

static void seed_for_range_var(IState *bs, const ILoop *loop) {
    static const TypeRef ti = {.name = "Int"};
    const char *index = loop->st->u.for_range_st.var_name;
    istate_push(bs, index, &ti, loop->indices);
    istate_mark_prov(bs, index, loop->st->line, PROV_LOOP_COND);
    if (loop->lower != NULL) { istate_add_fact(bs, RF_VAR_LE_VAR, loop->lower, index, 0); }
    if (loop->upper != NULL) { istate_add_fact(bs, RF_VAR_LT_VAR, index, loop->upper, 0); }
    if (loop->len_owner[0] != '\0') {
        istate_add_fact(bs, RF_VAR_LT_LEN, index, loop->len_owner, 0);
    }
}

static void seed_for_each_vars(IState *bs, const Stmt *st) {
    static const TypeRef ti = {.name = "Int"};
    const TypeRef *ity = st->u.for_each_st.iter_type;
    int64_t mlen = container_max_len(ity);
    if (mlen <= 0) { mlen = RAIN_BYTES_MAX_LEN; }
    if (st->u.for_each_st.has_index) {
        istate_push(bs, st->u.for_each_st.index_name, &ti, iv_make(0, mlen - 1));
        istate_mark_prov(bs, st->u.for_each_st.index_name, st->line, PROV_LOOP_COND);
        if (st->u.for_each_st.iter->kind == EX_VAR) {
            istate_add_fact(bs, RF_VAR_LT_LEN, st->u.for_each_st.index_name,
                            st->u.for_each_st.iter->u.var_name, 0);
        }
    }
    bool is_byte_iter = ity != NULL && (strcmp(ity->name, "Slice") == 0 ||
                                        strcmp(ity->name, "Bytes") == 0 ||
                                        strcmp(ity->name, "ByteBuf") == 0);
    Interval item_iv = is_byte_iter ? iv_make(0, 255) : iv_type_top(st->u.for_each_st.item_type);
    istate_push(bs, st->u.for_each_st.item_name, st->u.for_each_st.item_type, item_iv);
}

static void init_loop(IChecker *ic, ILoop *loop, IState *s, ModSet *ms) {
    Stmt *st = loop->st;
    if (st->kind == ST_WHILE) {
        loop->body = st->u.while_st.body;
        loop->count = st->u.while_st.body_count;
        loop->cond = st->u.while_st.cond;
        collect_expr_mods(ic->prog, loop->cond, ms);
    } else if (st->kind == ST_FOR_RANGE) {
        loop->body = st->u.for_range_st.body;
        loop->count = st->u.for_range_st.body_count;
    } else {
        assert(st->kind == ST_FOR_EACH);
        loop->body = st->u.for_each_st.body;
        loop->count = st->u.for_each_st.body_count;
        (void)eval_expr_iv(ic, st->u.for_each_st.iter, s, true);
    }
    collect_block_mods(ic->prog, loop->body, loop->count, ms);
    if (st->kind == ST_FOR_RANGE) { capture_range_bounds(ic, loop, s, ms); }
}

static bool check_loop_pass(IChecker *ic, const ILoop *loop, IState *body, LoopEdge *edge) {
    if (loop->cond != NULL) {
        (void)eval_expr_iv(ic, loop->cond, body, true);
        apply_cond_fact_at(ic, body, loop->cond, true, loop->st->line, PROV_LOOP_COND);
    } else if (loop->st->kind == ST_FOR_RANGE) {
        seed_for_range_var(body, loop);
    } else {
        seed_for_each_vars(body, loop->st);
    }
    LoopEdge *outer = ic->edge;
    edge->prev = outer;
    ic->edge = edge;
    bool stopped = check_iv_block(ic, loop->body, loop->count, body);
    ic->edge = outer;
    edge->prev = NULL;
    istate_pop_to(body, edge->base);
    return stopped;
}

static bool widen_loop_pass(IChecker *ic, const ILoop *loop, IState *head, const ModSet *ms) {
    size_t mark = ic->arena->offset_bytes;
    IState *body = istate_clone(ic, head);
    LoopEdge back = {istate_new(ic->arena), head->var_count, ST_CONTINUE, false, NULL};
    BranchYield *saved_by = ic->branch_yield;
    ic->branch_yield = NULL;
    ic->dry_depth++;
    bool stopped = check_loop_pass(ic, loop, body, &back);
    ic->dry_depth--;
    ic->branch_yield = saved_by;
    bool widened = !stopped && widen_from_body(head, body, ms);
    if (back.reached && widen_from_body(head, back.state, ms)) { widened = true; }
    if (can_rewind_iv(ic, head, mark)) { ic->arena->offset_bytes = mark; }
    return widened;
}

static void check_iv_loop(IChecker *ic, Stmt *st, IState *s) {
    ILoop loop = {.st = st};
    ModSet ms = {.bindings = s};
    init_loop(ic, &loop, s, &ms);
    size_t mark = ic->arena->offset_bytes;
    IState *head = istate_clone(ic, s);
    loop_prep_head(head, &ms);
    if (ic->dry_depth >= 3u) {
        widen_modset_top(head, &ms);
        istate_copy_from(s, head);
        if (can_rewind_iv(ic, s, mark)) { ic->arena->offset_bytes = mark; }
        return;
    }
    if (loop.cond != NULL) { seed_while_bound(ic, loop.cond, s, &ms, head); }
    for (uint32_t iter = 0u; iter < 8u; iter++) {
        if (!widen_loop_pass(ic, &loop, head, &ms)) { break; }
        if (iter == 7u) { widen_modset_top(head, &ms); }
    }
    LoopEdge exit = {istate_new(ic->arena), head->var_count, ST_BREAK, false, NULL};
    IState *body = istate_clone(ic, head);
    bool dry = ic->dry_depth != 0u;
    if (dry) { ic->dry_depth++; }
    (void)check_loop_pass(ic, &loop, body, &exit);
    if (dry) { ic->dry_depth--; }
    istate_copy_from(s, head);
    if (loop.cond != NULL) {
        ic->dry_depth++;
        (void)eval_expr_iv(ic, loop.cond, s, true);
        ic->dry_depth--;
        apply_cond_fact_at(ic, s, loop.cond, false, st->line, PROV_LOOP_COND);
    }
    if (exit.reached) { istate_join(s, exit.state); }
    if (can_rewind_iv(ic, s, mark)) { ic->arena->offset_bytes = mark; }
}

static void bind_var_from_expr(const Program *prog, IState *s, const char *name,
                               const TypeRef *ty, const Expr *init, Interval iv) {
    char target[RAIN_IDENT_LEN_MAX];
    bool has_len_t = extract_len_target(s, init, target) && strcmp(target, name) != 0;
    char luf_src[RAIN_IDENT_LEN_MAX];
    int64_t luf_off = 0;
    bool has_luf = extract_var_plus_const(prog, s, init, luf_src, &luf_off) &&
                   strcmp(luf_src, name) != 0;
    int32_t luf_src_idx = has_luf ? istate_find_idx(s, luf_src) : -1;
    RelFact *copy_facts = NULL;
    uint32_t copy_cnt = 0u;
    if (init->kind == EX_VAR && strcmp(init->u.var_name, name) != 0 && s->fact_count > 0u) {
        copy_facts = (RelFact *)arena_alloc(s->arena, sizeof(RelFact) * (size_t)s->fact_count);
        const char *src = init->u.var_name;
        for (uint32_t i = 0u; i < s->fact_count; i++) {
            RelFact f = s->facts[i];
            if ((f.kind == RF_VAR_LT_LEN || f.kind == RF_VAR_LE_LEN) &&
                strcmp(f.lhs, src) == 0 && strcmp(f.rhs, name) != 0) {
                copy_facts[copy_cnt++] = f;
            }
        }
    }
    Interval sub_len = (init->kind == EX_SUBSLICE) ? subslice_len_iv(prog, s, init) : iv_make(0, 0);
    CaptureSet writes = callback_writes(s, init);
    istate_push(s, name, ty, iv);
    int32_t nv_idx = istate_find_idx(s, name);
    if (nv_idx < 0) { return; }
    IVar *nv = &s->vars[nv_idx];
    nv->callback_writes = writes;
    nv->ver = 1u;
    nv->origin_line = init->line;
    nv->origin_kind = (init->kind == EX_INT) ? PROV_CONST : PROV_ASSIGN;
    if (init->kind == EX_STR) {
        uint32_t dlen = decoded_str_len_iv(init->u.str_lit.bytes, init->u.str_lit.length);
        nv->len_range = iv_const((int64_t)dlen);
    } else if (init->kind == EX_SUBSLICE) {
        nv->len_range = sub_len;
        int64_t sc = 0;
        if (eval_static_const_int(prog, s, init->u.subslice.start, &sc) && sc == 0 &&
            init->u.subslice.end->kind == EX_VAR &&
            strcmp(init->u.subslice.end->u.var_name, name) != 0) {
            istate_add_fact(s, RF_VAR_LE_LEN, init->u.subslice.end->u.var_name, name, 0);
        }
    } else if (init->kind == EX_CALL && init->u.call.callee_mod[0] == '\0' &&
               strcmp(init->u.call.callee, "str_slice") == 0 && init->u.call.arg_count == 1u &&
               init->u.call.args[0].expr->kind == EX_STR) {
        const Expr *se = init->u.call.args[0].expr;
        uint32_t dlen = decoded_str_len_iv(se->u.str_lit.bytes, se->u.str_lit.length);
        nv->len_range = iv_const((int64_t)dlen);
    }
    if (has_len_t) {
        strncpy(nv->len_of, target, RAIN_IDENT_LEN_MAX - 1u);
    }
    for (uint32_t i = 0u; i < copy_cnt; i++) {
        istate_add_fact(s, copy_facts[i].kind, name, copy_facts[i].rhs, copy_facts[i].offset);
    }
    if (luf_src_idx >= 0 && (uint32_t)luf_src_idx < s->var_count && luf_src_idx != nv_idx) {
        luf_union(s, (uint32_t)nv_idx, (uint32_t)luf_src_idx, luf_off);
    }
}

static void check_iv_spawn(IChecker *ic, const SpawnBlock *sb, IState *s) {
    for (uint32_t c = 0u; c < sb->capture_count; c++) {
        if (!sb->captures[c].is_mut) { continue; }
        const char *name = sb->captures[c].name;
        istate_invalidate_var(s, name, false);
        IVar *cv = istate_find(s, name);
        if (cv != NULL) {
            cv->range = iv_type_top(cv->var_type);
            cv->len_of[0] = '\0';
            if (cv->is_container) { cv->len_range = container_reset_len(cv); }
        }
    }
    size_t mark = ic->arena->offset_bytes;
    IState *child = istate_clone(ic, s);
    LoopEdge *saved_edge = ic->edge;
    BranchYield *saved_by = ic->branch_yield;
    ic->edge = NULL;
    ic->branch_yield = NULL;
    (void)check_iv_block(ic, sb->body, sb->body_count, child);
    ic->edge = saved_edge;
    ic->branch_yield = saved_by;
    if (can_rewind_iv(ic, s, mark)) { ic->arena->offset_bytes = mark; }
}

static bool check_iv_stmt_block(IChecker *ic, Stmt *st, IState *s) {
    if (st->kind == ST_WITH) {
        Interval iv = eval_expr_iv(ic, st->u.with_st.init, s, true);
        uint32_t base_v = s->var_count;
        bind_var_from_expr(ic->prog, s, st->u.with_st.name, st->u.with_st.inferred_type,
                           st->u.with_st.init, iv);
        bool r = check_iv_block(ic, st->u.with_st.body, st->u.with_st.body_count, s);
        istate_pop_to(s, base_v);
        return r;
    }
    if (st->kind == ST_WITH_COWN) {
        (void)eval_expr_iv(ic, st->u.with_cown_st.init, s, true);
        uint32_t base_v = s->var_count;
        istate_push(s, st->u.with_cown_st.name, st->u.with_cown_st.cown_type,
                    iv_type_top(st->u.with_cown_st.cown_type));
        bool r = check_iv_block(ic, st->u.with_cown_st.body, st->u.with_cown_st.body_count, s);
        istate_pop_to(s, base_v);
        return r;
    }
    if (st->kind == ST_WHEN) {
        size_t mark = ic->arena->offset_bytes;
        for (uint32_t a = 0u; a < st->u.when_st.arm_count; a++) {
            const WhenArm *arm = &st->u.when_st.arms[a];
            IState *ws = istate_clone(ic, s);
            for (uint32_t i = 0u; i < arm->cown_count; i++) {
                istate_push(ws, arm->cowns[i], arm->elem_types[i],
                            iv_type_top(arm->elem_types[i]));
                IVar *wv = istate_find(ws, arm->cowns[i]);
                if (wv != NULL) { wv->is_when_cown = true; wv->cown_type = arm->elem_types[i]; }
            }
            (void)check_iv_block(ic, arm->body, arm->body_count, ws);
        }
        if (can_rewind_iv(ic, s, mark)) { ic->arena->offset_bytes = mark; }
        return false;
    }
    if (st->kind == ST_SCOPE) {
        return check_iv_block(ic, st->u.scope_st.body, st->u.scope_st.body_count, s);
    }
    if (st->kind == ST_SPAWN) {
        check_iv_spawn(ic, st->u.spawn_st, s);
        return false;
    }
    uint32_t prev_eff = ic->effs;
    ic->effs |= effect_bit_by_name(st->u.handle_st.effect);
    uint32_t base_v = s->var_count;
    bool r = check_iv_block(ic, st->u.handle_st.body, st->u.handle_st.body_count, s);
    istate_pop_to(s, base_v);
    ic->effs = prev_eff;
    return r;
}

static void check_iv_assign_target(IChecker *ic, Stmt *st, Expr *lhs,
                                   TokKind op, Interval res_iv) {
    if (lhs->kind == EX_INDEX && lhs->u.index_expr.base->resolved_type != NULL) {
        const char *bn = lhs->u.index_expr.base->resolved_type->name;
        bool is_byte_ct = strcmp(bn, "Bytes") == 0 || strcmp(bn, "ByteBuf") == 0;
        bool wrap_op = (op == TK_PLUS_WRAP_EQ || op == TK_MINUS_WRAP_EQ);
        if (is_byte_ct && !wrap_op && ic->dry_depth == 0u) {
            bool byte_safe = (res_iv.lo >= 0 && res_iv.hi <= 255);
            st->u.assign_st.arith_proved_safe =
                (op == TK_EQ ? byte_safe : (st->u.assign_st.arith_proved_safe && byte_safe));
            if (byte_safe) {
                cert_emit_width(ic, st->line, st->col, res_iv, 0, 255);
            } else if ((ic->effs & EFF_PANIC) == 0u) {
                ProofGoal goal;
                build_width_proof_goal("byte", res_iv, 0, 255, &goal);
                diag_add_proof(ic->dl, "R503", st->line, st->col,
                               "byte index assignment cannot be proved within [0, 255]",
                               "mask with '& 255', bound value to [0, 255], or add 'with Panic'",
                               &goal);
            } else if (st->u.assign_st.has_unmanaged_linear) {
                diag_add(ic->dl, "R201", st->line, st->col,
                         "unmanaged linear resource could leak on byte trap",
                         "manage linear resources with 'with ... close' or 'defer' first");
            }
        }
    }
}

static void update_var_after_assign(IChecker *ic, IState *s, const char *vname,
                                    TokKind op, const Expr *rhs, Interval res_iv) {
    Interval new_len = iv_make(0, 0);
    bool known_len = false;
    if (op == TK_EQ && rhs->kind == EX_STR) {
        uint32_t dl = decoded_str_len_iv(rhs->u.str_lit.bytes, rhs->u.str_lit.length);
        new_len = iv_const((int64_t)dl);
        known_len = true;
    } else if (op == TK_EQ && rhs->kind == EX_SUBSLICE) {
        new_len = subslice_len_iv(ic->prog, s, rhs);
        known_len = true;
    } else if (op == TK_EQ && rhs->kind == EX_CALL && rhs->u.call.callee_mod[0] == '\0' &&
               strcmp(rhs->u.call.callee, "str_slice") == 0 && rhs->u.call.arg_count == 1u &&
               rhs->u.call.args[0].expr->kind == EX_STR) {
        const Expr *se = rhs->u.call.args[0].expr;
        uint32_t dl = decoded_str_len_iv(se->u.str_lit.bytes, se->u.str_lit.length);
        new_len = iv_const((int64_t)dl);
        known_len = true;
    }
    char len_t[RAIN_IDENT_LEN_MAX];
    bool has_lt = (op == TK_EQ) && extract_len_target(s, rhs, len_t);
    char luf_sv[RAIN_IDENT_LEN_MAX];
    int64_t luf_off = 0;
    bool has_luf = (op == TK_EQ) &&
                   extract_var_plus_const(ic->prog, s, rhs, luf_sv, &luf_off) &&
                   strcmp(luf_sv, vname) != 0;
    int32_t luf_si = has_luf ? istate_find_idx(s, luf_sv) : -1;
    istate_invalidate_var(s, vname, false);
    istate_invalidate_when_aliases(s, vname, false);
    int32_t li = istate_find_idx(s, vname);
    if (li >= 0) {
        IVar *v = &s->vars[li];
        v->range = res_iv;
        v->origin_line = rhs->line;
        v->origin_kind = (rhs->kind == EX_INT) ? PROV_CONST : PROV_ASSIGN;
        v->len_of[0] = '\0';
        if (v->is_container) {
            v->len_range = known_len ? new_len : container_reset_len(v);
        }
        if (has_lt) { strncpy(v->len_of, len_t, RAIN_IDENT_LEN_MAX - 1u); }
        if (luf_si >= 0 && luf_si != li &&
            !(v->is_when_cown && s->vars[luf_si].is_when_cown)) {
            luf_union(s, (uint32_t)li, (uint32_t)luf_si, luf_off);
        }
    }
}

static void check_iv_assign(IChecker *ic, Stmt *st, IState *s) {
    Expr *lhs = st->u.assign_st.lhs;
    Interval val_iv = eval_expr_iv(ic, st->u.assign_st.value, s, true);
    Interval cur_iv = eval_expr_iv(ic, lhs, s, true);
    TokKind op = st->u.assign_st.op;
    Interval res_iv = val_iv;
    const TypeRef *lty = lhs->resolved_type;
    bool is_byte_idx = lhs->kind == EX_INDEX && lhs->u.index_expr.base->resolved_type != NULL &&
                       (strcmp(lhs->u.index_expr.base->resolved_type->name, "Bytes") == 0 ||
                        strcmp(lhs->u.index_expr.base->resolved_type->name, "ByteBuf") == 0);
    if (op != TK_EQ && is_int_scalar_type(lty)) {
        Interval tb = is_byte_idx ? iv_top() : iv_type_top(lty);
        bool is_i64 = is_byte_idx || strcmp(lty->name, "Int") == 0;
        rain_i128 lo = 0;
        rain_i128 hi = 0;
        if (op == TK_PLUSEQ || op == TK_PLUS_WRAP_EQ) {
            lo = i128_sat_add(cur_iv.lo, val_iv.lo);
            hi = i128_sat_add(cur_iv.hi, val_iv.hi);
        } else {
            lo = i128_sat_sub(cur_iv.lo, val_iv.hi);
            hi = i128_sat_sub(cur_iv.hi, val_iv.lo);
        }
        bool safe = (lo >= tb.lo && hi <= tb.hi);
        if (op == TK_PLUSEQ || op == TK_MINUSEQ) {
            if (ic->dry_depth == 0u) {
                st->u.assign_st.arith_proved_safe = safe;
                const char *cop = (op == TK_PLUSEQ) ? "add" : "sub";
                if (safe && is_i64) {
                    cert_emit_arith(ic, s, st->line, st->col, cop, cur_iv, val_iv, -1, -1);
                } else if (safe) {
                    cert_emit_bounded_arith(ic, s, st->line, st->col, cop, cur_iv, val_iv,
                                            tb.lo, tb.hi, -1);
                } else if ((ic->effs & EFF_PANIC) == 0u) {
                    const char *ln = (lhs->kind == EX_VAR) ? lhs->u.var_name : "lhs";
                    const char *sym = (op == TK_PLUSEQ) ? "+" : "-";
                    ProofGoal goal;
                    build_arith_proof_goal(ln, sym, "rhs", cur_iv, val_iv, lo, hi,
                                           tb.lo, tb.hi, &goal);
                    diag_add_proof(ic->dl, "R503", st->line, st->col,
                                   "compound assignment cannot be proved overflow-free",
                                   "bound operands, use +%=/-%=, or add 'with Panic'", &goal);
                } else if (st->u.assign_st.has_unmanaged_linear) {
                    diag_add(ic->dl, "R201", st->line, st->col,
                             "unmanaged linear resource could leak on compound overflow trap",
                             "manage linear resources with 'with ... close' or 'defer' first");
                }
            }
            res_iv = safe ? iv_make(lo, hi) : iv_clamp_type(is_byte_idx ? NULL : lty, lo, hi);
        } else {
            res_iv = safe ? iv_make(lo, hi) : tb;
        }
    }
    check_iv_assign_target(ic, st, lhs, op, res_iv);
    if (lhs->kind == EX_VAR) {
        update_var_after_assign(ic, s, lhs->u.var_name, op, st->u.assign_st.value, res_iv);
    } else {
        char lpath[RAIN_IDENT_LEN_MAX];
        if (iv_expr_path(lhs, lpath)) {
            istate_invalidate_var(s, lpath, false);
            istate_invalidate_when_aliases(s, lpath, false);
        }
    }
}

static bool check_iv_match(IChecker *ic, Stmt *st, IState *s) {
    (void)eval_expr_iv(ic, st->u.match_st.scrutinee, s, true);
    uint32_t base_v = s->var_count;
    size_t mark = ic->arena->offset_bytes;
    bool all_ret = st->u.match_st.arm_count > 0u;
    bool has_out = false;
    IState *joined = NULL;
    for (uint32_t i = 0u; i < st->u.match_st.arm_count; i++) {
        const MatchArm *arm = &st->u.match_st.arms[i];
        IState *as = istate_clone(ic, s);
        for (uint32_t b = 0u; b < arm->bind_count; b++) {
            if (!arm->is_discard[b] && arm->bind_types[b] != NULL) {
                istate_push(as, arm->binds[b], arm->bind_types[b],
                            iv_type_top(arm->bind_types[b]));
            }
        }
        bool aret = check_iv_block(ic, arm->body, arm->body_count, as);
        istate_pop_to(as, base_v);
        if (!aret) {
            all_ret = false;
            if (!has_out) {
                joined = as;
                has_out = true;
            } else {
                istate_join(joined, as);
            }
        }
    }
    if (!all_ret && has_out) {
        istate_copy_from(s, joined);
        s->var_count = base_v;
    }
    if (can_rewind_iv(ic, s, mark)) { ic->arena->offset_bytes = mark; }
    return all_ret;
}

static bool check_iv_stmt(IChecker *ic, Stmt *st, IState *s) {
    assert(st != NULL);
    switch (st->kind) {
        case ST_LET: {
            Interval iv = eval_expr_iv(ic, st->u.let_st.init, s, true);
            bind_var_from_expr(ic->prog, s, st->u.let_st.name, st->u.let_st.inferred_type,
                               st->u.let_st.init, iv);
            return false;
        }
        case ST_UNPACK: {
            (void)eval_expr_iv(ic, st->u.unpack_st.init, s, true);
            for (uint32_t i = 0u; i < st->u.unpack_st.bind_count; i++) {
                const FieldBind *fb = &st->u.unpack_st.binds[i];
                if (!fb->is_discard) {
                    istate_push(s, fb->bind_name, fb->field_type, iv_type_top(fb->field_type));
                }
            }
            return false;
        }
        case ST_ASSIGN: check_iv_assign(ic, st, s); return false;
        case ST_DISCARD:
            (void)eval_expr_iv(ic, st->u.discard_st.value, s, true);
            return false;
        case ST_RETURN:
            (void)eval_expr_iv(ic, st->u.ret_st.value, s, true);
            return true;
        case ST_CALL: {
            const Expr *ce = st->u.call_st.call_expr;
            (void)eval_expr_iv(ic, st->u.call_st.call_expr, s, true);
            return ce->kind == EX_CALL && ce->u.call.callee_mod[0] == '\0' &&
                   strcmp(ce->u.call.callee, "panic") == 0;
        }
        case ST_IF: return check_iv_if(ic, st, s);
        case ST_WHILE:
        case ST_FOR_RANGE:
        case ST_FOR_EACH: check_iv_loop(ic, st, s); return false;
        case ST_BREAK:
        case ST_CONTINUE: capture_loop_edge(ic, s, st->kind); return true;
        case ST_MATCH: return check_iv_match(ic, st, s);
        case ST_DEFER: return false;
        case ST_RETRY: return true;
        case ST_YIELD: {
            Interval yiv = eval_expr_iv(ic, st->u.yield_st.value, s, true);
            BranchYield *by = ic->branch_yield;
            if (by != NULL) {
                if (!by->reached) {
                    by->val_iv = yiv;
                    istate_copy_from(by->state, s);
                    istate_pop_to(by->state, by->base);
                    by->reached = true;
                } else {
                    by->val_iv = iv_join(by->val_iv, yiv);
                    size_t mark = ic->arena->offset_bytes;
                    IState *out = istate_clone(ic, s);
                    istate_pop_to(out, by->base);
                    istate_join(by->state, out);
                    if (can_rewind_iv(ic, s, mark)) { ic->arena->offset_bytes = mark; }
                }
            }
            return true;
        }
        case ST_WITH:
        case ST_WITH_COWN:
        case ST_WHEN:
        case ST_SCOPE:
        case ST_SPAWN:
        case ST_HANDLE: return check_iv_stmt_block(ic, st, s);
    }
    return false;
}

static bool check_iv_block(IChecker *ic, Stmt **stmts, uint32_t count, IState *s) {
    assert(ic != NULL);
    assert(s != NULL);
    uint32_t base_v = s->var_count;
    for (uint32_t i = 0u; i < count; i++) {
        if (check_iv_stmt(ic, stmts[i], s)) {
            istate_pop_to(s, base_v);
            return true;
        }
    }
    istate_pop_to(s, base_v);
    return false;
}

void check_intervals_and_bounds(RainArena *arena, Program *prog, const char *cert_path,
                                uint32_t real_fn_count, DiagList *dl) {
    assert(arena != NULL);
    assert(prog != NULL);
    assert(dl != NULL);
    FILE *cert_out = NULL;
    uint32_t cert_count = 0u;
    uint32_t proved_count = 0u;
    uint32_t dropped_count = 0u;
    if (cert_path != NULL) {
        cert_out = fopen(cert_path, "wb");
        if (cert_out == NULL) {
            diag_add(dl, "R901", 1u, 1u, "cannot open certificate output file",
                     "verify --emit-certs output directory is writable");
            return;
        }
        fputs("[\n", cert_out);
    }
    RainArena iv_sc = arena_carve_top(arena, (size_t)RAIN_ENV_SCRATCH_BYTES);
    for (uint32_t i = 0u; i < prog->fn_count; i++) {
        FnDef *fn = &prog->fns[i];
        if (fn->is_extern || fn->is_derived) { continue; }
        iv_sc.offset_bytes = 0u;
        FILE *fn_certs = i < real_fn_count ? cert_out : NULL;
        IChecker ic = {&iv_sc, prog, dl, fn->effects, 0u, NULL, NULL, fn_certs, fn->name,
                       fn->origin_module, &cert_count, &proved_count, &dropped_count, 0u, 0u};
        IState *s = istate_new(&iv_sc);
        for (uint32_t p = 0u; p < fn->param_count; p++) {
            istate_push(s, fn->params[p].name, fn->params[p].type_ref,
                        iv_type_top(fn->params[p].type_ref));
        }
        (void)check_iv_block(&ic, fn->body, fn->body_count, s);
    }
    for (uint32_t t = 0u; t < prog->test_count; t++) {
        iv_sc.offset_bytes = 0u;
        IChecker ic = {&iv_sc, prog, dl, 0u, 0u, NULL, NULL, cert_out, prog->tests[t].name,
                       "", &cert_count, &proved_count, &dropped_count, 0u, 0u};
        IState *s = istate_new(&iv_sc);
        (void)check_iv_block(&ic, prog->tests[t].body, prog->tests[t].body_count, s);
    }
    arena_release_top(arena, &iv_sc);
    if (cert_out != NULL) {
        fputs(cert_count > 0u ? "\n]\n" : "]\n", cert_out);
        bool io_err = ferror(cert_out) != 0;
        if (fclose(cert_out) != 0 || io_err) {
            diag_add(dl, "R901", 1u, 1u, "failed writing certificate output file",
                     "check disk space and output path permissions");
        } else if (cert_count != proved_count || dropped_count != 0u) {
            diag_add(dl, "R902", 1u, 1u, "certificate emission incomplete (emitted != proved)",
                     "every proved Wuffs/LUF site must emit a verifiable certificate");
        }
    }
}
