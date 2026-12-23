#ifndef RAIN_RT_WASM_H
#define RAIN_RT_WASM_H

#ifndef RAIN_WASM_RT
#define RAIN_WASM_RT 1
#endif

#ifndef RAIN_WASM_WASI
#define RAIN_WASM_WASI 0
#endif

#include "rain_rt.h"

#if RAIN_WASM_WASI
typedef struct {
    const uint8_t *buf;
    uint32_t buf_len;
} Rain_WasiCiovec;
_Static_assert(sizeof(Rain_WasiCiovec) == 8u, "wasi ciovec layout");

typedef struct {
    uint8_t *buf;
    uint32_t buf_len;
} Rain_WasiIovec;
_Static_assert(sizeof(Rain_WasiIovec) == 8u, "wasi iovec layout");

typedef struct {
    uint32_t id;
    uint32_t pad0;
    uint64_t timeout;
    uint64_t precision;
    uint16_t flags;
    uint16_t pad1;
    uint32_t pad2;
} Rain_WasiSubClock;
_Static_assert(sizeof(Rain_WasiSubClock) == 32u, "wasi sub clock layout");

typedef struct {
    uint64_t userdata;
    uint8_t type;
    uint8_t pad[7];
    Rain_WasiSubClock clock;
} Rain_WasiSub;
_Static_assert(sizeof(Rain_WasiSub) == 48u, "wasi subscription layout");
_Static_assert(offsetof(Rain_WasiSub, type) == 8u, "wasi sub type offset");
_Static_assert(offsetof(Rain_WasiSub, clock) == 16u, "wasi sub clock offset");

typedef struct {
    uint64_t userdata;
    uint16_t error;
    uint8_t type;
    uint8_t pad0[5];
    uint64_t nbytes;
    uint16_t flags;
    uint8_t pad1[6];
} Rain_WasiEvent;
_Static_assert(sizeof(Rain_WasiEvent) == 32u, "wasi event layout");
#endif

void *rain_wasm_raw_alloc(size_t size);
void *rain_wasm_raw_realloc(void *ptr, size_t new_size);
void rain_wasm_raw_free(void *ptr);
int64_t rain_wasm_live_allocs(void);
bool rain_wasm_pump_one(void);
void rain_wasm_write_fd(int32_t fd, const uint8_t *data, uint32_t len);
const char *rain_wasm_getenv_cstr(const char *name);
bool rain_wasm_csprng_fill(uint8_t *dst, uint32_t len);
void rain_wasm_mock_cleanup(void);

uint8_t *rain_wasm_alloc(uint32_t size);
void rain_wasm_free(void *ptr);

#endif
