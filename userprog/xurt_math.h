#ifndef XURT_MATH_H
#define XURT_MATH_H

#include <stdint.h>

/* Shared freestanding IEEE-754 double math routines for XuOS Tri-OS translators
 * (libxucocoa.elf for macOS Mach-O and libxuwin32.elf for Windows PE32+).
 */

static inline double xum_inf(void) {
    union { uint64_t u; double d; } x;
    x.u = 0x7FF0000000000000ULL;
    return x.d;
}
static inline double xum_nan(void) {
    union { uint64_t u; double d; } x;
    x.u = 0x7FF8000000000000ULL;
    return x.d;
}
static inline int xum_isnan(double v) { return v != v; }
static inline int xum_isinf(double v) {
    union { double d; uint64_t u; } x;
    x.d = v;
    return (x.u & 0x7FFFFFFFFFFFFFFFULL) == 0x7FF0000000000000ULL;
}
static inline int xum_isfinite(double v) {
    union { double d; uint64_t u; } x;
    x.d = v;
    return (x.u & 0x7FF0000000000000ULL) != 0x7FF0000000000000ULL;
}
static inline double xum_fabs(double x) {
    union { double d; uint64_t u; } v;
    v.d = x;
    v.u &= 0x7FFFFFFFFFFFFFFFULL;
    return v.d;
}
static inline double xum_copysign(double x, double y) {
    union { double d; uint64_t u; } a, b;
    a.d = x; b.d = y;
    a.u = (a.u & 0x7FFFFFFFFFFFFFFFULL) | (b.u & 0x8000000000000000ULL);
    return a.d;
}

static inline double xum_sqrt(double x) {
    if (x < 0.0) return xum_nan();
    if (x == 0.0 || !xum_isfinite(x)) return x;
    double r;
    __asm__ volatile("sqrtsd %1, %0" : "=x"(r) : "x"(x));
    return r;
}

static inline double xum_trunc(double x) {
    if (!xum_isfinite(x) || xum_fabs(x) >= 4503599627370496.0) return x;
    int64_t i = (int64_t)x;
    return (double)i;
}

static inline double xum_floor(double x) {
    if (!xum_isfinite(x) || xum_fabs(x) >= 4503599627370496.0) return x;
    double t = xum_trunc(x);
    return (t > x) ? (t - 1.0) : t;
}

static inline double xum_ceil(double x) {
    if (!xum_isfinite(x) || xum_fabs(x) >= 4503599627370496.0) return x;
    double t = xum_trunc(x);
    return (t < x) ? (t + 1.0) : t;
}

static inline double xum_round(double x) {
    if (!xum_isfinite(x)) return x;
    return (x >= 0.0) ? xum_floor(x + 0.5) : xum_ceil(x - 0.5);
}

static inline double xum_nearbyint(double x) {
    if (!xum_isfinite(x)) return x;
    double r = xum_floor(x + 0.5);
    double diff = r - x;
    if (diff == 0.5) {
        int64_t ir = (int64_t)r;
        if (ir & 1) r -= 1.0;
    }
    return r;
}

static inline double xum_fmax(double a, double b) {
    if (xum_isnan(a)) return b;
    if (xum_isnan(b)) return a;
    return (a >= b) ? a : b;
}

static inline double xum_fmin(double a, double b) {
    if (xum_isnan(a)) return b;
    if (xum_isnan(b)) return a;
    return (a <= b) ? a : b;
}

static inline double xum_fdim(double a, double b) {
    if (xum_isnan(a) || xum_isnan(b)) return xum_nan();
    return (a > b) ? (a - b) : 0.0;
}

static inline double xum_fma(double a, double b, double c) { return a * b + c; }

static inline double xum_ldexp(double x, int exp) {
    if (!xum_isfinite(x) || x == 0.0) return x;
    while (exp > 512) { x *= 1.3407807929942597e+154; exp -= 512; }
    while (exp < -512) { x *= 7.458340731200207e-155; exp += 512; }
    union { uint64_t u; double d; } scale;
    int e = exp + 1023;
    if (e <= 0) {
        scale.u = (e > -52) ? (1ULL << (e + 51)) : 0ULL;
        return x * scale.d;
    }
    if (e >= 2047) return xum_copysign(xum_inf(), x);
    scale.u = (uint64_t)e << 52;
    return x * scale.d;
}

static inline double xum_scalbn(double x, int n) { return xum_ldexp(x, n); }
static inline double xum_scalbln(double x, long n) {
    if (n > 20000) n = 20000;
    if (n < -20000) n = -20000;
    return xum_ldexp(x, (int)n);
}

static inline double xum_frexp(double x, int *exp_out) {
    if (!xum_isfinite(x) || x == 0.0) { if (exp_out) *exp_out = 0; return x; }
    union { double d; uint64_t u; } v;
    v.d = x;
    int e = (int)((v.u >> 52) & 0x7FFULL);
    if (e == 0) {
        v.d *= 18014398509481984.0; /* 2^54 */
        e = (int)((v.u >> 52) & 0x7FFULL) - 54;
    }
    if (exp_out) *exp_out = e - 1022;
    v.u = (v.u & 0x800FFFFFFFFFFFFFULL) | 0x3FE0000000000000ULL;
    return v.d;
}

static inline double xum_logb(double x) {
    if (x == 0.0) return -xum_inf();
    if (!xum_isfinite(x)) return xum_fabs(x);
    int e = 0;
    (void)xum_frexp(x, &e);
    return (double)(e - 1);
}

static inline double xum_modf(double x, double *iptr) {
    double t = xum_trunc(x);
    if (iptr) *iptr = t;
    if (!xum_isfinite(x)) return xum_isinf(x) ? xum_copysign(0.0, x) : x;
    return x - t;
}

static inline double xum_fmod(double x, double y) {
    if (!xum_isfinite(x) || y == 0.0 || xum_isnan(y)) return xum_nan();
    if (xum_isinf(y)) return x;
    double q = xum_trunc(x / y);
    return x - q * y;
}

static inline double xum_remainder(double x, double y) {
    if (!xum_isfinite(x) || y == 0.0 || xum_isnan(y)) return xum_nan();
    if (xum_isinf(y)) return x;
    double q = xum_nearbyint(x / y);
    return x - q * y;
}

static inline double xum_nextafter(double x, double y) {
    if (xum_isnan(x) || xum_isnan(y)) return x + y;
    if (x == y) return y;
    union { double d; uint64_t u; } v;
    v.d = x;
    if (x == 0.0) {
        v.u = 1ULL | ((y < 0.0) ? 0x8000000000000000ULL : 0ULL);
        return v.d;
    }
    if ((x > 0.0 && y > x) || (x < 0.0 && y < x)) v.u++;
    else v.u--;
    return v.d;
}

static const double XUM_LN2 = 0.693147180559945309417232121458176568;
static const double XUM_LN10 = 2.302585092994045684017991454684364208;
static const double XUM_PI = 3.141592653589793238462643383279502884;
static const double XUM_PI_2 = 1.570796326794896619231321691639751442;

static inline double xum_exp(double x) {
    if (xum_isnan(x)) return x;
    if (x > 709.782712893384) return xum_inf();
    if (x < -745.1332191019412) return 0.0;
    double kf = xum_floor(x / XUM_LN2 + 0.5);
    int k = (int)kf;
    double r = x - kf * XUM_LN2;
    double term = 1.0, sum = 1.0;
    for (int i = 1; i <= 18; i++) { term *= r / (double)i; sum += term; }
    return xum_ldexp(sum, k);
}

static inline double xum_expm1(double x) {
    if (xum_fabs(x) < 1e-4) {
        double x2 = x * x, x3 = x2 * x, x4 = x3 * x;
        return x + x2 * 0.5 + x3 * (1.0 / 6.0) + x4 * (1.0 / 24.0) + x4 * x * (1.0 / 120.0);
    }
    return xum_exp(x) - 1.0;
}

static inline double xum_exp2(double x) { return xum_exp(x * XUM_LN2); }
static inline double xum_exp10(double x) { return xum_exp(x * XUM_LN10); }

static inline double xum_log(double x) {
    if (xum_isnan(x) || x < 0.0) return xum_nan();
    if (x == 0.0) return -xum_inf();
    if (xum_isinf(x)) return xum_inf();
    int e = 0;
    double m = xum_frexp(x, &e);
    if (m < 0.7071067811865475) { m *= 2.0; e -= 1; }
    double t = (m - 1.0) / (m + 1.0);
    double t2 = t * t;
    double p = t, sum = t;
    for (int i = 3; i <= 25; i += 2) { p *= t2; sum += p / (double)i; }
    return 2.0 * sum + (double)e * XUM_LN2;
}

static inline double xum_log1p(double x) {
    if (x < -1.0) return xum_nan();
    if (x == -1.0) return -xum_inf();
    if (xum_fabs(x) < 1e-4) {
        double x2 = x * x, x3 = x2 * x, x4 = x3 * x;
        return x - x2 * 0.5 + x3 * (1.0 / 3.0) - x4 * 0.25 + x4 * x * 0.2;
    }
    return xum_log(1.0 + x);
}

static inline double xum_log2(double x) { return xum_log(x) / XUM_LN2; }
static inline double xum_log10(double x) { return xum_log(x) / XUM_LN10; }

static inline double xum_pow(double x, double y) {
    if (y == 0.0) return 1.0;
    if (x == 1.0) return 1.0;
    if (xum_isnan(x) || xum_isnan(y)) return xum_nan();
    if (x == 0.0) return (y > 0.0) ? 0.0 : xum_inf();
    double yi = xum_trunc(y);
    int y_is_int = (y == yi && xum_fabs(yi) <= 1073741824.0);
    if (y_is_int) {
        int64_t n = (int64_t)yi;
        int neg = 0;
        if (n < 0) { neg = 1; n = -n; }
        double r = 1.0, b = x;
        while (n > 0) {
            if (n & 1) r *= b;
            n >>= 1;
            if (n > 0) b *= b;
        }
        return neg ? (1.0 / r) : r;
    }
    if (x < 0.0) return xum_nan();
    return xum_exp(y * xum_log(x));
}

static inline double xum_cbrt(double x) {
    if (x == 0.0 || !xum_isfinite(x)) return x;
    double ax = xum_fabs(x);
    double r = xum_exp(xum_log(ax) / 3.0);
    r = (2.0 * r + ax / (r * r)) / 3.0;
    r = (2.0 * r + ax / (r * r)) / 3.0;
    return xum_copysign(r, x);
}

static inline double xum_hypot(double x, double y) {
    x = xum_fabs(x); y = xum_fabs(y);
    if (xum_isinf(x) || xum_isinf(y)) return xum_inf();
    if (x < y) { double t = x; x = y; y = t; }
    if (x == 0.0) return 0.0;
    double r = y / x;
    return x * xum_sqrt(1.0 + r * r);
}

static inline double xum_reduce_trig(double x, int *quad) {
    double qf = xum_floor(x / XUM_PI_2 + 0.5);
    *quad = (int)(((int64_t)qf) & 3);
    return x - qf * XUM_PI_2;
}

static inline double xum_sin_poly(double r) {
    double r2 = r * r, t = r, s = r;
    for (int i = 1; i <= 9; i++) {
        t *= -r2 / (double)((2 * i) * (2 * i + 1));
        s += t;
    }
    return s;
}

static inline double xum_cos_poly(double r) {
    double r2 = r * r, t = 1.0, s = 1.0;
    for (int i = 1; i <= 9; i++) {
        t *= -r2 / (double)((2 * i - 1) * (2 * i));
        s += t;
    }
    return s;
}

static inline double xum_sin(double x) {
    if (!xum_isfinite(x)) return xum_nan();
    int q = 0;
    double r = xum_reduce_trig(x, &q);
    switch (q) {
        case 0: return xum_sin_poly(r);
        case 1: return xum_cos_poly(r);
        case 2: return -xum_sin_poly(r);
        default: return -xum_cos_poly(r);
    }
}

static inline double xum_cos(double x) {
    if (!xum_isfinite(x)) return xum_nan();
    int q = 0;
    double r = xum_reduce_trig(x, &q);
    switch (q) {
        case 0: return xum_cos_poly(r);
        case 1: return -xum_sin_poly(r);
        case 2: return -xum_cos_poly(r);
        default: return xum_sin_poly(r);
    }
}

static inline double xum_tan(double x) {
    double c = xum_cos(x);
    return (c == 0.0) ? xum_inf() : (xum_sin(x) / c);
}

static inline double xum_atan(double x) {
    if (xum_isnan(x)) return x;
    int neg = 0, inv = 0;
    if (x < 0.0) { neg = 1; x = -x; }
    if (x > 1.0) { inv = 1; x = 1.0 / x; }
    double r = x;
    int shifts = 0;
    while (r > 0.2679491924311227) { /* tan(pi/12) */
        r = (r * 1.7320508075688772 - 1.0) / (1.7320508075688772 + r);
        shifts++;
    }
    double r2 = r * r, p = r, s = r;
    for (int i = 3; i <= 19; i += 2) { p = -p * r2; s += p / (double)i; }
    s += (double)shifts * (XUM_PI / 6.0);
    if (inv) s = XUM_PI_2 - s;
    return neg ? -s : s;
}

static inline double xum_atan2(double y, double x) {
    if (xum_isnan(x) || xum_isnan(y)) return xum_nan();
    if (x > 0.0) return xum_atan(y / x);
    if (x < 0.0) return (y >= 0.0) ? (xum_atan(y / x) + XUM_PI) : (xum_atan(y / x) - XUM_PI);
    if (y > 0.0) return XUM_PI_2;
    if (y < 0.0) return -XUM_PI_2;
    return 0.0;
}

static inline double xum_asin(double x) {
    if (x < -1.0 || x > 1.0 || xum_isnan(x)) return xum_nan();
    return xum_atan2(x, xum_sqrt(1.0 - x * x));
}

static inline double xum_acos(double x) {
    if (x < -1.0 || x > 1.0 || xum_isnan(x)) return xum_nan();
    return xum_atan2(xum_sqrt(1.0 - x * x), x);
}

static inline double xum_sinh(double x) {
    if (xum_fabs(x) < 1e-4) return x + x * x * x / 6.0;
    double e = xum_exp(x);
    return 0.5 * (e - 1.0 / e);
}

static inline double xum_cosh(double x) {
    double e = xum_exp(xum_fabs(x));
    return 0.5 * (e + 1.0 / e);
}

static inline double xum_tanh(double x) {
    if (x > 20.0) return 1.0;
    if (x < -20.0) return -1.0;
    double e2 = xum_exp(2.0 * x);
    return (e2 - 1.0) / (e2 + 1.0);
}

static inline double xum_asinh(double x) {
    double ax = xum_fabs(x);
    if (ax < 1e-4) return x;
    return xum_copysign(xum_log(ax + xum_sqrt(ax * ax + 1.0)), x);
}

static inline double xum_acosh(double x) {
    if (x < 1.0) return xum_nan();
    return xum_log(x + xum_sqrt(x * x - 1.0));
}

static inline double xum_atanh(double x) {
    if (x < -1.0 || x > 1.0) return xum_nan();
    if (x == 1.0) return xum_inf();
    if (x == -1.0) return -xum_inf();
    return 0.5 * xum_log((1.0 + x) / (1.0 - x));
}

static inline double xum_erf(double x) {
    if (xum_isnan(x)) return x;
    double sgn = (x < 0.0) ? -1.0 : 1.0;
    double ax = xum_fabs(x);
    double t = 1.0 / (1.0 + 0.3275911 * ax);
    double y = 1.0 - (((((1.061405429 * t - 1.453152027) * t) + 1.421413741) * t - 0.284496736) * t + 0.254829592) * t * xum_exp(-ax * ax);
    return sgn * y;
}

static inline double xum_erfc(double x) { return 1.0 - xum_erf(x); }

static inline double xum_lgamma_r(double x, int *signp) {
    static const double c[8] = {
        676.5203681218851, -1259.1392167224028, 771.32342877765313, -176.61502916214059,
        12.507343278686905, -0.13857109526572012, 9.9843695780195716e-6, 1.5056327351493116e-7
    };
    if (signp) *signp = 1;
    if (xum_isnan(x)) return x;
    if (x <= 0.0 && x == xum_floor(x)) return xum_inf();
    if (x < 0.5) {
        double sp = xum_sin(XUM_PI * x);
        if (signp) *signp = (sp < 0.0) ? -1 : 1;
        return xum_log(XUM_PI / xum_fabs(sp)) - xum_lgamma_r(1.0 - x, NULL);
    }
    double z = x - 1.0;
    double a = 0.99999999999980993;
    for (int i = 0; i < 8; i++) a += c[i] / (z + (double)(i + 1));
    double t = z + 7.5;
    return 0.5 * xum_log(2.0 * XUM_PI) + (z + 0.5) * xum_log(t) - t + xum_log(a);
}

static inline double xum_lgamma(double x) { return xum_lgamma_r(x, NULL); }
static inline double xum_tgamma(double x) {
    int s = 1;
    double lg = xum_lgamma_r(x, &s);
    return (double)s * xum_exp(lg);
}

static inline double xum_j0(double x) {
    double ax = xum_fabs(x);
    if (ax < 8.0) {
        double x2 = ax * ax * 0.25, t = 1.0, s = 1.0;
        for (int k = 1; k <= 24; k++) { t *= -x2 / (double)(k * k); s += t; }
        return s;
    }
    return xum_sqrt(2.0 / (XUM_PI * ax)) * xum_cos(ax - XUM_PI * 0.25);
}

static inline double xum_j1(double x) {
    double ax = xum_fabs(x);
    double r;
    if (ax < 8.0) {
        double x2 = ax * ax * 0.25, t = ax * 0.5, s = t;
        for (int k = 1; k <= 24; k++) { t *= -x2 / (double)(k * (k + 1)); s += t; }
        r = s;
    } else {
        r = xum_sqrt(2.0 / (XUM_PI * ax)) * xum_cos(ax - 3.0 * XUM_PI * 0.25);
    }
    return (x < 0.0) ? -r : r;
}

static inline double xum_jn(int n, double x) {
    if (n < 0) return ((n & 1) ? -1.0 : 1.0) * xum_jn(-n, x);
    if (n == 0) return xum_j0(x);
    if (n == 1) return xum_j1(x);
    double j0 = xum_j0(x), j1 = xum_j1(x);
    if (x == 0.0) return 0.0;
    for (int k = 1; k < n; k++) {
        double j2 = (2.0 * (double)k / x) * j1 - j0;
        j0 = j1; j1 = j2;
    }
    return j1;
}

static inline double xum_y0(double x) {
    if (x <= 0.0) return (x == 0.0) ? -xum_inf() : xum_nan();
    if (x >= 8.0) return xum_sqrt(2.0 / (XUM_PI * x)) * xum_sin(x - XUM_PI * 0.25);
    return (2.0 / XUM_PI) * (xum_log(x * 0.5) + 0.5772156649015329) * xum_j0(x);
}

static inline double xum_y1(double x) {
    if (x <= 0.0) return (x == 0.0) ? -xum_inf() : xum_nan();
    if (x >= 8.0) return xum_sqrt(2.0 / (XUM_PI * x)) * xum_sin(x - 3.0 * XUM_PI * 0.25);
    return (2.0 / XUM_PI) * (xum_log(x * 0.5) + 0.5772156649015329) * xum_j1(x) - 2.0 / (XUM_PI * x);
}

static inline double xum_yn(int n, double x) {
    if (n < 0) return ((n & 1) ? -1.0 : 1.0) * xum_yn(-n, x);
    if (n == 0) return xum_y0(x);
    if (n == 1) return xum_y1(x);
    if (x <= 0.0) return (x == 0.0) ? -xum_inf() : xum_nan();
    double y0 = xum_y0(x), y1 = xum_y1(x);
    for (int k = 1; k < n; k++) {
        double y2 = (2.0 * (double)k / x) * y1 - y0;
        y0 = y1; y1 = y2;
    }
    return y1;
}

#endif
