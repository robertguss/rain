#ifndef RAIN_BUILTIN_REG_H
#define RAIN_BUILTIN_REG_H

#include "rainc.h"

enum {
    BF_FALLIBLE = 1u << 0,
    BF_BLOCKS_WHEN = 1u << 1,
    BF_POLY = 1u << 2,
    BF_ALIAS_ARG1 = 1u << 3,
    BF_APPEND_ONLY = 1u << 4,
    BF_HAS_IV = 1u << 5
};

enum { RAIN_BUILTIN_ARITY_MAX = 6u };

typedef struct {
    const char *name;
    uint32_t effect;
    uint16_t flags;
    uint8_t arity;
    uint8_t param_modes[RAIN_BUILTIN_ARITY_MAX];
    TypeRef *ret_type;
    TypeRef *arg_types[RAIN_BUILTIN_ARITY_MAX];
    const char *closer_type;
    int64_t iv_lo;
    int64_t iv_hi;
} BuiltinSpec;

extern TypeRef TY_ANY_SLICE;

const BuiltinSpec *builtin_spec_find(const char *name);
const BuiltinSpec *builtin_spec_table(size_t *out_count);
TypeRef *builtin_spec_result(RainArena *arena, const BuiltinSpec *spec);
bool builtin_spec_arg_needs_ptr(const BuiltinSpec *spec, uint32_t idx);
TypeRef *file_stat_field_type(const char *name);

#endif
