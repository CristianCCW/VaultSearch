#include "simd.hpp"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>

#if defined(__x86_64__) || defined(_M_X64)
#define VS_X64 1
#include <immintrin.h>
#ifdef _MSC_VER
#include <intrin.h>
#define VS_AVX2
#define VS_AVX2_ONLY
#define VS_AVXVNNI
#define VS_AVX512
#else
#include <cpuid.h>
#define VS_AVX2 __attribute__((target("avx2,fma")))
#define VS_AVX2_ONLY __attribute__((target("avx2")))
#define VS_AVXVNNI __attribute__((target("avx2,fma,avxvnni")))
#define VS_AVX512 __attribute__((target("avx512f,avx512bw,avx512vnni,avx2,fma")))
#endif
#elif defined(VS_NEON) || (defined(__aarch64__) && defined(__ARM_NEON))
#ifndef VS_NEON
#define VS_NEON 1
#endif
#include <arm_neon.h>
#elif defined(__wasm_simd128__)
#define VS_WASM 1
#include <wasm_simd128.h>
#endif
#if defined(VS_NEON) || defined(VS_WASM)
#define VS_128 1
#endif

namespace vs::simd {
namespace {

std::atomic<int> gLimit{static_cast<int>(Level::Avx512)};

// Runs `kernel(rows, first)` over m rows, at most `Most` at a time. The last two groups share
// what is left, because a group of one or two rows leaves the multipliers mostly idle.
template <size_t Most, class F>
void byRows(size_t m, const F& kernel) {
    for (size_t r = 0; r < m;) {
        const size_t left = m - r;
        const size_t now = left <= Most ? left : left < 2 * Most ? (left + 1) / 2 : Most;
        kernel(now, r);
        r += now;
    }
}

using AddRows = void (*)(const uint8_t*, size_t, const int8_t*, size_t, int32_t*);

int32_t fourCodes(const uint8_t* p) {
    int32_t v;
    std::memcpy(&v, p, sizeof v);
    return v;
}

#ifdef VS_X64
void cpuid(int leaf, int subleaf, unsigned (&r)[4]) {
#ifdef _MSC_VER
    int t[4];
    __cpuidex(t, leaf, subleaf);
    for (int i = 0; i < 4; ++i) r[i] = static_cast<unsigned>(t[i]);
#else
    __cpuid_count(leaf, subleaf, r[0], r[1], r[2], r[3]);
#endif
}

// The registers that the operating system preserves.
uint64_t savedRegisters() {
#ifdef _MSC_VER
    return _xgetbv(0);
#else
    unsigned lo, hi;
    __asm__("xgetbv" : "=a"(lo), "=d"(hi) : "c"(0));
    return (static_cast<uint64_t>(hi) << 32) | lo;
#endif
}
#endif

// The best level up to `most`. The levels are not a strict ladder: some CPUs have AVX-512
// VNNI without its 256-bit variant.
Level detect(Level most) {
#ifdef VS_X64
    unsigned r[4];
    cpuid(0, 0, r);
    if (most < Level::Avx2 || r[0] < 7) return Level::Scalar;
    cpuid(1, 0, r);
    const bool fma = r[2] & (1u << 12), osxsave = r[2] & (1u << 27);
    if (!fma || !osxsave) return Level::Scalar;
    const uint64_t saved = savedRegisters();
    cpuid(7, 0, r);
    const unsigned ebx = r[1], ecx = r[2], moreLeaves = r[0];
    if (!(ebx & (1u << 5)) || (saved & 0x06) != 0x06) return Level::Scalar;
    const bool avx512 = (ebx & (1u << 16)) && (ebx & (1u << 30)) && (ecx & (1u << 11));  // F, BW, VNNI
    if (most >= Level::Avx512 && avx512 && (saved & 0xE6) == 0xE6) return Level::Avx512;
    if (most >= Level::AvxVnni && moreLeaves >= 1) {
        cpuid(7, 1, r);
        if (r[0] & (1u << 4)) return Level::AvxVnni;
    }
    return Level::Avx2;
#elif defined(VS_128)
    return most < Level::Avx2 ? Level::Scalar : Level::Avx2;  // stands for the 128-bit instructions here
#else
    (void)most;
    return Level::Scalar;
#endif
}

#ifdef VS_X64

VS_AVX2 float dotAvx2(const float* a, const float* b, size_t n) {
    __m256 s0 = _mm256_setzero_ps(), s1 = s0, s2 = s0, s3 = s0;
    size_t i = 0;
    for (; i + 32 <= n; i += 32) {
        s0 = _mm256_fmadd_ps(_mm256_loadu_ps(a + i), _mm256_loadu_ps(b + i), s0);
        s1 = _mm256_fmadd_ps(_mm256_loadu_ps(a + i + 8), _mm256_loadu_ps(b + i + 8), s1);
        s2 = _mm256_fmadd_ps(_mm256_loadu_ps(a + i + 16), _mm256_loadu_ps(b + i + 16), s2);
        s3 = _mm256_fmadd_ps(_mm256_loadu_ps(a + i + 24), _mm256_loadu_ps(b + i + 24), s3);
    }
    s0 = _mm256_add_ps(_mm256_add_ps(s0, s1), _mm256_add_ps(s2, s3));
    __m128 q = _mm_add_ps(_mm256_castps256_ps128(s0), _mm256_extractf128_ps(s0, 1));
    q = _mm_add_ps(q, _mm_movehl_ps(q, q));
    q = _mm_add_ss(q, _mm_shuffle_ps(q, q, 1));
    float r = _mm_cvtss_f32(q);
    for (; i < n; ++i) r += a[i] * b[i];
    return r;
}

VS_AVX2 int32_t dotI8Avx2(const int8_t* a, const int16_t* b, size_t n) {
    __m256i s0 = _mm256_setzero_si256(), s1 = s0;
    size_t i = 0;
    auto product = [&](size_t at) VS_AVX2 {
        __m256i x = _mm256_cvtepi8_epi16(_mm_loadu_si128(reinterpret_cast<const __m128i*>(a + at)));
        return _mm256_madd_epi16(x, _mm256_loadu_si256(reinterpret_cast<const __m256i*>(b + at)));
    };
    for (; i + 32 <= n; i += 32) {
        s0 = _mm256_add_epi32(s0, product(i));
        s1 = _mm256_add_epi32(s1, product(i + 16));
    }
    s0 = _mm256_add_epi32(s0, s1);
    __m128i q = _mm_add_epi32(_mm256_castsi256_si128(s0), _mm256_extracti128_si256(s0, 1));
    q = _mm_add_epi32(q, _mm_shuffle_epi32(q, 0x4E));
    q = _mm_add_epi32(q, _mm_shuffle_epi32(q, 0xB1));
    int32_t r = _mm_cvtsi128_si32(q);
    for (; i < n; ++i) r += a[i] * b[i];
    return r;
}

// Cephes-style exp, relative error about 1e-7 on the clamped range.
VS_AVX2 __m256 exp8(__m256 x) {
    x = _mm256_min_ps(_mm256_max_ps(x, _mm256_set1_ps(-87.0f)), _mm256_set1_ps(88.0f));
    __m256 n = _mm256_round_ps(_mm256_mul_ps(x, _mm256_set1_ps(1.44269504088896341f)),
                               _MM_FROUND_TO_NEAREST_INT | _MM_FROUND_NO_EXC);
    x = _mm256_fnmadd_ps(n, _mm256_set1_ps(0.693359375f), x);
    x = _mm256_fnmadd_ps(n, _mm256_set1_ps(-2.12194440e-4f), x);
    __m256 p = _mm256_set1_ps(1.9875691500e-4f);
    p = _mm256_fmadd_ps(p, x, _mm256_set1_ps(1.3981999507e-3f));
    p = _mm256_fmadd_ps(p, x, _mm256_set1_ps(8.3334519073e-3f));
    p = _mm256_fmadd_ps(p, x, _mm256_set1_ps(4.1665795894e-2f));
    p = _mm256_fmadd_ps(p, x, _mm256_set1_ps(1.6666665459e-1f));
    p = _mm256_fmadd_ps(p, x, _mm256_set1_ps(5.0000001201e-1f));
    __m256 x2 = _mm256_mul_ps(x, x);
    p = _mm256_add_ps(_mm256_fmadd_ps(p, x2, x), _mm256_set1_ps(1.0f));
    __m256i e = _mm256_slli_epi32(_mm256_add_epi32(_mm256_cvtps_epi32(n), _mm256_set1_epi32(127)), 23);
    return _mm256_mul_ps(p, _mm256_castsi256_ps(e));
}

// erf by Abramowitz & Stegun 7.1.26 (absolute error below 1.5e-7).
VS_AVX2 void geluAvx2(float* v, size_t n) {
    const __m256 sign = _mm256_set1_ps(-0.0f), one = _mm256_set1_ps(1.0f), half = _mm256_set1_ps(0.5f);
    for (size_t i = 0; i + 8 <= n; i += 8) {
        __m256 x = _mm256_loadu_ps(v + i);
        __m256 z = _mm256_mul_ps(x, _mm256_set1_ps(0.70710678118654752f));
        __m256 a = _mm256_andnot_ps(sign, z);
        __m256 t = _mm256_div_ps(one, _mm256_fmadd_ps(a, _mm256_set1_ps(0.3275911f), one));
        __m256 p = _mm256_set1_ps(1.061405429f);
        p = _mm256_fmadd_ps(p, t, _mm256_set1_ps(-1.453152027f));
        p = _mm256_fmadd_ps(p, t, _mm256_set1_ps(1.421413741f));
        p = _mm256_fmadd_ps(p, t, _mm256_set1_ps(-0.284496736f));
        p = _mm256_fmadd_ps(p, t, _mm256_set1_ps(0.254829592f));
        p = _mm256_mul_ps(_mm256_mul_ps(p, t), exp8(_mm256_xor_ps(sign, _mm256_mul_ps(a, a))));
        __m256 erf = _mm256_or_ps(_mm256_sub_ps(one, p), _mm256_and_ps(sign, z));
        _mm256_storeu_ps(v + i, _mm256_mul_ps(_mm256_mul_ps(x, half), _mm256_add_ps(one, erf)));
    }
}

VS_AVX2 void softmaxAvx2(float* x, size_t n) {
    float mx = x[0];
    for (size_t i = 1; i < n; ++i) mx = std::max(mx, x[i]);
    const __m256 m = _mm256_set1_ps(mx);
    float sum = 0;
    size_t i = 0;
    alignas(32) float t[8];
    __m256 s = _mm256_setzero_ps();
    for (; i + 8 <= n; i += 8) {
        __m256 e = exp8(_mm256_sub_ps(_mm256_loadu_ps(x + i), m));
        _mm256_storeu_ps(x + i, e);
        s = _mm256_add_ps(s, e);
    }
    _mm256_storeu_ps(t, s);
    for (float f : t) sum += f;
    for (; i < n; ++i) sum += x[i] = std::exp(x[i] - mx);
    for (i = 0; i < n; ++i) x[i] /= sum;
}

// Multiplies R rows of X by one 16-column panel.
template <int R>
VS_AVX2 void kernelAvx2(const float* x, size_t xs, const float* panel, size_t k, float* out, size_t os, size_t cols) {
    __m256 lo[R], hi[R];
    for (int r = 0; r < R; ++r) lo[r] = hi[r] = _mm256_setzero_ps();
    for (size_t p = 0; p < k; ++p) {
        __m256 b0 = _mm256_loadu_ps(panel + p * kPanel), b1 = _mm256_loadu_ps(panel + p * kPanel + 8);
        for (int r = 0; r < R; ++r) {
            __m256 a = _mm256_broadcast_ss(x + static_cast<size_t>(r) * xs + p);
            lo[r] = _mm256_fmadd_ps(a, b0, lo[r]);
            hi[r] = _mm256_fmadd_ps(a, b1, hi[r]);
        }
    }
    for (int r = 0; r < R; ++r) {
        float* o = out + static_cast<size_t>(r) * os;
        if (cols == kPanel) {
            _mm256_storeu_ps(o, lo[r]);
            _mm256_storeu_ps(o + 8, hi[r]);
        } else {
            float t[kPanel];
            _mm256_storeu_ps(t, lo[r]);
            _mm256_storeu_ps(t + 8, hi[r]);
            std::memcpy(o, t, cols * sizeof(float));
        }
    }
}

template <int R>
VS_AVX512 void kernelAvx512(const float* x, size_t xs, const float* panel, size_t k, float* out, size_t os, size_t cols) {
    __m512 acc[R];
    for (int r = 0; r < R; ++r) acc[r] = _mm512_setzero_ps();
    for (size_t p = 0; p < k; ++p) {
        const __m512 b = _mm512_loadu_ps(panel + p * kPanel);
        for (int r = 0; r < R; ++r)
            acc[r] = _mm512_fmadd_ps(_mm512_set1_ps(x[static_cast<size_t>(r) * xs + p]), b, acc[r]);
    }
    const auto mask = static_cast<__mmask16>((1u << cols) - 1);
    for (int r = 0; r < R; ++r) _mm512_mask_storeu_ps(out + static_cast<size_t>(r) * os, mask, acc[r]);
}

// Integer kernels. Each adds R rows of 7-bit codes, taken four at a time, times `groups`
// groups of a panel to R rows of 16 sums. All of them compute exactly the same integers.
template <int R>
VS_AVX2 void addAvx2(const uint8_t* x, size_t xs, const int8_t* panel, size_t groups, int32_t* sums) {
    __m256i lo[R], hi[R];
    const __m256i ones = _mm256_set1_epi16(1);
    for (int r = 0; r < R; ++r) {
        lo[r] = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(sums + r * 16));
        hi[r] = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(sums + r * 16 + 8));
    }
    for (size_t p = 0; p < groups; ++p) {
        const auto* w = reinterpret_cast<const __m256i*>(panel + p * 64);
        for (int r = 0; r < R; ++r) {
            const __m256i a = _mm256_set1_epi32(fourCodes(x + static_cast<size_t>(r) * xs + p * 4));
            // A pair is at most 2 * 127 * 127, which fits 16 bits. That is why codes have 7 bits.
            lo[r] = _mm256_add_epi32(lo[r], _mm256_madd_epi16(_mm256_maddubs_epi16(a, _mm256_loadu_si256(w)), ones));
            hi[r] = _mm256_add_epi32(hi[r], _mm256_madd_epi16(_mm256_maddubs_epi16(a, _mm256_loadu_si256(w + 1)), ones));
        }
    }
    for (int r = 0; r < R; ++r) {
        _mm256_storeu_si256(reinterpret_cast<__m256i*>(sums + r * 16), lo[r]);
        _mm256_storeu_si256(reinterpret_cast<__m256i*>(sums + r * 16 + 8), hi[r]);
    }
}

template <int R>
VS_AVXVNNI void addAvxVnni(const uint8_t* x, size_t xs, const int8_t* panel, size_t groups, int32_t* sums) {
    __m256i lo[R], hi[R];
    for (int r = 0; r < R; ++r) {
        lo[r] = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(sums + r * 16));
        hi[r] = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(sums + r * 16 + 8));
    }
    for (size_t p = 0; p < groups; ++p) {
        const auto* w = reinterpret_cast<const __m256i*>(panel + p * 64);
        for (int r = 0; r < R; ++r) {
            const __m256i a = _mm256_set1_epi32(fourCodes(x + static_cast<size_t>(r) * xs + p * 4));
            lo[r] = _mm256_dpbusd_avx_epi32(lo[r], a, _mm256_loadu_si256(w));
            hi[r] = _mm256_dpbusd_avx_epi32(hi[r], a, _mm256_loadu_si256(w + 1));
        }
    }
    for (int r = 0; r < R; ++r) {
        _mm256_storeu_si256(reinterpret_cast<__m256i*>(sums + r * 16), lo[r]);
        _mm256_storeu_si256(reinterpret_cast<__m256i*>(sums + r * 16 + 8), hi[r]);
    }
}

template <int R>
VS_AVX512 void addAvx512(const uint8_t* x, size_t xs, const int8_t* panel, size_t groups, int32_t* sums) {
    __m512i s[R];
    for (int r = 0; r < R; ++r) s[r] = _mm512_loadu_si512(sums + r * 16);
    const auto step = [&](size_t p) VS_AVX512 {
        const __m512i w = _mm512_loadu_si512(panel + p * 64);
        for (int r = 0; r < R; ++r)
            s[r] = _mm512_dpbusd_epi32(s[r], _mm512_set1_epi32(fourCodes(x + static_cast<size_t>(r) * xs + p * 4)), w);
    };
    // Four steps per round, because GCC copies all the sums twice in every round.
    size_t p = 0;
    for (; p + 4 <= groups; p += 4) step(p), step(p + 1), step(p + 2), step(p + 3);
    for (; p < groups; ++p) step(p);
    for (int r = 0; r < R; ++r) _mm512_storeu_si512(sums + r * 16, s[r]);
}

constexpr AddRows kAddAvx2[] = {addAvx2<1>, addAvx2<2>, addAvx2<3>, addAvx2<4>, addAvx2<5>, addAvx2<6>};
constexpr AddRows kAddAvxVnni[] = {addAvxVnni<1>, addAvxVnni<2>, addAvxVnni<3>, addAvxVnni<4>, addAvxVnni<5>, addAvxVnni<6>};
constexpr AddRows kAddAvx512[] = {addAvx512<1>, addAvx512<2>, addAvx512<3>, addAvx512<4>,  addAvx512<5>,  addAvx512<6>,
                                  addAvx512<7>, addAvx512<8>, addAvx512<9>, addAvx512<10>, addAvx512<11>, addAvx512<12>};

// The same functions as exp8, geluAvx2 and softmaxAvx2, twice as wide.
VS_AVX512 __m512 exp16(__m512 x) {
    x = _mm512_min_ps(_mm512_max_ps(x, _mm512_set1_ps(-87.0f)), _mm512_set1_ps(88.0f));
    const __m512 n = _mm512_roundscale_ps(_mm512_mul_ps(x, _mm512_set1_ps(1.44269504088896341f)),
                                          _MM_FROUND_TO_NEAREST_INT | _MM_FROUND_NO_EXC);
    x = _mm512_fnmadd_ps(n, _mm512_set1_ps(0.693359375f), x);
    x = _mm512_fnmadd_ps(n, _mm512_set1_ps(-2.12194440e-4f), x);
    __m512 p = _mm512_set1_ps(1.9875691500e-4f);
    p = _mm512_fmadd_ps(p, x, _mm512_set1_ps(1.3981999507e-3f));
    p = _mm512_fmadd_ps(p, x, _mm512_set1_ps(8.3334519073e-3f));
    p = _mm512_fmadd_ps(p, x, _mm512_set1_ps(4.1665795894e-2f));
    p = _mm512_fmadd_ps(p, x, _mm512_set1_ps(1.6666665459e-1f));
    p = _mm512_fmadd_ps(p, x, _mm512_set1_ps(5.0000001201e-1f));
    p = _mm512_add_ps(_mm512_fmadd_ps(p, _mm512_mul_ps(x, x), x), _mm512_set1_ps(1.0f));
    const __m512i e = _mm512_slli_epi32(_mm512_add_epi32(_mm512_cvtps_epi32(n), _mm512_set1_epi32(127)), 23);
    return _mm512_mul_ps(p, _mm512_castsi512_ps(e));
}

VS_AVX512 size_t geluAvx512(float* v, size_t n) {
    const __m512 one = _mm512_set1_ps(1.0f), half = _mm512_set1_ps(0.5f);
    size_t i = 0;
    for (; i + 16 <= n; i += 16) {
        const __m512 x = _mm512_loadu_ps(v + i);
        const __m512 a = _mm512_abs_ps(_mm512_mul_ps(x, _mm512_set1_ps(0.70710678118654752f)));
        const __m512 t = _mm512_div_ps(one, _mm512_fmadd_ps(a, _mm512_set1_ps(0.3275911f), one));
        __m512 p = _mm512_set1_ps(1.061405429f);
        p = _mm512_fmadd_ps(p, t, _mm512_set1_ps(-1.453152027f));
        p = _mm512_fmadd_ps(p, t, _mm512_set1_ps(1.421413741f));
        p = _mm512_fmadd_ps(p, t, _mm512_set1_ps(-0.284496736f));
        p = _mm512_fmadd_ps(p, t, _mm512_set1_ps(0.254829592f));
        p = _mm512_mul_ps(_mm512_mul_ps(p, t), exp16(_mm512_fnmadd_ps(a, a, _mm512_setzero_ps())));
        const __m512 magnitude = _mm512_sub_ps(one, p);
        const __mmask16 negative = _mm512_cmp_ps_mask(x, _mm512_setzero_ps(), _CMP_LT_OQ);
        const __m512 erf = _mm512_mask_sub_ps(magnitude, negative, _mm512_setzero_ps(), magnitude);
        _mm512_storeu_ps(v + i, _mm512_mul_ps(_mm512_mul_ps(x, half), _mm512_add_ps(one, erf)));
    }
    return i;
}

VS_AVX512 void softmaxAvx512(float* x, size_t n) {
    const size_t whole = n / 16 * 16;
    const auto rest = static_cast<__mmask16>((1u << (n - whole)) - 1);
    __m512 m = _mm512_set1_ps(x[0]), s = _mm512_setzero_ps();
    for (size_t i = 0; i < whole; i += 16) m = _mm512_max_ps(m, _mm512_loadu_ps(x + i));
    m = _mm512_mask_max_ps(m, rest, m, _mm512_maskz_loadu_ps(rest, x + whole));
    m = _mm512_set1_ps(_mm512_reduce_max_ps(m));
    for (size_t i = 0; i < whole; i += 16) {
        const __m512 e = exp16(_mm512_sub_ps(_mm512_loadu_ps(x + i), m));
        _mm512_storeu_ps(x + i, e);
        s = _mm512_add_ps(s, e);
    }
    if (rest) {
        const __m512 e = _mm512_maskz_mov_ps(rest, exp16(_mm512_sub_ps(_mm512_maskz_loadu_ps(rest, x + whole), m)));
        _mm512_mask_storeu_ps(x + whole, rest, e);
        s = _mm512_add_ps(s, e);
    }
    s = _mm512_set1_ps(1.0f / _mm512_reduce_add_ps(s));
    for (size_t i = 0; i < whole; i += 16) _mm512_storeu_ps(x + i, _mm512_mul_ps(_mm512_loadu_ps(x + i), s));
    _mm512_mask_storeu_ps(x + whole, rest, _mm512_mul_ps(_mm512_maskz_loadu_ps(rest, x + whole), s));
}

VS_AVX2 float sum8(__m256 v) {
    __m128 q = _mm_add_ps(_mm256_castps256_ps128(v), _mm256_extractf128_ps(v, 1));
    q = _mm_add_ps(q, _mm_movehl_ps(q, q));
    return _mm_cvtss_f32(_mm_add_ss(q, _mm_shuffle_ps(q, q, 1)));
}

// n is a multiple of 8.
VS_AVX2 void layerNormAvx2(float* x, const float* scale, const float* shift, size_t n) {
    __m256 s = _mm256_setzero_ps();
    for (size_t i = 0; i < n; i += 8) s = _mm256_add_ps(s, _mm256_loadu_ps(x + i));
    const __m256 mean = _mm256_set1_ps(sum8(s) / static_cast<float>(n));
    s = _mm256_setzero_ps();
    for (size_t i = 0; i < n; i += 8) {
        const __m256 d = _mm256_sub_ps(_mm256_loadu_ps(x + i), mean);
        s = _mm256_fmadd_ps(d, d, s);
    }
    const __m256 inv = _mm256_set1_ps(1.0f / std::sqrt(sum8(s) / static_cast<float>(n) + 1e-12f));
    for (size_t i = 0; i < n; i += 8) {
        const __m256 d = _mm256_mul_ps(_mm256_sub_ps(_mm256_loadu_ps(x + i), mean), inv);
        _mm256_storeu_ps(x + i, _mm256_fmadd_ps(d, _mm256_loadu_ps(scale + i), _mm256_loadu_ps(shift + i)));
    }
}

// One row of 16 sums: (sums - zero * total) * (step * scale) + bias, rounded as the portable code
// rounds. The FMA instructions are left out, because compilers would fuse the last two steps.
VS_AVX2_ONLY void toFloatsAvx2(const int32_t* sums, int32_t zero, const int32_t* total, float step, const float* scale,
                          const float* bias, float* out) {
    const __m256i z = _mm256_set1_epi32(zero);
    const __m256 st = _mm256_set1_ps(step);
    for (size_t i = 0; i < kPanel; i += 8) {
        const __m256i t = _mm256_mullo_epi32(z, _mm256_loadu_si256(reinterpret_cast<const __m256i*>(total + i)));
        const __m256i v = _mm256_sub_epi32(_mm256_loadu_si256(reinterpret_cast<const __m256i*>(sums + i)), t);
        const __m256 f = _mm256_mul_ps(_mm256_cvtepi32_ps(v), _mm256_mul_ps(st, _mm256_loadu_ps(scale + i)));
        _mm256_storeu_ps(out + i, _mm256_add_ps(f, _mm256_loadu_ps(bias + i)));
    }
}

VS_AVX2 void rangeAvx2(const float* x, size_t n, float& lo, float& hi) {
    __m256 a = _mm256_set1_ps(lo), b = _mm256_set1_ps(hi);
    size_t i = 0;
    for (; i + 8 <= n; i += 8) {
        const __m256 v = _mm256_loadu_ps(x + i);
        a = _mm256_min_ps(a, v);
        b = _mm256_max_ps(b, v);
    }
    alignas(32) float t[16];
    _mm256_store_ps(t, a);
    _mm256_store_ps(t + 8, b);
    for (int k = 0; k < 8; ++k) {
        lo = std::min(lo, t[k]);
        hi = std::max(hi, t[k + 8]);
    }
    for (; i < n; ++i) {
        lo = std::min(lo, x[i]);
        hi = std::max(hi, x[i]);
    }
}

// Returns how many values were converted, a multiple of 32.
VS_AVX2 size_t toCodesAvx2(const float* x, size_t n, float inverse, int32_t zero, uint8_t* out) {
    const __m256 inv = _mm256_set1_ps(inverse);
    const __m256i z = _mm256_set1_epi32(zero), order = _mm256_setr_epi32(0, 4, 1, 5, 2, 6, 3, 7), most = _mm256_set1_epi8(127);
    size_t i = 0;
    for (; i + 32 <= n; i += 32) {
        __m256i v[4];
        for (size_t k = 0; k < 4; ++k)
            v[k] = _mm256_add_epi32(_mm256_cvtps_epi32(_mm256_mul_ps(_mm256_loadu_ps(x + i + k * 8), inv)), z);
        const __m256i b = _mm256_packus_epi16(_mm256_packs_epi32(v[0], v[1]), _mm256_packs_epi32(v[2], v[3]));
        _mm256_storeu_si256(reinterpret_cast<__m256i*>(out + i),
                            _mm256_min_epu8(_mm256_permutevar8x32_epi32(b, order), most));
    }
    return i;
}
#elif defined(VS_128)
#include "simd128.inc"
#endif

void kernelScalar(const float* x, const float* panel, size_t k, float* out, size_t cols) {
    float acc[kPanel] = {};
    for (size_t p = 0; p < k; ++p)
        for (size_t c = 0; c < kPanel; ++c) acc[c] += x[p] * panel[p * kPanel + c];
    std::memcpy(out, acc, cols * sizeof(float));
}

void addScalar(const uint8_t* x, const int8_t* panel, size_t groups, int32_t* sums) {
    for (size_t p = 0; p < groups; ++p)
        for (size_t c = 0; c < kPanel; ++c)
            for (size_t g = 0; g < 4; ++g) sums[c] += x[p * 4 + g] * panel[p * 64 + c * 4 + g];
}

}  // namespace

Level level() {
    static const Level best[] = {detect(Level::Scalar), detect(Level::Avx2), detect(Level::AvxVnni), detect(Level::Avx512)};
    return best[gLimit.load(std::memory_order_relaxed)];
}
const char* backend() {
    switch (level()) {
        case Level::Avx512: return "AVX-512 VNNI";
        case Level::AvxVnni: return "AVX2 VNNI";
#if defined(VS_NEON) && defined(__ARM_FEATURE_DOTPROD)
        case Level::Avx2: return "ARM NEON, dot product";
#elif defined(VS_NEON)
        case Level::Avx2: return "ARM NEON";
#elif defined(VS_WASM)
        case Level::Avx2: return "WebAssembly SIMD";
#else
        case Level::Avx2: return "AVX2+FMA";
#endif
        default: return "portable";
    }
}
void limitTo(Level most) { gLimit = static_cast<int>(most); }

float dot(const float* a, const float* b, size_t n) {
#ifdef VS_X64
    if (level() >= Level::Avx2) return dotAvx2(a, b, n);
#elif defined(VS_128)
    if (level() >= Level::Avx2) return dot128(a, b, n);
#endif
    float s = 0;
    for (size_t i = 0; i < n; ++i) s += a[i] * b[i];
    return s;
}

int32_t dotI8(const int8_t* a, const int16_t* b, size_t n) {
#ifdef VS_X64
    if (level() >= Level::Avx2) return dotI8Avx2(a, b, n);
#endif
    int32_t s = 0;
    for (size_t i = 0; i < n; ++i) s += a[i] * b[i];
    return s;
}

void gelu(float* x, size_t n) {
    size_t i = 0;
#ifdef VS_X64
    if (level() >= Level::Avx512) {
        i = geluAvx512(x, n);
    } else if (level() >= Level::Avx2) {
        geluAvx2(x, n);
        i = n / 8 * 8;
    }
#elif defined(VS_128)
    if (level() >= Level::Avx2) i = gelu128(x, n);
#endif
    for (; i < n; ++i) x[i] = 0.5f * x[i] * (1.0f + std::erf(x[i] * 0.70710678118654752f));
}

void softmax(float* x, size_t n) {
    if (n == 0) return;
#ifdef VS_X64
    if (level() >= Level::Avx512) return softmaxAvx512(x, n);
    if (level() >= Level::Avx2) return softmaxAvx2(x, n);
#elif defined(VS_128)
    if (level() >= Level::Avx2) return softmax128(x, n);
#endif
    float mx = *std::max_element(x, x + n), sum = 0;
    for (size_t i = 0; i < n; ++i) sum += x[i] = std::exp(x[i] - mx);
    for (size_t i = 0; i < n; ++i) x[i] /= sum;
}

void layerNorm(float* x, const float* scale, const float* shift, size_t n) {
#ifdef VS_X64
    if (level() >= Level::Avx2 && n % 8 == 0) return layerNormAvx2(x, scale, shift, n);
#elif defined(VS_128)
    if (level() >= Level::Avx2 && n % 4 == 0) return layerNorm128(x, scale, shift, n);
#endif
    double mean = 0, var = 0;
    for (size_t i = 0; i < n; ++i) mean += x[i];
    mean /= static_cast<double>(n);
    for (size_t i = 0; i < n; ++i) var += (x[i] - mean) * (x[i] - mean);
    const auto inv = static_cast<float>(1.0 / std::sqrt(var / static_cast<double>(n) + 1e-12));
    const auto m = static_cast<float>(mean);
    for (size_t i = 0; i < n; ++i) x[i] = (x[i] - m) * inv * scale[i] + shift[i];
}

void addInPlace(float* y, const float* x, size_t n) {
    for (size_t i = 0; i < n; ++i) y[i] += x[i];
}

void PackedMatrix::pack(const float* src, size_t rows, size_t cols, size_t stride) {
    k = rows;
    n = cols;
    size_t panels = (n + kPanel - 1) / kPanel;
    data.assign(panels * k * kPanel, 0.0f);
    for (size_t q = 0; q < panels; ++q) {
        size_t c0 = q * kPanel, w = std::min(kPanel, n - c0);
        for (size_t r = 0; r < k; ++r)
            std::memcpy(&data[(q * k + r) * kPanel], src + r * stride + c0, w * sizeof(float));
    }
}

void matmul(const float* x, size_t xs, size_t m, const PackedMatrix& b, float* out, size_t os) {
    matmulColumns(x, xs, m, b, out, os, 0, b.n);
}

void matmulColumns(const float* x, size_t xs, size_t m, const PackedMatrix& b, float* out, size_t os, size_t begin,
                   size_t end) {
    [[maybe_unused]] const bool avx512 = level() >= Level::Avx512, avx = level() >= Level::Avx2;
    for (size_t c0 = begin; c0 < end; c0 += kPanel) {
        const float* panel = &b.data[c0 * b.k];
        size_t cols = std::min(kPanel, b.n - c0), r = 0;
#ifdef VS_X64
        if (avx512) {
            for (; r + 12 <= m; r += 12) kernelAvx512<12>(x + r * xs, xs, panel, b.k, out + r * os + c0, os, cols);
            for (; r + 4 <= m; r += 4) kernelAvx512<4>(x + r * xs, xs, panel, b.k, out + r * os + c0, os, cols);
            for (; r < m; ++r) kernelAvx512<1>(x + r * xs, xs, panel, b.k, out + r * os + c0, os, cols);
        } else if (avx) {
            for (; r + 6 <= m; r += 6) kernelAvx2<6>(x + r * xs, xs, panel, b.k, out + r * os + c0, os, cols);
            for (; r + 2 <= m; r += 2) kernelAvx2<2>(x + r * xs, xs, panel, b.k, out + r * os + c0, os, cols);
            for (; r < m; ++r) kernelAvx2<1>(x + r * xs, xs, panel, b.k, out + r * os + c0, os, cols);
        }
#elif defined(VS_128)
        if (avx) {
            for (; r + 3 <= m; r += 3) kernel128<3>(x + r * xs, xs, panel, b.k, out + r * os + c0, os, cols);
            for (; r < m; ++r) kernel128<1>(x + r * xs, xs, panel, b.k, out + r * os + c0, os, cols);
        }
#endif
        for (; r < m; ++r) kernelScalar(x + r * xs, panel, b.k, out + r * os + c0, cols);
    }
}

void QuantizedMatrix::pack(const int8_t* src, const float* scales, size_t rows, size_t cols) {
    k = rows;
    n = cols;
    const size_t panels = (n + kPanel - 1) / kPanel, groups = (k + 3) / 4;
    data.assign(panels * groups * 64, 0);
    scale.assign(panels * kPanel, 0.0f);
    total.assign(panels * kPanel, 0);
    std::copy_n(scales, n, scale.begin());
    for (size_t r = 0; r < k; ++r)
        for (size_t c = 0; c < n; ++c) {
            const int8_t w = src[r * n + c];
            data[(c / kPanel * groups + r / 4) * 64 + c % kPanel * 4 + r % 4] = w;
            total[c] += w;
        }
}

void QuantizedRows::assign(const float* x, size_t count, size_t width) {
    rows = count;
    k = width;
    stride = (k + 3) / 4 * 4;
    codes.assign(rows * stride, 0);
    scale.resize(rows);
    zero.resize(rows);
    [[maybe_unused]] const bool avx = level() >= Level::Avx2;
    for (size_t r = 0; r < rows; ++r, x += k) {
        float lo = 0, hi = 0;
        uint8_t* out = &codes[r * stride];
        size_t i = 0;
#ifdef VS_X64
        if (avx) rangeAvx2(x, k, lo, hi);
        else
#elif defined(VS_128)
        if (avx) range128(x, k, lo, hi);
        else
#endif
            for (size_t j = 0; j < k; ++j) {
                lo = std::min(lo, x[j]);
                hi = std::max(hi, x[j]);
            }
        const float step = hi > lo ? (hi - lo) / 127.0f : 1.0f, inverse = 1.0f / step;
        const auto z = static_cast<int32_t>(std::nearbyint(-lo * inverse));
        scale[r] = step;
        zero[r] = z;
#ifdef VS_X64
        if (avx) i = toCodesAvx2(x, k, inverse, z, out);
#endif
        for (; i < k; ++i)
            out[i] = static_cast<uint8_t>(std::clamp(static_cast<int32_t>(std::nearbyint(x[i] * inverse)) + z, 0, 127));
    }
}

void matmulColumns(const QuantizedRows& x, const QuantizedMatrix& b, const float* bias, float* out, size_t os,
                   size_t begin, size_t end) {
    // So much of X and of the panel is used at a time that both stay in the first-level cache.
    constexpr size_t kGroups = 192, kBytes = 24 * 1024;
    [[maybe_unused]] const Level best = level();
    const size_t groups = x.stride / 4, xs = x.stride;
    const size_t atOnce = std::max<size_t>(12, kBytes / std::max<size_t>(1, std::min(groups, kGroups) * 4) / 12 * 12);
    std::vector<int32_t> sums(std::min(atOnce, x.rows) * kPanel);
    for (size_t r0 = 0; r0 < x.rows; r0 += atOnce) {
        const size_t m = std::min(atOnce, x.rows - r0);
        for (size_t c0 = begin; c0 < end; c0 += kPanel) {
            std::fill(sums.begin(), sums.end(), 0);
            for (size_t p = 0; p < groups; p += kGroups) {
                const int8_t* panel = &b.data[(c0 / kPanel * groups + p) * 64];
                const size_t count = std::min(kGroups, groups - p);
                const uint8_t* codes = &x.codes[r0 * xs + p * 4];
#ifdef VS_X64
                const AddRows* kernels = best >= Level::Avx512 ? kAddAvx512 : best >= Level::AvxVnni ? kAddAvxVnni : kAddAvx2;
                const auto run = [&](size_t now, size_t r) {
                    kernels[now - 1](codes + r * xs, xs, panel, count, &sums[r * kPanel]);
                };
                if (best >= Level::Avx512) byRows<12>(m, run);
                else if (best >= Level::Avx2) byRows<6>(m, run);
                else
#elif defined(VS_128)
                if (best >= Level::Avx2)
                    byRows<kRows128>(m, [&](size_t now, size_t r) { kAdd128[now - 1](codes + r * xs, xs, panel, count, &sums[r * kPanel]); });
                else
#endif
                    for (size_t r = 0; r < m; ++r) addScalar(codes + r * xs, panel, count, &sums[r * kPanel]);
            }
            const size_t cols = std::min(kPanel, b.n - c0);
            for (size_t r = 0; r < m; ++r) {
                const float step = x.scale[r0 + r];
                const int32_t zero = x.zero[r0 + r];
                float* to = out + (r0 + r) * os + c0;
#ifdef VS_X64
                if (best >= Level::Avx2 && cols == kPanel) {
                    toFloatsAvx2(&sums[r * kPanel], zero, &b.total[c0], step, &b.scale[c0], bias + c0, to);
                    continue;
                }
#endif
                for (size_t c = 0; c < cols; ++c)
                    to[c] = static_cast<float>(sums[r * kPanel + c] - zero * b.total[c0 + c]) * (step * b.scale[c0 + c]) +
                            bias[c0 + c];
            }
        }
    }
}

}  // namespace vs::simd
