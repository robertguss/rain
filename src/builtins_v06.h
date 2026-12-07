#ifndef RAIN_BUILTINS_V06_H
#define RAIN_BUILTINS_V06_H

#include "rainc.h"

TypeRef *v06_builtin_result(RainArena *arena, const char *name);
TypeRef *file_stat_field_type(const char *name);

#endif
