#include "rain_rt_core.h"

void rain_backend_print(const uint8_t *data, uint32_t len);

static uint64_t f64_raw_bits(double x) {
    uint64_t u = 0ull;
    rain_mem_copy(&u, &x, 8u);
    return u;
}

static double f64_from_raw(uint64_t u) {
    double d = 0.0;
    rain_mem_copy(&d, &u, 8u);
    return d;
}

static uint32_t f32_raw_bits(float x) {
    uint32_t u = 0u;
    rain_mem_copy(&u, &x, 4u);
    return u;
}

static float f32_from_raw(uint32_t u) {
    float f = 0.0f;
    rain_mem_copy(&f, &u, 4u);
    return f;
}

double rain_core_trunc(double x) {
    uint64_t u = f64_raw_bits(x);
    int32_t e = (int32_t)((u >> 52u) & 0x7ffu) - 1023;
    if (e == 1024) return rain_float_canon(x);
    if (e < 0) return f64_from_raw(u & 0x8000000000000000ull);
    if (e >= 52) return x;
    uint64_t mask = ~((1ull << (uint32_t)(52 - e)) - 1ull);
    return f64_from_raw(u & mask);
}

double rain_core_floor(double x) {
    if (__builtin_isnan(x) || __builtin_isinf(x) || x == 0.0) return rain_float_canon(x);
    double t = rain_core_trunc(x);
    return t > x ? (t - 1.0) : t;
}

double rain_core_ceil(double x) {
    if (__builtin_isnan(x) || __builtin_isinf(x) || x == 0.0) return rain_float_canon(x);
    double t = rain_core_trunc(x);
    return t < x ? (t + 1.0) : t;
}

float rain_core_truncf(float x) {
    uint32_t u = f32_raw_bits(x);
    int32_t e = (int32_t)((u >> 23u) & 0xffu) - 127;
    if (e == 128) return rain_f32_canon(x);
    if (e < 0) return f32_from_raw(u & 0x80000000u);
    if (e >= 23) return x;
    uint32_t mask = ~((1u << (uint32_t)(23 - e)) - 1u);
    return f32_from_raw(u & mask);
}

float rain_core_floorf(float x) {
    if (__builtin_isnan(x) || __builtin_isinf(x) || x == 0.0f) return rain_f32_canon(x);
    float t = rain_core_truncf(x);
    return t > x ? (t - 1.0f) : t;
}

float rain_core_ceilf(float x) {
    if (__builtin_isnan(x) || __builtin_isinf(x) || x == 0.0f) return rain_f32_canon(x);
    float t = rain_core_truncf(x);
    return t < x ? (t + 1.0f) : t;
}

float rain_core_fmaf(float a, float b, float c) {
    if (__builtin_isnan(a) || __builtin_isnan(b) || __builtin_isnan(c))
        return f32_from_raw(0x7fc00000u);
    if ((__builtin_isinf(a) && b == 0.0f) || (a == 0.0f && __builtin_isinf(b)))
        return f32_from_raw(0x7fc00000u);
    uint32_t psign = (f32_raw_bits(a) ^ f32_raw_bits(b)) >> 31u;
    uint32_t csign = f32_raw_bits(c) >> 31u;
    if (__builtin_isinf(a) || __builtin_isinf(b)) {
        if (__builtin_isinf(c) && psign != csign) return f32_from_raw(0x7fc00000u);
        return f32_from_raw((psign << 31u) | 0x7f800000u);
    }
    if (__builtin_isinf(c)) return c;
    if (a == 0.0f || b == 0.0f) {
        if (c == 0.0f) return f32_from_raw((psign & csign) << 31u);
        return c;
    }
    if (c == 0.0f) return rain_f32_canon((float)((double)a * (double)b));
    double p = (double)a * (double)b;
    double dc = (double)c;
    double s = p + dc;
    double vp = s - p;
    double err = (p - (s - vp)) + (dc - vp);
    uint64_t sb = f64_raw_bits(s);
    if (err != 0.0 && (sb & 0x7ff0000000000000ull) != 0x7ff0000000000000ull &&
        (sb & 1ull) == 0ull) {
        bool same = ((sb >> 63u) == (f64_raw_bits(err) >> 63u));
        sb = same ? (sb + 1ull) : (sb - 1ull);
        s = f64_from_raw(sb);
    }
    return rain_f32_canon((float)s);
}

typedef struct { uint64_t w0, w1, w2; } Rain_U192;

static void mul64_128(uint64_t a, uint64_t b, uint64_t *hi, uint64_t *lo) {
    uint64_t alo = (uint32_t)a, ahi = a >> 32u;
    uint64_t blo = (uint32_t)b, bhi = b >> 32u;
    uint64_t p0 = alo * blo;
    uint64_t p1 = alo * bhi + (p0 >> 32u);
    uint64_t p2 = ahi * blo + (uint32_t)p1;
    *lo = (p2 << 32u) | (uint32_t)p0;
    *hi = ahi * bhi + (p1 >> 32u) + (p2 >> 32u);
}

static void unpack_f64_norm(uint64_t u, uint32_t *sign, uint64_t *mant, int32_t *exp2) {
    *sign = (uint32_t)(u >> 63u);
    uint32_t re = (uint32_t)((u >> 52u) & 0x7ffu);
    uint64_t m = u & 0x000fffffffffffffull;
    if (re == 0u) {
        int32_t e = -1074;
        while ((m & (1ull << 52u)) == 0ull) { m <<= 1u; e -= 1; }
        *mant = m;
        *exp2 = e;
    } else {
        *mant = m | (1ull << 52u);
        *exp2 = (int32_t)re - 1075;
    }
}

static Rain_U192 u192_shr_sticky(Rain_U192 x, uint32_t sh) {
    if (sh == 0u) return x;
    if (sh >= 192u) {
        uint64_t nz = (x.w0 | x.w1 | x.w2) != 0ull ? 1ull : 0ull;
        return (Rain_U192){ nz, 0ull, 0ull };
    }
    uint64_t sticky = 0ull;
    while (sh >= 64u) {
        sticky |= x.w0;
        x.w0 = x.w1; x.w1 = x.w2; x.w2 = 0ull;
        sh -= 64u;
    }
    if (sh > 0u) {
        sticky |= x.w0 & ((1ull << sh) - 1ull);
        x.w0 = (x.w0 >> sh) | (x.w1 << (64u - sh));
        x.w1 = (x.w1 >> sh) | (x.w2 << (64u - sh));
        x.w2 >>= sh;
    }
    if (sticky != 0ull) x.w0 |= 1ull;
    return x;
}

static Rain_U192 u192_shl1(Rain_U192 x) {
    x.w2 = (x.w2 << 1u) | (x.w1 >> 63u);
    x.w1 = (x.w1 << 1u) | (x.w0 >> 63u);
    x.w0 <<= 1u;
    return x;
}

static int u192_cmp(Rain_U192 a, Rain_U192 b) {
    if (a.w2 != b.w2) return a.w2 < b.w2 ? -1 : 1;
    if (a.w1 != b.w1) return a.w1 < b.w1 ? -1 : 1;
    if (a.w0 != b.w0) return a.w0 < b.w0 ? -1 : 1;
    return 0;
}

static Rain_U192 u192_add(Rain_U192 a, Rain_U192 b) {
    Rain_U192 r;
    r.w0 = a.w0 + b.w0;
    uint64_t c0 = r.w0 < a.w0 ? 1ull : 0ull;
    uint64_t t1 = a.w1 + b.w1;
    uint64_t c1 = t1 < a.w1 ? 1ull : 0ull;
    r.w1 = t1 + c0;
    if (r.w1 < t1) c1 += 1ull;
    r.w2 = a.w2 + b.w2 + c1;
    return r;
}

static Rain_U192 u192_sub(Rain_U192 a, Rain_U192 b) {
    Rain_U192 r;
    uint64_t bw0 = a.w0 < b.w0 ? 1ull : 0ull;
    r.w0 = a.w0 - b.w0;
    uint64_t t1 = a.w1 - b.w1;
    uint64_t bw1 = a.w1 < b.w1 ? 1ull : 0ull;
    if (t1 < bw0) bw1 += 1ull;
    r.w1 = t1 - bw0;
    r.w2 = a.w2 - b.w2 - bw1;
    return r;
}

static double pack_u192_f64(uint32_t rsign, Rain_U192 r, int32_t e_res) {
    while (r.w2 == 0ull && (r.w1 | r.w0) != 0ull) {
        r.w2 = r.w1; r.w1 = r.w0; r.w0 = 0ull;
        e_res -= 64;
    }
    while ((r.w2 >> 60u) != 0ull) {
        r = u192_shr_sticky(r, 1u);
        e_res += 1;
    }
    while ((r.w2 >> 59u) == 0ull) {
        r = u192_shl1(r);
        e_res -= 1;
    }
    int32_t exp_unbiased = e_res + 187;
    if (exp_unbiased > 1023) return f64_from_raw(((uint64_t)rsign << 63u) | 0x7ff0000000000000ull);
    uint32_t biased = 0u;
    if (exp_unbiased < -1022) {
        uint32_t dsh = (uint32_t)(-1022 - exp_unbiased);
        r = u192_shr_sticky(r, dsh);
        biased = 0u;
    } else {
        biased = (uint32_t)(exp_unbiased + 1023);
    }
    uint64_t mant53 = r.w2 >> 7u;
    uint64_t guard = (r.w2 >> 6u) & 1ull;
    uint64_t sticky = ((r.w2 & 0x3full) | r.w1 | r.w0) != 0ull ? 1ull : 0ull;
    if (guard != 0ull && (sticky != 0ull || (mant53 & 1ull) != 0ull)) {
        mant53 += 1ull;
        if (biased == 0u && mant53 == (1ull << 52u)) {
            biased = 1u;
        } else if (mant53 == (1ull << 53u)) {
            mant53 >>= 1u;
            biased += 1u;
            if (biased >= 0x7ffu)
                return f64_from_raw(((uint64_t)rsign << 63u) | 0x7ff0000000000000ull);
        }
    }
    return f64_from_raw(((uint64_t)rsign << 63u) | ((uint64_t)biased << 52u) |
                        (mant53 & 0x000fffffffffffffull));
}

double rain_core_fma(double a, double b, double c) {
    if (__builtin_isnan(a) || __builtin_isnan(b) || __builtin_isnan(c))
        return f64_from_raw(0x7ff8000000000000ull);
    if ((__builtin_isinf(a) && b == 0.0) || (a == 0.0 && __builtin_isinf(b)))
        return f64_from_raw(0x7ff8000000000000ull);
    uint64_t ua = f64_raw_bits(a), ub = f64_raw_bits(b), uc = f64_raw_bits(c);
    uint32_t psign = (uint32_t)((ua ^ ub) >> 63u);
    uint32_t csign = (uint32_t)(uc >> 63u);
    if (__builtin_isinf(a) || __builtin_isinf(b)) {
        if (__builtin_isinf(c) && psign != csign) return f64_from_raw(0x7ff8000000000000ull);
        return f64_from_raw(((uint64_t)psign << 63u) | 0x7ff0000000000000ull);
    }
    if (__builtin_isinf(c)) return c;
    if (a == 0.0 || b == 0.0) {
        if (c == 0.0) return f64_from_raw((uint64_t)(psign & csign) << 63u);
        return c;
    }
    if (c == 0.0) return rain_float_canon(a * b);
    uint32_t sa = 0u, sb = 0u, sc = 0u;
    uint64_t ma = 0ull, mb = 0ull, mc = 0ull, phi = 0ull, plo = 0ull;
    int32_t ea = 0, eb = 0, ec = 0;
    unpack_f64_norm(ua, &sa, &ma, &ea);
    unpack_f64_norm(ub, &sb, &mb, &eb);
    unpack_f64_norm(uc, &sc, &mc, &ec);
    mul64_128(ma, mb, &phi, &plo);
    Rain_U192 p = { 0ull, plo << 18u, (phi << 18u) | (plo >> 46u) };
    int32_t ep = ea + eb - 82;
    Rain_U192 cv = { 0ull, 0ull, mc << 6u };
    int32_t ec_adj = ec - 134;
    int32_t e_res = ep;
    if (ep >= ec_adj) {
        cv = u192_shr_sticky(cv, (uint32_t)(ep - ec_adj));
    } else {
        p = u192_shr_sticky(p, (uint32_t)(ec_adj - ep));
        e_res = ec_adj;
    }
    if (psign == sc) return pack_u192_f64(psign, u192_add(p, cv), e_res);
    int cmp = u192_cmp(p, cv);
    if (cmp == 0) return 0.0;
    if (cmp > 0) return pack_u192_f64(psign, u192_sub(p, cv), e_res);
    return pack_u192_f64(sc, u192_sub(cv, p), e_res);
}

enum { RAIN_BIGDEC_CAP = 1152u, RAIN_BIGDEC_PARSE_MAX = 800u };

typedef struct {
    uint8_t d[RAIN_BIGDEC_CAP];
    uint32_t nd;
    int32_t dp;
    bool neg;
    bool trunc;
} Rain_BigDec;

static const double k_pow10_exact[23] = {
    1e0, 1e1, 1e2, 1e3, 1e4, 1e5, 1e6, 1e7, 1e8, 1e9, 1e10, 1e11,
    1e12, 1e13, 1e14, 1e15, 1e16, 1e17, 1e18, 1e19, 1e20, 1e21, 1e22
};

static void bigdec_trim(Rain_BigDec *bd) {
    while (bd->nd > 0u && bd->d[bd->nd - 1u] == 0u) bd->nd -= 1u;
    if (bd->nd == 0u) bd->dp = 0;
}

static void bigdec_shl_step(Rain_BigDec *bd, uint32_t k) {
    RAIN_CORE_ASSERT(k >= 1u && k <= 29u);
    static const uint8_t max_new[30] = {
        0, 1, 1, 1, 2, 2, 2, 3, 3, 3, 4, 4, 4, 4, 5,
        5, 5, 6, 6, 6, 7, 7, 7, 7, 8, 8, 8, 9, 9, 9
    };
    uint32_t nup = max_new[k];
    uint64_t rem = 0ull;
    for (uint32_t i = bd->nd; i > 0u; i--) {
        uint64_t v = ((uint64_t)bd->d[i - 1u] << k) + rem;
        rem = v / 10ull;
        uint8_t dig = (uint8_t)(v - rem * 10ull);
        uint32_t dst = i - 1u + nup;
        if (dst < RAIN_BIGDEC_CAP) bd->d[dst] = dig;
        else if (dig != 0u) bd->trunc = true;
    }
    uint32_t pos = nup;
    while (rem > 0ull) {
        pos -= 1u;
        bd->d[pos] = (uint8_t)(rem % 10ull);
        rem /= 10ull;
    }
    uint32_t added = nup - pos;
    uint32_t total = bd->nd + nup;
    if (total > RAIN_BIGDEC_CAP) total = RAIN_BIGDEC_CAP;
    if (pos > 0u) {
        for (uint32_t j = pos; j < total; j++) bd->d[j - pos] = bd->d[j];
    }
    bd->nd = total - pos;
    bd->dp += (int32_t)added;
    bigdec_trim(bd);
}

static void bigdec_shl(Rain_BigDec *bd, uint32_t k) {
    while (bd->nd > 0u && k > 0u) {
        uint32_t step = k > 29u ? 29u : k;
        bigdec_shl_step(bd, step);
        k -= step;
    }
}

static void bigdec_shr_step(Rain_BigDec *bd, uint32_t k) {
    RAIN_CORE_ASSERT(k >= 1u && k <= 29u);
    uint64_t r = 0ull;
    uint64_t mask = (1ull << k) - 1ull;
    uint32_t orig_nd = bd->nd;
    uint32_t w = 0u;
    for (uint32_t i = 0u; i < orig_nd || r > 0ull; i++) {
        uint64_t dig = i < orig_nd ? (uint64_t)bd->d[i] : 0ull;
        r = r * 10ull + dig;
        uint8_t q = (uint8_t)(r >> k);
        r &= mask;
        if (w == 0u && q == 0u) {
            bd->dp -= 1;
            continue;
        }
        if (w < RAIN_BIGDEC_CAP) {
            bd->d[w++] = q;
        } else {
            if (q != 0u) bd->trunc = true;
            if (i + 1u >= orig_nd) {
                if (r != 0ull) bd->trunc = true;
                break;
            }
        }
    }
    bd->nd = w;
    bigdec_trim(bd);
}

static void bigdec_shr(Rain_BigDec *bd, uint32_t k) {
    while (bd->nd > 0u && k > 0u) {
        uint32_t step = k > 29u ? 29u : k;
        bigdec_shr_step(bd, step);
        k -= step;
    }
}

static bool bigdec_parse_slice(Rain_Slice s, Rain_BigDec *bd) {
    if (s.len == 0u || s.len > RAIN_BYTES_MAX) return false;
    rain_mem_set(bd, 0, sizeof(*bd));
    uint32_t p = 0u, d1 = 0u, d2 = 0u;
    if (s.ptr[p] == '+' || s.ptr[p] == '-') { bd->neg = (s.ptr[p] == '-'); p++; }
    while (p < s.len && s.ptr[p] >= '0' && s.ptr[p] <= '9') {
        uint8_t dg = (uint8_t)(s.ptr[p++] - '0');
        d1++;
        if (bd->nd == 0u && dg == 0u) continue;
        if (bd->nd < RAIN_BIGDEC_PARSE_MAX) { bd->d[bd->nd++] = dg; bd->dp += 1; }
        else { bd->dp += 1; if (dg != 0u) bd->trunc = true; }
    }
    if (p < s.len && s.ptr[p] == '.') {
        p++;
        while (p < s.len && s.ptr[p] >= '0' && s.ptr[p] <= '9') {
            uint8_t dg = (uint8_t)(s.ptr[p++] - '0');
            d2++;
            if (bd->nd == 0u) {
                if (dg == 0u) { bd->dp -= 1; continue; }
                bd->d[bd->nd++] = dg;
            } else if (bd->nd < RAIN_BIGDEC_PARSE_MAX) {
                bd->d[bd->nd++] = dg;
            } else if (dg != 0u) {
                bd->trunc = true;
            }
        }
    }
    if ((d1 == 0u && d2 == 0u) || p > s.len) return false;
    int32_t exp10 = 0;
    if (p < s.len && (s.ptr[p] == 'e' || s.ptr[p] == 'E')) {
        p++;
        bool eneg = false;
        if (p < s.len && (s.ptr[p] == '+' || s.ptr[p] == '-')) { eneg = (s.ptr[p] == '-'); p++; }
        uint32_t ed = 0u;
        while (p < s.len && s.ptr[p] >= '0' && s.ptr[p] <= '9') {
            ed++;
            if (exp10 < 100000) exp10 = exp10 * 10 + (int32_t)(s.ptr[p] - '0');
            p++;
        }
        if (ed == 0u) return false;
        if (eneg) exp10 = -exp10;
    }
    if (p != s.len) return false;
    if (bd->nd == 0u) { bd->dp = 0; return true; }
    bd->dp += exp10;
    bigdec_trim(bd);
    return true;
}

static bool bigdec_should_round_up(const Rain_BigDec *bd, uint32_t pos, bool odd_lsb) {
    if (pos >= bd->nd) return false;
    if (bd->d[pos] > 5u) return true;
    if (bd->d[pos] < 5u) return false;
    for (uint32_t i = pos + 1u; i < bd->nd; i++) {
        if (bd->d[i] != 0u) return true;
    }
    return bd->trunc || odd_lsb;
}

static bool bigdec_to_ieee(Rain_BigDec *bd, uint32_t mbits, int32_t ebias,
                           int32_t emax, uint64_t *out_bits) {
    uint64_t sign_bit = bd->neg ? 1ull : 0ull;
    uint32_t ew = ebias == 1023 ? 11u : 8u;
    if (bd->nd == 0u || bd->dp < -360) {
        *out_bits = sign_bit << (mbits + ew);
        return true;
    }
    if (bd->dp > 315) return false;
    int32_t exp2 = 0;
    while (bd->dp > 0) {
        uint32_t n = bd->dp == 1 ? 1u : (uint32_t)((bd->dp - 1) * 3);
        if (n > 29u) n = 29u;
        bigdec_shr(bd, n);
        exp2 += (int32_t)n;
    }
    while (bd->dp < 0 || (bd->dp == 0 && bd->d[0] < 5u)) {
        uint32_t n = bd->dp == 0 ? 1u : (uint32_t)((-bd->dp) * 3);
        if (n > 29u) n = 29u;
        bigdec_shl(bd, n);
        exp2 -= (int32_t)n;
    }
    exp2 -= 1;
    if (exp2 > emax) return false;
    uint32_t need = mbits + 1u;
    int32_t emin = 1 - ebias;
    if (exp2 < emin) {
        int32_t d = emin - exp2;
        if (d > (int32_t)need + 1) {
            *out_bits = sign_bit << (mbits + ew);
            return true;
        }
        bigdec_shr(bd, (uint32_t)d);
        exp2 = emin - 1;
    }
    bigdec_shl(bd, need);
    uint64_t m = 0ull;
    uint32_t int_n = bd->dp > 0 ? (uint32_t)bd->dp : 0u;
    for (uint32_t i = 0u; i < int_n && i < bd->nd; i++) m = m * 10ull + bd->d[i];
    for (uint32_t i = bd->nd; i < int_n; i++) m *= 10ull;
    if (bigdec_should_round_up(bd, int_n, (m & 1ull) != 0ull)) {
        m += 1ull;
        if (m == (1ull << (mbits + 1u))) { m >>= 1u; exp2 += 1; if (exp2 > emax) return false; }
    }
    uint64_t ebits = (exp2 < emin && (m & (1ull << mbits)) == 0ull)
                         ? 0ull : (uint64_t)(exp2 < emin ? 1 : (exp2 + ebias));
    *out_bits = (sign_bit << (mbits + ew)) | (ebits << mbits) | (m & ((1ull << mbits) - 1ull));
    return true;
}

static bool fast_clinger_f64(const Rain_BigDec *bd, double *out) {
    if (bd->trunc || bd->nd == 0u || bd->nd > 15u) return false;
    int32_t exp10 = bd->dp - (int32_t)bd->nd;
    if (exp10 < -22 || exp10 > 22) return false;
    uint64_t mant = 0ull;
    for (uint32_t i = 0u; i < bd->nd; i++) mant = mant * 10ull + bd->d[i];
    double v = (double)mant;
    if (exp10 > 0) v *= k_pow10_exact[exp10];
    else if (exp10 < 0) v /= k_pow10_exact[-exp10];
    *out = bd->neg ? -v : v;
    return true;
}

RainRes_Float64_Int rain_slice_parse_float(Rain_Slice s) {
    Rain_BigDec bd;
    if (!bigdec_parse_slice(s, &bd))
        return (RainRes_Float64_Int){ .is_ok = false, .err = 1 };
    if (bd.nd == 0u)
        return (RainRes_Float64_Int){ .is_ok = true, .ok = bd.neg ? -0.0 : 0.0 };
    double fast = 0.0;
    if (fast_clinger_f64(&bd, &fast))
        return (RainRes_Float64_Int){ .is_ok = true, .ok = fast };
    uint64_t bits = 0ull;
    if (!bigdec_to_ieee(&bd, 52u, 1023, 1023, &bits))
        return (RainRes_Float64_Int){ .is_ok = false, .err = 1 };
    double v = f64_from_raw(bits);
    if (!__builtin_isfinite(v))
        return (RainRes_Float64_Int){ .is_ok = false, .err = 1 };
    return (RainRes_Float64_Int){ .is_ok = true, .ok = v };
}

RainRes_f32_Int rain_slice_parse_f32(Rain_Slice s) {
    Rain_BigDec bd;
    if (!bigdec_parse_slice(s, &bd))
        return (RainRes_f32_Int){ .is_ok = false, .err = 1 };
    if (bd.nd == 0u)
        return (RainRes_f32_Int){ .is_ok = true, .ok = bd.neg ? -0.0f : 0.0f };
    if (!bd.trunc && bd.nd <= 7u) {
        int32_t exp10 = bd.dp - (int32_t)bd.nd;
        if (exp10 >= -10 && exp10 <= 10) {
            uint32_t mant = 0u;
            for (uint32_t i = 0u; i < bd.nd; i++) mant = mant * 10u + bd.d[i];
            float vf = exp10 >= 0 ? (float)((double)mant * k_pow10_exact[exp10])
                                  : (float)((double)mant / k_pow10_exact[-exp10]);
            if ((exp10 >= 0 && exp10 <= 10 && bd.nd + (uint32_t)exp10 <= 7u)) {
                return (RainRes_f32_Int){ .is_ok = true, .ok = bd.neg ? -vf : vf };
            }
        }
    }
    uint64_t bits = 0ull;
    if (!bigdec_to_ieee(&bd, 23u, 127, 127, &bits))
        return (RainRes_f32_Int){ .is_ok = false, .err = 1 };
    float v = f32_from_raw((uint32_t)bits);
    if (!__builtin_isfinite(v))
        return (RainRes_f32_Int){ .is_ok = false, .err = 1 };
    return (RainRes_f32_Int){ .is_ok = true, .ok = rain_f32_canon(v) };
}

static void bigdec_from_u64_exp2(Rain_BigDec *bd, bool neg, uint64_t mant, int32_t exp2) {
    rain_mem_set(bd, 0, sizeof(*bd));
    bd->neg = neg;
    if (mant == 0ull) return;
    uint8_t rev[24];
    uint32_t n = 0u;
    while (mant > 0ull) { rev[n++] = (uint8_t)(mant % 10ull); mant /= 10ull; }
    for (uint32_t i = 0u; i < n; i++) bd->d[i] = rev[n - 1u - i];
    bd->nd = n;
    bd->dp = (int32_t)n;
    bigdec_trim(bd);
    while (exp2 > 0) {
        uint32_t step = exp2 > 29 ? 29u : (uint32_t)exp2;
        bigdec_shl(bd, step);
        exp2 -= (int32_t)step;
    }
    while (exp2 < 0) {
        uint32_t step = exp2 < -29 ? 29u : (uint32_t)(-exp2);
        bigdec_shr(bd, step);
        exp2 += (int32_t)step;
    }
}

static void bigdec_round_prec(Rain_BigDec *bd, uint32_t prec) {
    if (bd->nd <= prec || prec == 0u) return;
    bool up = bigdec_should_round_up(bd, prec, (bd->d[prec - 1u] & 1u) != 0u);
    bd->nd = prec;
    bd->trunc = false;
    if (up) {
        uint32_t i = prec;
        while (i > 0u) {
            i -= 1u;
            if (bd->d[i] < 9u) { bd->d[i] += 1u; bigdec_trim(bd); return; }
            bd->d[i] = 0u;
        }
        bd->d[0] = 1u;
        bd->nd = 1u;
        bd->dp += 1;
        return;
    }
    bigdec_trim(bd);
}

static uint32_t bigdec_emit_g(const Rain_BigDec *src, uint32_t prec, char out[64]) {
    Rain_BigDec bd = *src;
    bigdec_round_prec(&bd, prec);
    uint32_t w = 0u;
    if (bd.neg) out[w++] = '-';
    if (bd.nd == 0u) { out[w++] = '0'; return w; }
    int32_t exp10 = bd.dp - 1;
    if (exp10 >= -4 && exp10 < (int32_t)prec) {
        if (bd.dp <= 0) {
            out[w++] = '0'; out[w++] = '.';
            for (int32_t z = 0; z < -bd.dp; z++) out[w++] = '0';
            for (uint32_t i = 0u; i < bd.nd; i++) out[w++] = (char)('0' + bd.d[i]);
        } else if ((uint32_t)bd.dp >= bd.nd) {
            for (uint32_t i = 0u; i < bd.nd; i++) out[w++] = (char)('0' + bd.d[i]);
            for (uint32_t z = bd.nd; z < (uint32_t)bd.dp; z++) out[w++] = '0';
        } else {
            uint32_t split = (uint32_t)bd.dp;
            for (uint32_t i = 0u; i < split; i++) out[w++] = (char)('0' + bd.d[i]);
            out[w++] = '.';
            for (uint32_t i = split; i < bd.nd; i++) out[w++] = (char)('0' + bd.d[i]);
        }
        return w;
    }
    out[w++] = (char)('0' + bd.d[0]);
    if (bd.nd > 1u) {
        out[w++] = '.';
        for (uint32_t i = 1u; i < bd.nd; i++) out[w++] = (char)('0' + bd.d[i]);
    }
    out[w++] = 'e';
    out[w++] = exp10 < 0 ? '-' : '+';
    uint32_t ae = exp10 < 0 ? (uint32_t)(-exp10) : (uint32_t)exp10;
    if (ae >= 100u) { out[w++] = (char)('0' + (ae / 100u)); ae %= 100u; }
    out[w++] = (char)('0' + (ae / 10u));
    out[w++] = (char)('0' + (ae % 10u));
    return w;
}

static uint32_t fmt_f64_g(double x, uint32_t prec, char out[64]) {
    if (__builtin_isnan(x)) { rain_mem_copy(out, "NaN", 3u); return 3u; }
    if (__builtin_isinf(x)) {
        if (__builtin_signbit(x)) { rain_mem_copy(out, "-Inf", 4u); return 4u; }
        rain_mem_copy(out, "Inf", 3u); return 3u;
    }
    if (x == 0.0) { out[0] = '0'; return 1u; }
    uint32_t sign = 0u; uint64_t mant = 0ull; int32_t exp2 = 0;
    unpack_f64_norm(f64_raw_bits(x), &sign, &mant, &exp2);
    Rain_BigDec bd;
    bigdec_from_u64_exp2(&bd, sign != 0u, mant, exp2);
    return bigdec_emit_g(&bd, prec, out);
}

RainRes_Unit_Int rain_buf_append_u64(Rain_ByteBuf *b, uint64_t x) {
    uint8_t digits[RAIN_DECIMAL_MAX];
    Rain_Slice text = rain_u64_decimal(digits, x);
    return rain_buf_append_raw(b, text.ptr, text.len);
}

RainRes_Unit_Int rain_buf_append_float(Rain_ByteBuf *b, double x) {
    char tmp[64];
    uint32_t k = fmt_f64_g(x, 17u, tmp);
    return rain_buf_append_raw(b, (const uint8_t *)tmp, k);
}

RainRes_Unit_Int rain_buf_append_f32(Rain_ByteBuf *b, float x) {
    char tmp[64];
    uint32_t k = fmt_f64_g(x == 0.0f ? 0.0 : (double)x, 9u, tmp);
    return rain_buf_append_raw(b, (const uint8_t *)tmp, k);
}

RainRes_Unit_Int rain_buf_append_json_float(Rain_ByteBuf *b, double x) {
    if (!__builtin_isfinite(x)) return (RainRes_Unit_Int){ .is_ok = false, .err = 1 };
    if (x == 0.0) return rain_buf_append_raw(b, (const uint8_t *)"0", 1u);
    uint32_t sign = 0u; uint64_t mant = 0ull; int32_t exp2 = 0;
    unpack_f64_norm(f64_raw_bits(x), &sign, &mant, &exp2);
    Rain_BigDec bd;
    bigdec_from_u64_exp2(&bd, sign != 0u, mant, exp2);
    char tmp[64];
    uint32_t k = 0u;
    for (uint32_t p = 15u; p <= 17u; p++) {
        k = bigdec_emit_g(&bd, p, tmp);
        Rain_Slice sl = { .ptr = (const uint8_t *)tmp, .len = k };
        RainRes_Float64_Int pr = rain_slice_parse_float(sl);
        if (p == 17u || (pr.is_ok && pr.ok == x)) break;
    }
    return rain_buf_append_raw(b, (const uint8_t *)tmp, k);
}

RainRes_Unit_Int rain_buf_append_json_f32(Rain_ByteBuf *b, float x) {
    if (!__builtin_isfinite(x)) return (RainRes_Unit_Int){ .is_ok = false, .err = 1 };
    if (x == 0.0f) return rain_buf_append_raw(b, (const uint8_t *)"0", 1u);
    uint32_t sign = 0u; uint64_t mant = 0ull; int32_t exp2 = 0;
    unpack_f64_norm(f64_raw_bits((double)x), &sign, &mant, &exp2);
    Rain_BigDec bd;
    bigdec_from_u64_exp2(&bd, sign != 0u, mant, exp2);
    char tmp[64];
    uint32_t k = 0u;
    for (uint32_t p = 6u; p <= 9u; p++) {
        k = bigdec_emit_g(&bd, p, tmp);
        Rain_Slice sl = { .ptr = (const uint8_t *)tmp, .len = k };
        RainRes_f32_Int pf = rain_slice_parse_f32(sl);
        RainRes_Float64_Int pd = rain_slice_parse_float(sl);
        if (p == 9u || (pf.is_ok && pf.ok == x && pd.is_ok && (float)pd.ok == x)) break;
    }
    return rain_buf_append_raw(b, (const uint8_t *)tmp, k);
}

int rain_print_int(int64_t x) {
    uint8_t buf[RAIN_DECIMAL_MAX + 1u];
    Rain_Slice s = rain_decimal(buf, x);
    uint32_t off = (uint32_t)(s.ptr - buf);
    if (off > 0u) rain_mem_move(buf, s.ptr, s.len);
    buf[s.len] = '\n';
    rain_backend_print(buf, s.len + 1u);
    return 0;
}

int rain_print_u64(uint64_t x) {
    uint8_t buf[RAIN_DECIMAL_MAX + 1u];
    Rain_Slice s = rain_u64_decimal(buf, x);
    uint32_t off = (uint32_t)(s.ptr - buf);
    if (off > 0u) rain_mem_move(buf, s.ptr, s.len);
    buf[s.len] = '\n';
    rain_backend_print(buf, s.len + 1u);
    return 0;
}

int rain_print_float(double x) {
    char tmp[64];
    uint32_t k = fmt_f64_g(x, 17u, tmp);
    tmp[k] = '\n';
    rain_backend_print((const uint8_t *)tmp, k + 1u);
    return 0;
}

int rain_print_f32(float x) {
    char tmp[64];
    uint32_t k = fmt_f64_g(x == 0.0f ? 0.0 : (double)x, 9u, tmp);
    tmp[k] = '\n';
    rain_backend_print((const uint8_t *)tmp, k + 1u);
    return 0;
}

int rain_bytes_print(const Rain_Bytes *b) {
    uint32_t n = rain_bytes_raw_len(b);
    if (n > 0u) rain_backend_print(rain_bytes_ptr(b), n);
    uint8_t nl = '\n';
    rain_backend_print(&nl, 1u);
    return 0;
}

int rain_slice_print(Rain_Slice s) {
    if (s.len > 0u) rain_backend_print(s.ptr, s.len);
    uint8_t nl = '\n';
    rain_backend_print(&nl, 1u);
    return 0;
}
