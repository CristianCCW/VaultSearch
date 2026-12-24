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
#define VS_AVX512
#else
#define VS_AVX2 __attribute__((target("avx2,fma")))
#define VS_AVX512 __attribute__((target("avx512f,avx2,fma")))
#endif
#endif

namespace vs::simd {
namespace {

std::atomic<int> gLimit{static_cast<int>(Level::Avx512)};

Level detect() {
#if defined(VS_X64) && defined(_MSC_VER)
    int r[4];
    __cpuid(r, 0);
    if (r[0] < 7) return Level::Scalar;
    __cpuid(r, 1);
    const bool fma = r[2] & (1 << 12), osxsave = r[2] & (1 << 27);
    if (!fma || !osxsave) return Level::Scalar;
    const auto saved = _xgetbv(0);  // the registers that the operating system preserves
    __cpuidex(r, 7, 0);
    if (!(r[1] & (1 << 5)) || (saved & 0x06) != 0x06) return Level::Scalar;
    return (r[1] & (1 << 16)) && (saved & 0xE6) == 0xE6 ? Level::Avx512 : Level::Avx2;
#elif defined(VS_X64)
    if (!__builtin_cpu_supports("avx2") || !__builtin_cpu_supports("fma")) return Level::Scalar;
    return __builtin_cpu_supports("avx512f") ? Level::Avx512 : Level::Avx2;
#else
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

// 8-bit weights. Adds R rows of X times `k` rows of a panel to R rows of 16 sums.
template <int R>
VS_AVX2 void addAvx2(const float* x, size_t xs, const int8_t* panel, size_t k, float* sums) {
    __m256 lo[R], hi[R];
    for (int r = 0; r < R; ++r) {
        lo[r] = _mm256_loadu_ps(sums + r * 16);
        hi[r] = _mm256_loadu_ps(sums + r * 16 + 8);
    }
    for (size_t p = 0; p < k; ++p) {
        __m256 b0 = _mm256_cvtepi32_ps(_mm256_cvtepi8_epi32(_mm_loadl_epi64(reinterpret_cast<const __m128i*>(panel + p * kPanel))));
        __m256 b1 = _mm256_cvtepi32_ps(_mm256_cvtepi8_epi32(_mm_loadl_epi64(reinterpret_cast<const __m128i*>(panel + p * kPanel + 8))));
        for (int r = 0; r < R; ++r) {
            __m256 a = _mm256_broadcast_ss(x + static_cast<size_t>(r) * xs + p);
            lo[r] = _mm256_fmadd_ps(a, b0, lo[r]);
            hi[r] = _mm256_fmadd_ps(a, b1, hi[r]);
        }
    }
    for (int r = 0; r < R; ++r) {
        _mm256_storeu_ps(sums + r * 16, lo[r]);
        _mm256_storeu_ps(sums + r * 16 + 8, hi[r]);
    }
}

template <int R>
VS_AVX512 void addAvx512(const float* x, size_t xs, const int8_t* panel, size_t k, float* sums) {
    __m512 s[R];
    for (int r = 0; r < R; ++r) s[r] = _mm512_loadu_ps(sums + r * 16);
    for (size_t p = 0; p < k; ++p) {
        const __m512 b =
            _mm512_cvtepi32_ps(_mm512_cvtepi8_epi32(_mm_loadu_si128(reinterpret_cast<const __m128i*>(panel + p * kPanel))));
        for (int r = 0; r < R; ++r) s[r] = _mm512_fmadd_ps(_mm512_set1_ps(x[static_cast<size_t>(r) * xs + p]), b, s[r]);
    }
    for (int r = 0; r < R; ++r) _mm512_storeu_ps(sums + r * 16, s[r]);
}
#endif  // VS_X64

void kernelScalar(const float* x, const float* panel, size_t k, float* out, size_t cols) {
    float acc[kPanel] = {};
    for (size_t p = 0; p < k; ++p)
        for (size_t c = 0; c < kPanel; ++c) acc[c] += x[p] * panel[p * kPanel + c];
    std::memcpy(out, acc, cols * sizeof(float));
}

void addScalar(const float* x, const int8_t* panel, size_t k, float* sums) {
    for (size_t p = 0; p < k; ++p)
        for (size_t c = 0; c < kPanel; ++c) sums[c] += x[p] * static_cast<float>(panel[p * kPanel + c]);
}

}  // namespace

Level level() {
    static const Level best = detect();
    return std::min(best, static_cast<Level>(gLimit.load(std::memory_order_relaxed)));
}
const char* backend() {
    switch (level()) {
        case Level::Avx512: return "AVX-512";
        case Level::Avx2: return "AVX2+FMA";
        default: return "portable";
    }
}
void limitTo(Level most) { gLimit = static_cast<int>(most); }

float dot(const float* a, const float* b, size_t n) {
#ifdef VS_X64
    if (level() >= Level::Avx2) return dotAvx2(a, b, n);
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
    if (level() >= Level::Avx2) {
        geluAvx2(x, n);
        i = n / 8 * 8;
    }
#endif
    for (; i < n; ++i) x[i] = 0.5f * x[i] * (1.0f + std::erf(x[i] * 0.70710678118654752f));
}

void softmax(float* x, size_t n) {
    if (n == 0) return;
#ifdef VS_X64
    if (level() >= Level::Avx2) return softmaxAvx2(x, n);
#endif
    float mx = *std::max_element(x, x + n), sum = 0;
    for (size_t i = 0; i < n; ++i) sum += x[i] = std::exp(x[i] - mx);
    for (size_t i = 0; i < n; ++i) x[i] /= sum;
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
    [[maybe_unused]] const bool avx = level() >= Level::Avx2;
    for (size_t c0 = begin; c0 < end; c0 += kPanel) {
        const float* panel = &b.data[c0 * b.k];
        size_t cols = std::min(kPanel, b.n - c0), r = 0;
#ifdef VS_X64
        if (avx) {
            for (; r + 6 <= m; r += 6) kernelAvx2<6>(x + r * xs, xs, panel, b.k, out + r * os + c0, os, cols);
            for (; r + 2 <= m; r += 2) kernelAvx2<2>(x + r * xs, xs, panel, b.k, out + r * os + c0, os, cols);
            for (; r < m; ++r) kernelAvx2<1>(x + r * xs, xs, panel, b.k, out + r * os + c0, os, cols);
        }
#endif
        for (; r < m; ++r) kernelScalar(x + r * xs, panel, b.k, out + r * os + c0, cols);
    }
}

void QuantizedMatrix::pack(const int8_t* src, const float* scales, size_t rows, size_t cols) {
    k = rows;
    n = cols;
    const size_t panels = (n + kPanel - 1) / kPanel;
    data.assign(panels * k * kPanel, 0);
    scale.assign(panels * kPanel, 0.0f);
    std::copy_n(scales, n, scale.begin());
    for (size_t q = 0; q < panels; ++q) {
        const size_t c0 = q * kPanel, w = std::min(kPanel, n - c0);
        for (size_t r = 0; r < k; ++r) std::memcpy(&data[(q * k + r) * kPanel], src + r * n + c0, w);
    }
}

void matmulColumns(const float* x, size_t xs, size_t m, const QuantizedMatrix& b, float* out, size_t os, size_t begin,
                   size_t end) {
    // So much of X and of the panel is used at a time that both stay in the first-level cache.
    constexpr size_t kDepth = 256;
    [[maybe_unused]] const bool avx512 = level() >= Level::Avx512, avx2 = level() >= Level::Avx2;
    std::vector<float> sums(m * kPanel);
    for (size_t c0 = begin; c0 < end; c0 += kPanel) {
        std::fill(sums.begin(), sums.end(), 0.0f);
        for (size_t p = 0; p < b.k; p += kDepth) {
            const int8_t* panel = &b.data[c0 * b.k + p * kPanel];
            const size_t depth = std::min(kDepth, b.k - p);
            size_t r = 0;
#ifdef VS_X64
            if (avx512) {
                for (; r + 12 <= m; r += 12) addAvx512<12>(x + r * xs + p, xs, panel, depth, &sums[r * kPanel]);
                for (; r + 4 <= m; r += 4) addAvx512<4>(x + r * xs + p, xs, panel, depth, &sums[r * kPanel]);
                for (; r < m; ++r) addAvx512<1>(x + r * xs + p, xs, panel, depth, &sums[r * kPanel]);
            } else if (avx2) {
                for (; r + 6 <= m; r += 6) addAvx2<6>(x + r * xs + p, xs, panel, depth, &sums[r * kPanel]);
                for (; r + 2 <= m; r += 2) addAvx2<2>(x + r * xs + p, xs, panel, depth, &sums[r * kPanel]);
                for (; r < m; ++r) addAvx2<1>(x + r * xs + p, xs, panel, depth, &sums[r * kPanel]);
            }
#endif
            for (; r < m; ++r) addScalar(x + r * xs + p, panel, depth, &sums[r * kPanel]);
        }
        const size_t cols = std::min(kPanel, b.n - c0);
        for (size_t r = 0; r < m; ++r)
            for (size_t c = 0; c < cols; ++c) out[r * os + c0 + c] = sums[r * kPanel + c] * b.scale[c0 + c];
    }
}

}  // namespace vs::simd
