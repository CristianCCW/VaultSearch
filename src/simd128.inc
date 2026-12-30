// The functions of simd.cpp with the 128-bit instructions of WebAssembly, for the demo inside a web page.

float sum4(v128_t v) {
    return wasm_f32x4_extract_lane(v, 0) + wasm_f32x4_extract_lane(v, 1) + wasm_f32x4_extract_lane(v, 2) + wasm_f32x4_extract_lane(v, 3);
}

float dotWasm(const float* a, const float* b, size_t n) {
    v128_t s0 = wasm_f32x4_splat(0), s1 = s0, s2 = s0, s3 = s0;
    size_t i = 0;
    for (; i + 16 <= n; i += 16) {
        s0 = wasm_f32x4_add(s0, wasm_f32x4_mul(wasm_v128_load(a + i), wasm_v128_load(b + i)));
        s1 = wasm_f32x4_add(s1, wasm_f32x4_mul(wasm_v128_load(a + i + 4), wasm_v128_load(b + i + 4)));
        s2 = wasm_f32x4_add(s2, wasm_f32x4_mul(wasm_v128_load(a + i + 8), wasm_v128_load(b + i + 8)));
        s3 = wasm_f32x4_add(s3, wasm_f32x4_mul(wasm_v128_load(a + i + 12), wasm_v128_load(b + i + 12)));
    }
    float r = sum4(wasm_f32x4_add(wasm_f32x4_add(s0, s1), wasm_f32x4_add(s2, s3)));
    for (; i < n; ++i) r += a[i] * b[i];
    return r;
}

// As exp8 and geluAvx2, half as wide and without fused operations.
v128_t exp4(v128_t x) {
    const auto step = [&](v128_t p, float c) { return wasm_f32x4_add(wasm_f32x4_mul(p, x), wasm_f32x4_splat(c)); };
    x = wasm_f32x4_min(wasm_f32x4_max(x, wasm_f32x4_splat(-87.0f)), wasm_f32x4_splat(88.0f));
    const v128_t n = wasm_f32x4_nearest(wasm_f32x4_mul(x, wasm_f32x4_splat(1.44269504088896341f)));
    x = wasm_f32x4_sub(x, wasm_f32x4_mul(n, wasm_f32x4_splat(0.693359375f)));
    x = wasm_f32x4_add(x, wasm_f32x4_mul(n, wasm_f32x4_splat(2.12194440e-4f)));
    v128_t p = wasm_f32x4_splat(1.9875691500e-4f);
    for (float c : {1.3981999507e-3f, 8.3334519073e-3f, 4.1665795894e-2f, 1.6666665459e-1f, 5.0000001201e-1f}) p = step(p, c);
    p = wasm_f32x4_add(wasm_f32x4_add(wasm_f32x4_mul(p, wasm_f32x4_mul(x, x)), x), wasm_f32x4_splat(1.0f));
    return wasm_f32x4_mul(p, wasm_i32x4_shl(wasm_i32x4_add(wasm_i32x4_trunc_sat_f32x4(n), wasm_i32x4_splat(127)), 23));
}

size_t geluWasm(float* v, size_t n) {
    const v128_t one = wasm_f32x4_splat(1.0f);
    size_t i = 0;
    for (; i + 4 <= n; i += 4) {
        const v128_t x = wasm_v128_load(v + i), z = wasm_f32x4_mul(x, wasm_f32x4_splat(0.70710678118654752f)), a = wasm_f32x4_abs(z);
        const v128_t t = wasm_f32x4_div(one, wasm_f32x4_add(wasm_f32x4_mul(a, wasm_f32x4_splat(0.3275911f)), one));
        v128_t p = wasm_f32x4_splat(1.061405429f);
        for (float c : {-1.453152027f, 1.421413741f, -0.284496736f, 0.254829592f}) p = wasm_f32x4_add(wasm_f32x4_mul(p, t), wasm_f32x4_splat(c));
        p = wasm_f32x4_mul(wasm_f32x4_mul(p, t), exp4(wasm_f32x4_neg(wasm_f32x4_mul(a, a))));
        const v128_t erf = wasm_v128_or(wasm_f32x4_sub(one, p), wasm_v128_and(wasm_f32x4_splat(-0.0f), z));
        wasm_v128_store(v + i, wasm_f32x4_mul(wasm_f32x4_mul(x, wasm_f32x4_splat(0.5f)), wasm_f32x4_add(one, erf)));
    }
    return i;
}

void softmaxWasm(float* x, size_t n) {
    const float most = *std::max_element(x, x + n);
    const v128_t m = wasm_f32x4_splat(most);
    v128_t s = wasm_f32x4_splat(0);
    size_t i = 0;
    for (; i + 4 <= n; i += 4) {
        const v128_t e = exp4(wasm_f32x4_sub(wasm_v128_load(x + i), m));
        wasm_v128_store(x + i, e);
        s = wasm_f32x4_add(s, e);
    }
    float sum = sum4(s);
    for (; i < n; ++i) sum += x[i] = std::exp(x[i] - most);
    for (i = 0; i < n; ++i) x[i] /= sum;
}

// n is a multiple of 4.
void layerNormWasm(float* x, const float* scale, const float* shift, size_t n) {
    v128_t s = wasm_f32x4_splat(0);
    for (size_t i = 0; i < n; i += 4) s = wasm_f32x4_add(s, wasm_v128_load(x + i));
    const v128_t mean = wasm_f32x4_splat(sum4(s) / static_cast<float>(n));
    s = wasm_f32x4_splat(0);
    for (size_t i = 0; i < n; i += 4) {
        const v128_t d = wasm_f32x4_sub(wasm_v128_load(x + i), mean);
        s = wasm_f32x4_add(s, wasm_f32x4_mul(d, d));
    }
    const v128_t inv = wasm_f32x4_splat(1.0f / std::sqrt(sum4(s) / static_cast<float>(n) + 1e-12f));
    for (size_t i = 0; i < n; i += 4) {
        const v128_t d = wasm_f32x4_mul(wasm_f32x4_sub(wasm_v128_load(x + i), mean), inv);
        wasm_v128_store(x + i, wasm_f32x4_add(wasm_f32x4_mul(d, wasm_v128_load(scale + i)), wasm_v128_load(shift + i)));
    }
}

// The integer kernel. One instruction multiplies eight 16-bit numbers and adds neighbours, so each column has two sums at first.
template <int R>
void addWasm(const uint8_t* x, size_t xs, const int8_t* panel, size_t groups, int32_t* sums) {
    for (size_t half = 0; half < 2; ++half) {  // 8 columns at a time, because there are only 16 registers
        v128_t acc[R][4];
        for (auto& row : acc)
            for (v128_t& a : row) a = wasm_i32x4_splat(0);
        for (size_t p = 0; p < groups; ++p) {
            const v128_t a = wasm_v128_load(panel + p * 64 + half * 32), b = wasm_v128_load(panel + p * 64 + half * 32 + 16);
            const v128_t w[4] = {wasm_i16x8_extend_low_i8x16(a), wasm_i16x8_extend_high_i8x16(a), wasm_i16x8_extend_low_i8x16(b), wasm_i16x8_extend_high_i8x16(b)};
            for (size_t r = 0; r < R; ++r) {
                const v128_t codes = wasm_u16x8_extend_low_u8x16(wasm_v128_load32_splat(x + r * xs + p * 4));
                for (size_t k = 0; k < 4; ++k) acc[r][k] = wasm_i32x4_add(acc[r][k], wasm_i32x4_dot_i16x8(w[k], codes));
            }
        }
        for (size_t r = 0; r < R; ++r)
            for (size_t k = 0; k < 2; ++k) {
                int32_t* to = sums + r * 16 + half * 8 + k * 4;
                const v128_t a = acc[r][2 * k], b = acc[r][2 * k + 1];
                const v128_t both = wasm_i32x4_add(wasm_i32x4_shuffle(a, b, 0, 2, 4, 6), wasm_i32x4_shuffle(a, b, 1, 3, 5, 7));
                wasm_v128_store(to, wasm_i32x4_add(wasm_v128_load(to), both));
            }
    }
}
constexpr AddRows kAddWasm[] = {addWasm<1>, addWasm<2>};
