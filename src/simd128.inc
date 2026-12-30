// The functions of simd.cpp for processors with 128-bit vectors: ARM (Macs, many servers) and WebAssembly (the demo inside a
// web page). The first part names the few instructions that are needed; the rest is the same for both.

#ifdef VS_NEON
using F4 = float32x4_t;
F4 load(const float* p) { return vld1q_f32(p); }
void store(float* p, F4 v) { vst1q_f32(p, v); }
F4 all(float x) { return vdupq_n_f32(x); }
F4 add(F4 a, F4 b) { return vaddq_f32(a, b); }
F4 sub(F4 a, F4 b) { return vsubq_f32(a, b); }
F4 mul(F4 a, F4 b) { return vmulq_f32(a, b); }
F4 mulAdd(F4 a, F4 b, F4 c) { return vfmaq_f32(c, a, b); }  // a * b + c
F4 div(F4 a, F4 b) { return vdivq_f32(a, b); }
F4 least(F4 a, F4 b) { return vminq_f32(a, b); }
F4 most(F4 a, F4 b) { return vmaxq_f32(a, b); }
F4 magnitude(F4 a) { return vabsq_f32(a); }
F4 nearest(F4 a) { return vrndnq_f32(a); }
F4 withSign(F4 a, F4 sign) { return vbslq_f32(vdupq_n_u32(0x80000000u), sign, a); }  // a is not negative
F4 powerOfTwo(F4 n) { return vreinterpretq_f32_s32(vshlq_n_s32(vaddq_s32(vcvtq_s32_f32(n), vdupq_n_s32(127)), 23)); }
#else
using F4 = v128_t;
F4 load(const float* p) { return wasm_v128_load(p); }
void store(float* p, F4 v) { wasm_v128_store(p, v); }
F4 all(float x) { return wasm_f32x4_splat(x); }
F4 add(F4 a, F4 b) { return wasm_f32x4_add(a, b); }
F4 sub(F4 a, F4 b) { return wasm_f32x4_sub(a, b); }
F4 mul(F4 a, F4 b) { return wasm_f32x4_mul(a, b); }
F4 mulAdd(F4 a, F4 b, F4 c) { return add(mul(a, b), c); }
F4 div(F4 a, F4 b) { return wasm_f32x4_div(a, b); }
F4 least(F4 a, F4 b) { return wasm_f32x4_min(a, b); }
F4 most(F4 a, F4 b) { return wasm_f32x4_max(a, b); }
F4 magnitude(F4 a) { return wasm_f32x4_abs(a); }
F4 nearest(F4 a) { return wasm_f32x4_nearest(a); }
F4 withSign(F4 a, F4 sign) { return wasm_v128_or(a, wasm_v128_and(sign, all(-0.0f))); }
F4 powerOfTwo(F4 n) { return wasm_i32x4_shl(wasm_i32x4_add(wasm_i32x4_trunc_sat_f32x4(n), wasm_i32x4_splat(127)), 23); }
#endif

float sum4(F4 v) {
    float t[4];
    store(t, v);
    return t[0] + t[1] + t[2] + t[3];
}

float dot128(const float* a, const float* b, size_t n) {
    F4 s[4] = {all(0), all(0), all(0), all(0)};
    size_t i = 0;
    for (; i + 16 <= n; i += 16)
        for (size_t k = 0; k < 4; ++k) s[k] = mulAdd(load(a + i + 4 * k), load(b + i + 4 * k), s[k]);
    float r = sum4(add(add(s[0], s[1]), add(s[2], s[3])));
    for (; i < n; ++i) r += a[i] * b[i];
    return r;
}

// The same approximations as exp8 and geluAvx2.
F4 exp4(F4 x) {
    x = least(most(x, all(-87.0f)), all(88.0f));
    const F4 n = nearest(mul(x, all(1.44269504088896341f)));
    x = mulAdd(n, all(-0.693359375f), x);
    x = mulAdd(n, all(2.12194440e-4f), x);
    F4 p = all(1.9875691500e-4f);
    for (float c : {1.3981999507e-3f, 8.3334519073e-3f, 4.1665795894e-2f, 1.6666665459e-1f, 5.0000001201e-1f}) p = mulAdd(p, x, all(c));
    return mul(add(mulAdd(p, mul(x, x), x), all(1.0f)), powerOfTwo(n));
}

size_t gelu128(float* v, size_t n) {
    size_t i = 0;
    for (; i + 4 <= n; i += 4) {
        const F4 x = load(v + i), z = mul(x, all(0.70710678118654752f)), a = magnitude(z);
        const F4 t = div(all(1.0f), mulAdd(a, all(0.3275911f), all(1.0f)));
        F4 p = all(1.061405429f);
        for (float c : {-1.453152027f, 1.421413741f, -0.284496736f, 0.254829592f}) p = mulAdd(p, t, all(c));
        p = mul(mul(p, t), exp4(sub(all(0), mul(a, a))));
        store(v + i, mul(mul(x, all(0.5f)), add(all(1.0f), withSign(sub(all(1.0f), p), z))));
    }
    return i;
}

void softmax128(float* x, size_t n) {
    const float top = *std::max_element(x, x + n);
    F4 s = all(0);
    size_t i = 0;
    for (; i + 4 <= n; i += 4) {
        const F4 e = exp4(sub(load(x + i), all(top)));
        store(x + i, e);
        s = add(s, e);
    }
    float sum = sum4(s);
    for (; i < n; ++i) sum += x[i] = std::exp(x[i] - top);
    for (i = 0; i < n; ++i) x[i] /= sum;
}

// n is a multiple of 4.
void layerNorm128(float* x, const float* scale, const float* shift, size_t n) {
    F4 s = all(0);
    for (size_t i = 0; i < n; i += 4) s = add(s, load(x + i));
    const F4 mean = all(sum4(s) / static_cast<float>(n));
    s = all(0);
    for (size_t i = 0; i < n; i += 4) {
        const F4 d = sub(load(x + i), mean);
        s = mulAdd(d, d, s);
    }
    const F4 inv = all(1.0f / std::sqrt(sum4(s) / static_cast<float>(n) + 1e-12f));
    for (size_t i = 0; i < n; i += 4) store(x + i, mulAdd(mul(sub(load(x + i), mean), inv), load(scale + i), load(shift + i)));
}

void range128(const float* x, size_t n, float& lo, float& hi) {
    F4 a = all(lo), b = all(hi);
    size_t i = 0;
    for (; i + 4 <= n; i += 4) {
        a = least(a, load(x + i));
        b = most(b, load(x + i));
    }
    float t[8];
    store(t, a);
    store(t + 4, b);
    for (int k = 0; k < 4; ++k) {
        lo = std::min(lo, t[k]);
        hi = std::max(hi, t[k + 4]);
    }
    for (; i < n; ++i) {
        lo = std::min(lo, x[i]);
        hi = std::max(hi, x[i]);
    }
}

// The integer kernels, as addAvx2.
#if defined(VS_NEON) && defined(__ARM_FEATURE_DOTPROD)
constexpr size_t kRows128 = 4;
template <size_t R>
void add128(const uint8_t* x, size_t xs, const int8_t* panel, size_t groups, int32_t* sums) {
    int32x4_t acc[R][4];
    for (size_t r = 0; r < R; ++r)
        for (size_t k = 0; k < 4; ++k) acc[r][k] = vld1q_s32(sums + r * 16 + k * 4);
    for (size_t p = 0; p < groups; ++p) {
        const int8x16_t w[4] = {vld1q_s8(panel + p * 64), vld1q_s8(panel + p * 64 + 16), vld1q_s8(panel + p * 64 + 32), vld1q_s8(panel + p * 64 + 48)};
        for (size_t r = 0; r < R; ++r) {
            const int8x16_t codes = vreinterpretq_s8_s32(vdupq_n_s32(fourCodes(x + r * xs + p * 4)));
            for (size_t k = 0; k < 4; ++k) acc[r][k] = vdotq_s32(acc[r][k], w[k], codes);
        }
    }
    for (size_t r = 0; r < R; ++r)
        for (size_t k = 0; k < 4; ++k) vst1q_s32(sums + r * 16 + k * 4, acc[r][k]);
}
constexpr AddRows kAdd128[] = {add128<1>, add128<2>, add128<3>, add128<4>};
#else
#ifdef VS_NEON
constexpr size_t kRows128 = 4;
using I4 = int32x4_t;
using Bytes8 = int8x8_t;
I4 zeros() { return vdupq_n_s32(0); }
Bytes8 bytes8(const int8_t* p) { return vld1_s8(p); }
Bytes8 repeat(int32_t codes) { return vreinterpret_s8_s32(vdup_n_s32(codes)); }
// Multiplies eight pairs of bytes and adds the products of neighbours to four sums.
I4 addProducts(I4 sum, Bytes8 a, Bytes8 b) { return vpadalq_s16(sum, vmull_s8(a, b)); }
void addPairs(int32_t* to, I4 a, I4 b) { vst1q_s32(to, vaddq_s32(vld1q_s32(to), vpaddq_s32(a, b))); }
#else
constexpr size_t kRows128 = 2;  // only 16 registers
using I4 = v128_t;
using Bytes8 = v128_t;  // widened to 16 bits
I4 zeros() { return wasm_i32x4_splat(0); }
Bytes8 bytes8(const int8_t* p) { return wasm_i16x8_load8x8(p); }
Bytes8 repeat(int32_t codes) { return wasm_i16x8_extend_low_i8x16(wasm_i32x4_splat(codes)); }
I4 addProducts(I4 sum, Bytes8 a, Bytes8 b) { return wasm_i32x4_add(sum, wasm_i32x4_dot_i16x8(a, b)); }
void addPairs(int32_t* to, I4 a, I4 b) {
    const I4 both = wasm_i32x4_add(wasm_i32x4_shuffle(a, b, 0, 2, 4, 6), wasm_i32x4_shuffle(a, b, 1, 3, 5, 7));
    wasm_v128_store(to, wasm_i32x4_add(wasm_v128_load(to), both));
}
#endif
template <size_t R>
void add128(const uint8_t* x, size_t xs, const int8_t* panel, size_t groups, int32_t* sums) {
    for (size_t half = 0; half < 2; ++half) {  // 8 columns at a time, each with two sums until the end
        I4 acc[R][4];
        for (auto& row : acc)
            for (I4& a : row) a = zeros();
        for (size_t p = 0; p < groups; ++p) {
            const int8_t* from = panel + p * 64 + half * 32;
            const Bytes8 w[4] = {bytes8(from), bytes8(from + 8), bytes8(from + 16), bytes8(from + 24)};
            for (size_t r = 0; r < R; ++r) {
                const Bytes8 codes = repeat(fourCodes(x + r * xs + p * 4));
                for (size_t k = 0; k < 4; ++k) acc[r][k] = addProducts(acc[r][k], w[k], codes);
            }
        }
        for (size_t r = 0; r < R; ++r)
            for (size_t k = 0; k < 2; ++k) addPairs(sums + r * 16 + half * 8 + k * 4, acc[r][2 * k], acc[r][2 * k + 1]);
    }
}
#ifdef VS_NEON
constexpr AddRows kAdd128[] = {add128<1>, add128<2>, add128<3>, add128<4>};
#else
constexpr AddRows kAdd128[] = {add128<1>, add128<2>};
#endif
#endif

// Multiplies R rows of X by one 16-column panel, as kernelAvx2.
template <size_t R>
void kernel128(const float* x, size_t xs, const float* panel, size_t k, float* out, size_t os, size_t cols) {
    F4 acc[R][4];
    for (auto& row : acc)
        for (F4& a : row) a = all(0);
    for (size_t p = 0; p < k; ++p)
        for (size_t r = 0; r < R; ++r) {
            const F4 a = all(x[r * xs + p]);
            for (size_t c = 0; c < 4; ++c) acc[r][c] = mulAdd(a, load(panel + p * kPanel + c * 4), acc[r][c]);
        }
    for (size_t r = 0; r < R; ++r) {
        float t[kPanel];
        for (size_t c = 0; c < 4; ++c) store(t + c * 4, acc[r][c]);
        std::memcpy(out + r * os, t, cols * sizeof(float));
    }
}
